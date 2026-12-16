/* Command dispatch, STOP and the sensor-jig solenoid run. No HAL here: see
 * ctl.h. The host test (test/test_ctl.c) links this file unchanged. */
#include "ctl.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cmdq.h"
#include "timebase.h"

/* Host test: lets the test deliver USB bytes ("the ISR") at every point
 * where interrupts are enabled inside a main-loop command step. */
#ifdef CTL_TEST_HOOKS
void ctl_test_isr_point(int where);
#define ISR_POINT(n) ctl_test_isr_point(n)
#else
#define ISR_POINT(n) ((void)0)
#endif

int out(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);
    if (n < 0) return -1;
    if (n > (int)sizeof(buf) - 3) n = sizeof(buf) - 3;
    buf[n++] = '\r';
    buf[n++] = '\n';
    return port_write(buf, (uint16_t)n);
}

uint64_t ms_to_ticks(uint32_t ms) { return (uint64_t)ms * (TB_HZ / 1000u); }

/* ------------------------------------------------------------ solenoid run
 * Sensor jig: the solenoid (TSN0101B, 12 V / 1.2 A) pushes the plate under
 * the mouse sensor while SOL_IN is high; the plate springs back when it is
 * released. Edges: solenoid drive start -> MOTION falling -> DUT report. */
static uint32_t guard_us(uint64_t width_ticks)
{
    uint64_t us = width_ticks / (TB_HZ / 1000000u) + (uint64_t)CTL_GUARD_MARGIN_MS * 1000u;
    return us > (uint64_t)CTL_MAX_ON_MS * 1000u ? CTL_MAX_ON_MS * 1000u : (uint32_t)us;
}

static struct {
    int active;
    uint32_t count, index;
    uint64_t interval, duration; /* timer ticks */
    uint64_t next_on, off_at;
    uint64_t gap, off_done; /* minimum off time between pulses; when the last pulse went off */
    int sol_on;
    int waiting, have_sense, have_motion;
    uint64_t t_cmd, t_sense, t_motion;
} run;

static void sol_drive(int on)
{
    struct event e = {0};
    e.kind = EV_SOL;
    e.ch = (uint8_t)(run.index > 255 ? 255 : run.index);
    e.level = (uint8_t)on;
    uint32_t s = port_irq_save();
    e.t = tb_now();
    /* Hardware cutoff armed before the pin goes high: it forces every
     * actuator off duration + margin later whatever the main loop does. */
    if (on) port_guard_pulse(guard_us(run.duration));
    port_sol(on);
    port_marker(on);
    port_irq_restore(s);
    run.sol_on = on;
    if (on) {
        run.t_cmd = e.t;
        run.off_at = e.t + run.duration;
    } else {
        run.off_done = e.t;
    }
    ev_push(&e);
}

/* Every actuator output off, whatever the state flags say. */
static void actuators_off(void)
{
    uint32_t s = port_irq_save();
    port_sol(0);
    port_em(0, 0);
    port_marker(0);
    port_irq_restore(s);
    if (run.sol_on) {
        struct event e = {0};
        e.kind = EV_SOL;
        e.ch = (uint8_t)(run.index > 255 ? 255 : run.index);
        e.t = tb_now();
        ev_push(&e);
    }
    run.sol_on = 0;
}

static uint64_t t_drive(void) { return run.have_sense ? run.t_sense : run.t_cmd; }

/* flag: 0 = ok, 1 = no motion edge, 2 = no report after the motion edge.
 * Drive start is the sensed SW falling edge when seen (drive=sense), else the
 * gate command (drive=cmd). drive_us = sensed edge - command, -1 if none. */
static void emit_result(int flag, uint64_t t_rpt)
{
    uint64_t t0 = t_drive();
    double motion = run.have_motion ? tb_us(run.t_motion - t0) : -1.0;
    double latency = (flag == 0) ? tb_us(t_rpt - run.t_motion) : 0.0;
    double total = (flag == 0) ? tb_us(t_rpt - t0) : -1.0;
    double drive = run.have_sense ? tb_us(run.t_sense - run.t_cmd) : -1.0;
    out("RES;%lu,%ld,%d;motion_us=%.3f;total_us=%.3f;drive=%s;drive_us=%.3f", (unsigned long)run.index,
        (long)(latency + 0.5), flag, motion, total, run.have_sense ? "sense" : "cmd", drive);
    run.waiting = 0;
}

static void run_start(uint32_t interval_ms, uint32_t duration_ms, uint32_t count)
{
    actuators_off(); /* a run restarted mid-pulse must not leave the solenoid on */
    memset(&run, 0, sizeof(run));
    run.interval = ms_to_ticks(interval_ms);
    run.duration = ms_to_ticks(duration_ms);
    run.gap = run.interval - run.duration;
    run.count = count;
    run.next_on = tb_now() + ms_to_ticks(10);
    run.active = 1;
    out("RUN;mode=mouse-move-latch;actuator=solenoid;interval_ms=%lu;duration_ms=%lu;count=%lu;capture=board-host",
        (unsigned long)interval_ms, (unsigned long)duration_ms, (unsigned long)count);
}

/* Invariants (host test: test_ctl.c groups astra, sweep, guard):
 *  - the off edge is serviced on every poll, run active or not;
 *  - while a pulse is on, the run never completes, reports DONE, emits a
 *    result or starts another pulse;
 *  - a pulse starts no earlier than interval - duration after the previous
 *    one went off, so a late off edge never merges two pulses into one;
 * so the outputs are off whenever DONE or STOPPED is written. The hardware
 * guard (port_guard_pulse, guard.c) bounds the on time independently. */
void ctl_poll(uint64_t now)
{
    if (run.sol_on && now >= run.off_at) sol_drive(0);
    if (!run.active || run.sol_on) return;
    if (now < run.next_on) return;
    if (run.waiting) emit_result(run.have_motion ? 2 : 1, 0);
    if (run.index >= run.count) {
        run.active = 0;
        out("DONE;count=%lu;capture=board-host", (unsigned long)run.count);
        return;
    }
    if (run.index > 0 && now < run.off_done + run.gap) return;
    run.index++;
    run.have_sense = run.have_motion = 0;
    run.waiting = 1;
    sol_drive(1);
    run.next_on += run.interval;
}

void ctl_event(const struct event *e)
{
    if (!run.active || !run.waiting) return;
    if (e->kind == EV_SOLSENSE && e->level == 0 && !run.have_sense && !run.have_motion && e->t >= run.t_cmd) {
        run.t_sense = e->t;
        run.have_sense = 1;
    } else if (e->kind == EV_MOTION && e->level == 1 && !run.have_motion && e->t > t_drive()) {
        run.t_motion = e->t;
        run.have_motion = 1;
    } else if (e->kind == EV_RPT && run.have_motion && e->t > run.t_motion) {
        emit_result(0, e->t);
    }
}

int ctl_run_active(void) { return run.active; }

/* ------------------------------------------------------------ commands */
static uint8_t stop_ack_pending;
static uint32_t rx_dropped_reported;

static void ctl_stop(void)
{
    run.active = 0;
    run.waiting = 0;
    actuators_off();
    port_stop_board();
    stop_ack_pending = 1;
}

static void command(char *s)
{
    char *cmd = strtok(s, " ");
    char *a1 = strtok(NULL, " ");
    char *a2 = strtok(NULL, " ");
    char *a3 = strtok(NULL, " ");
    if (!cmd) return;
    /* EMRUN: alias kept for older web pages; the jig is driven by the solenoid */
    if (!strcmp(cmd, "SOLRUN") || !strcmp(cmd, "EMRUN")) {
        long iv = a1 ? atol(a1) : 0, du = a2 ? atol(a2) : 0, n = a3 ? atol(a3) : 0;
        if (iv <= 0 || du <= 0 || du >= iv || du > (long)(CTL_MAX_ON_MS - CTL_GUARD_MARGIN_MS) || n <= 0 || n > 100000)
            out("ERR;cmd=%s;reason=args", cmd);
        else
            run_start((uint32_t)iv, (uint32_t)du, (uint32_t)n);
    } else if (!strcmp(cmd, "EMOUT")) { /* EM OUT H-bridge, manual (use on the jig unknown) */
        int in1 = a1 && !strcmp(a1, "FWD"), in2 = a1 && !strcmp(a1, "REV");
        if (!in1 && !in2 && !(a1 && !strcmp(a1, "OFF"))) {
            out("ERR;cmd=EMOUT;reason=args");
            return;
        }
        /* no commanded width: the hardware cutoff is the max-on limit */
        uint32_t s = port_irq_save();
        if (in1 || in2) port_guard_pulse(CTL_MAX_ON_MS * 1000u);
        port_em(in1, in2);
        port_irq_restore(s);
        out("EMOUT;state=%s", a1);
    } else if (!strcmp(cmd, "STOP")) { /* never queued (cmdq), kept for completeness */
        ctl_stop();
    } else {
        port_command(cmd, a1, a2, a3);
    }
}

static int send_ack(void)
{
    if (stop_ack_pending && out("STOPPED") == 0) stop_ack_pending = 0;
    return !stop_ack_pending;
}

void ctl_commands(void)
{
    char line[CMDQ_LINE_MAX];
    ISR_POINT(0);
    /* An unsent STOPPED (CDC busy) is retried first and holds every later
     * line, so nothing that runs after a STOP can precede its STOPPED. */
    if (send_ack()) {
        int k = cmdq_next(line); /* STOP check and pop: one critical section */
        ISR_POINT(1);
        if (k == CMDQ_STOP) {
            ctl_stop(); /* every actuator off before STOPPED is written */
            ISR_POINT(2);
            send_ack();
        } else if (k == CMDQ_LINE) {
            command(line);
        }
        ISR_POINT(3);
    }
    if (cmdq_dropped() != rx_dropped_reported) {
        uint32_t d = cmdq_dropped();
        if (out("ERR;cmd=RX;reason=overflow;dropped=%lu", (unsigned long)d) == 0) rx_dropped_reported = d;
    }
}

void ctl_reset(void)
{
    memset(&run, 0, sizeof(run));
    stop_ack_pending = 0;
    rx_dropped_reported = 0;
}
