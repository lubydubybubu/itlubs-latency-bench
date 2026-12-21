/* Command dispatch, STOP, the sensor-jig solenoid run and the click/key run. No HAL here: see
 * ctl.h. The host test (test/test_ctl.c) links this file unchanged. */
#include "ctl.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cmdq.h"
#include "match.h"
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
    char buf[CTL_LINE_MAX + 3];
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

/* The page pins the first two literals (web/benchmark/test/protocol.test.mjs);
 * fields added later follow them. Longest line (32-bit counters at their
 * maximum, hb=unsupported, a 4.096 s period / 3): test_ctl "state". */
int ctl_format_state(char *buf, unsigned n, const struct ctl_state *s)
{
    return snprintf(buf, n,
                    "STATE;fw=itlubs-bench-%s;tb_hz=%lu;ctl=%d;run=%d;drops=%lu;guard_latched=%lu;guard_crit_cyc=%lu;"
                    "dut=%s;dut_vid=%04x;dut_pid=%04x;dut_speed=%s;dut_binterval=%u;dut_period_us=%lu;dut_lost=%lu;dut_resync=%lu"
                    ";dut_hb=%s;dut_report_period_us=%s;dut_pid_odd=%lu;dut_q_max=%lu;usbh_isr_max_cyc=%lu;"
                    "usbh_isr_mean_cyc=%lu;rpt_max_cyc=%lu;rptlog_skipped=%lu;tx_refused=%lu",
                    s->fw, s->tb_hz, s->ctl, s->run, s->drops, s->guard_latched, s->guard_crit_cyc, s->dut, s->vid,
                    s->pid, s->speed, s->binterval, s->period_us, s->lost, s->resync, s->hb, s->report_period_us,
                    s->pid_odd, s->q_max, s->isr_max_cyc, s->isr_mean_cyc, s->rpt_max_cyc, s->rptlog_skipped, s->tx_refused);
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

enum { RUN_SENSOR = 1, RUN_CLICK = 2 };
enum { PH_PRESS = 1, PH_RELEASE = 2 };

static struct {
    int active, kind;
    uint32_t count, index;
    uint64_t interval, duration; /* timer ticks */
    uint64_t next_on, off_at;
    uint64_t gap, off_done; /* minimum off time between pulses; when the last pulse went off */
    int sol_on;
    int waiting, no_dut;
    struct lm m; /* onset -> report window (match.c) */
    /* sensor jig: drive start */
    int have_sense;
    uint64_t t_cmd, t_sense;
    /* click/key: closer state and phase of the current cycle */
    int closer_on, phase, onset_act;
    uint64_t t_act;
} run;

/* Click/key configuration (CLICKCH), kept across runs. */
static struct click_cfg cfg;

/* last DUT state seen (all reports, run or not): the condition at window open */
static struct hid_state dut_last;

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

/* Result flags (match.h): 0 = report captured, 1 = no onset edge (MOTION /
 * SENSE), 2 = onset but no matching report, 3 = no DUT configured, 4 = a
 * report may have been lost, 5 = target already in that state at the onset.
 * Sensor: drive start is the sensed SW falling edge when seen (drive=sense),
 * else the gate command (drive=cmd). drive_us = sensed edge - command, -1 if
 * none. The latency column is 0 (placeholder) when the flag is not 0. */
static int close_window(struct lm_result *r)
{
    lm_close(&run.m, r);
    run.waiting = 0;
    return (r->flag != LM_OK && run.no_dut) ? LM_NO_DUT : r->flag;
}

static void sensor_result(void)
{
    struct lm_result r;
    int flag = close_window(&r);
    uint64_t t0 = t_drive();
    double motion = r.have_onset ? tb_us(r.t_onset - t0) : -1.0;
    double latency = flag == 0 ? tb_us(r.t_report - r.t_onset) : 0.0;
    double total = flag == 0 ? tb_us(r.t_report - t0) : -1.0;
    double drive = run.have_sense ? tb_us(run.t_sense - run.t_cmd) : -1.0;
    out("RES;%lu,%ld,%d;motion_us=%.3f;total_us=%.3f;drive=%s;drive_us=%.3f", (unsigned long)run.index,
        (long)(latency + 0.5), flag, motion, total, run.have_sense ? "sense" : "cmd", drive);
}

static int target_down(const struct hid_state *s)
{
    const struct click_cfg *c = &cfg;
    return c->kind == 'k' ? hid_key_down(s, (uint8_t)c->target) : hid_button_down(s, (uint8_t)c->target);
}

/* Onset of the current window: the closer command (act), or the first SENSE
 * edge towards the closed (press) / open (release) node level.
 * matrix: the read line only follows the switch while its scan line is
 * driven, so the release can never be seen on the node: release is act. */
static int phase_act(void)
{
    const struct click_cfg *c = &cfg;
    return c->act || (c->wiring == CW_MATRIX && run.phase == PH_RELEASE);
}
/* EV_SENSE level: 1 = node low. gnd and matrix (active-low scan) nodes go
 * low when closed, vcc nodes go high. */
static uint8_t phase_level(void)
{
    int closed_low = cfg.wiring != CW_VCC;
    return (uint8_t)(run.phase == PH_PRESS ? closed_low : !closed_low);
}

static void click_result(void)
{
    struct lm_result r;
    int flag = close_window(&r);
    double latency = flag == 0 ? tb_us(r.t_report - r.t_onset) : 0.0;
    double onset = r.have_onset ? tb_us(r.t_onset - run.t_act) : -1.0;
    double total = flag == 0 ? tb_us(r.t_report - run.t_act) : -1.0;
    out("RES;%lu,%ld,%d;edge=%s;onset=%s;onset_us=%.3f;total_us=%.3f;target=%c%u", (unsigned long)run.index,
        (long)(latency + 0.5), flag, run.phase == PH_PRESS ? "press" : "release", run.onset_act ? "act" : "sense",
        onset, total, cfg.kind, cfg.target);
}

static void window_open(uint64_t t, int stateful, int cond_now)
{
    run.waiting = 1;
    run.no_dut = !port_dut_ready();
    lm_open(&run.m, t, stateful, cond_now);
}

static void run_start(uint32_t interval_ms, uint32_t duration_ms, uint32_t count)
{
    actuators_off(); /* a run restarted mid-pulse must not leave the solenoid on */
    if (run.closer_on) port_closer(0);
    memset(&run, 0, sizeof(run));
    run.kind = RUN_SENSOR;
    run.interval = ms_to_ticks(interval_ms);
    run.duration = ms_to_ticks(duration_ms);
    run.gap = run.interval - run.duration;
    run.count = count;
    run.next_on = tb_now() + ms_to_ticks(10);
    run.active = 1;
    out("RUN;mode=mouse-move-latch;actuator=solenoid;interval_ms=%lu;duration_ms=%lu;count=%lu;capture=board-host",
        (unsigned long)interval_ms, (unsigned long)duration_ms, (unsigned long)count);
}

static const char *const wiring_name[] = {"gnd", "vcc", "matrix"};

static void click_start(uint32_t interval_ms, uint32_t hold_ms, uint32_t count)
{
    actuators_off();
    if (run.closer_on) port_closer(0);
    memset(&run, 0, sizeof(run));
    run.kind = RUN_CLICK;
    run.interval = ms_to_ticks(interval_ms);
    run.duration = ms_to_ticks(hold_ms);
    run.gap = run.interval - run.duration;
    run.count = count;
    run.next_on = tb_now() + ms_to_ticks(10);
    run.active = 1;
    out("RUN;mode=%s;actuator=closer;interval_ms=%lu;duration_ms=%lu;count=%lu;target=%c%u;wiring=%s;onset=%s;"
        "capture=board-host",
        cfg.kind == 'k' ? "key" : "click", (unsigned long)interval_ms, (unsigned long)hold_ms, (unsigned long)count,
        cfg.kind, cfg.target, wiring_name[cfg.wiring], cfg.act ? "act" : "sense");
}

/* Click/key run: each cycle closes the closer (press window) for `duration`,
 * opens it (release window) for interval - duration, both measured from the
 * actual close / open time (never from a nominal schedule: poll slip only
 * shifts later cycles, it never shortens a window or the off gap). The press window ends at
 * the open command, the release window at the next close: those are the
 * timeouts. A matched window reports at once (ctl_report). */
static void click_poll(uint64_t now)
{
    if (!run.active) return;
    if (run.closer_on) {
        if (now < run.off_at) return;
        if (run.waiting) click_result(); /* press window timed out */
        run.t_act = port_closer(0);
        run.closer_on = 0;
        run.off_done = run.t_act;
        /* the release window and the next close run from the actual open,
         * so a late poll never cuts the window short of the enforced gap */
        run.next_on = run.t_act + run.gap;
        run.phase = PH_RELEASE;
        window_open(run.t_act, 1, !target_down(&dut_last));
        run.onset_act = phase_act();
        if (run.onset_act) lm_onset(&run.m, run.t_act);
        return;
    }
    if (now < run.next_on) return;
    if (run.waiting) click_result(); /* release window timed out */
    if (run.index >= run.count) {
        run.active = 0;
        out("DONE;count=%lu;capture=board-host", (unsigned long)run.count);
        return;
    }
    if (run.index > 0 && now < run.off_done + run.gap) return;
    run.index++;
    run.t_act = port_closer(1);
    run.closer_on = 1;
    run.off_at = run.t_act + run.duration; /* from the actual close */
    run.phase = PH_PRESS;
    window_open(run.t_act, 1, target_down(&dut_last));
    run.onset_act = phase_act();
    if (run.onset_act) lm_onset(&run.m, run.t_act);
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
    if (run.kind == RUN_CLICK) {
        click_poll(now);
        return;
    }
    if (!run.active || run.sol_on) return;
    if (now < run.next_on) return;
    if (run.waiting) sensor_result(); /* window timed out: flag 1, 2, 3 or 4 */
    if (run.index >= run.count) {
        run.active = 0;
        out("DONE;count=%lu;capture=board-host", (unsigned long)run.count);
        return;
    }
    if (run.index > 0 && now < run.off_done + run.gap) return;
    run.index++;
    run.have_sense = 0;
    sol_drive(1);
    window_open(run.t_cmd, 0, 0);
    run.next_on += run.interval;
}

static void matched(void)
{
    if (!lm_done(&run.m)) return;
    if (run.kind == RUN_CLICK) click_result();
    else sensor_result();
}

void ctl_event(const struct event *e)
{
    if (!run.active || !run.waiting) return;
    if (run.kind == RUN_CLICK) {
        /* first edge of the closer's SENSE node after the command towards
         * the level of this phase (closed at press, open at release):
         * chatter or a glitch the other way before it does not count, later
         * edges (bounce, matrix scan pulses) are ignored by lm_onset */
        if (e->kind == EV_SENSE && !run.onset_act && e->t >= run.t_act &&
            e->level == phase_level())
            lm_onset(&run.m, e->t);
    } else if (e->kind == EV_SOLSENSE && e->level == 0 && !run.have_sense && !run.m.have_onset && e->t >= run.t_cmd) {
        run.t_sense = e->t;
        run.have_sense = 1;
    } else if (e->kind == EV_MOTION && e->level == 1 && !run.m.have_onset && e->t > t_drive()) {
        lm_onset(&run.m, e->t);
    }
    matched();
}

void ctl_report(const struct dut_report *r)
{
    dut_last = *r->state;
    if (!run.active || !run.waiting) return;
    int cond;
    if (run.kind == RUN_CLICK) cond = run.phase == PH_PRESS ? target_down(r->state) : !target_down(r->state);
    else cond = r->motion;
    lm_report(&run.m, r->t, cond, r->gap);
    matched();
}

void ctl_dut_lost(uint64_t t)
{
    if (run.active && run.waiting) lm_lost(&run.m, t);
}

void ctl_dut_reset(void) { memset(&dut_last, 0, sizeof(dut_last)); }

int ctl_run_active(void) { return run.active; }

/* ------------------------------------------------------------ commands */
static uint8_t stop_ack_pending;
static uint32_t rx_dropped_reported;

static void ctl_stop(void)
{
    run.active = 0;
    run.waiting = 0;
    run.closer_on = 0; /* port_stop_board opens the closer */
    actuators_off();
    port_stop_board();
    stop_ack_pending = 1;
}

/* "<b<n>|k<usage>>", wiring, onset -> c; -1 if invalid. NULL wiring = gnd,
 * NULL onset = sense. */
static int click_cfg_parse(struct click_cfg *c, const char *tg, const char *wiring, const char *onset)
{
    memset(c, 0, sizeof(*c));
    if (!tg || (tg[0] != 'b' && tg[0] != 'k') || !tg[1]) return -1;
    char *end;
    long v = strtol(tg + 1, &end, 0);
    if (*end || (tg[0] == 'b' && (v < 1 || v > 32)) || (tg[0] == 'k' && (v < 4 || v > 255))) return -1;
    c->kind = tg[0];
    c->target = (uint16_t)v;
    if (!wiring || !strcmp(wiring, "gnd")) c->wiring = CW_GND;
    else if (!strcmp(wiring, "vcc")) c->wiring = CW_VCC;
    else if (!strcmp(wiring, "matrix")) c->wiring = CW_MATRIX;
    else return -1;
    if (onset && strcmp(onset, "sense") && strcmp(onset, "act")) return -1;
    c->act = (uint8_t)(onset && !strcmp(onset, "act"));
    return 0;
}

static void command(char *s)
{
    char *cmd = strtok(s, " ");
    char *a1 = strtok(NULL, " ");
    char *a2 = strtok(NULL, " ");
    char *a3 = strtok(NULL, " ");
    char *a4 = strtok(NULL, " ");
    if (!cmd) return;
    /* EMRUN: alias kept for older web pages; the jig is driven by the solenoid */
    if (!strcmp(cmd, "SOLRUN") || !strcmp(cmd, "EMRUN")) {
        long iv = a1 ? atol(a1) : 0, du = a2 ? atol(a2) : 0, n = a3 ? atol(a3) : 0;
        if (iv <= 0 || du <= 0 || du >= iv || du > (long)(CTL_MAX_ON_MS - CTL_GUARD_MARGIN_MS) || n <= 0 || n > 100000)
            out("ERR;cmd=%s;reason=args", cmd);
        else
            run_start((uint32_t)iv, (uint32_t)du, (uint32_t)n);
    } else if (!strcmp(cmd, "CLICKCH")) {
        /* CLICKCH <b<n>|k<usage>|off> [gnd|vcc|matrix] [sense|act] */
        struct click_cfg c;
        if (!a1 || (strcmp(a1, "off") && click_cfg_parse(&c, a1, a2, a3) < 0) || a4 || (!strcmp(a1, "off") && a2)) {
            out("ERR;cmd=CLICKCH;reason=args");
        } else if (run.active && run.kind == RUN_CLICK) {
            out("ERR;cmd=CLICKCH;reason=busy");
        } else if (!strcmp(a1, "off")) {
            memset(&cfg, 0, sizeof(cfg));
            out("CLICKCH;target=off");
        } else {
            cfg = c;
            out("CLICKCH;target=%c%u;wiring=%s;onset=%s", c.kind, c.target, wiring_name[c.wiring],
                c.act ? "act" : "sense");
        }
    } else if (!strcmp(cmd, "CLICKRUN")) {
        /* CLICKRUN <interval_ms> <hold_ms> <count>   target and wiring set up by CLICKCH */
        long iv = a1 ? atol(a1) : 0, du = a2 ? atol(a2) : 0, n = a3 ? atol(a3) : 0;
        if (iv <= 0 || iv > 60000 || du <= 0 || du >= iv || n <= 0 || n > 100000 || a4)
            out("ERR;cmd=CLICKRUN;reason=args");
        else if (!cfg.kind)
            out("ERR;cmd=CLICKRUN;reason=unconfigured");
        else
            click_start((uint32_t)iv, (uint32_t)du, (uint32_t)n);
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
    memset(&cfg, 0, sizeof(cfg));
    memset(&dut_last, 0, sizeof(dut_last));
    stop_ack_pending = 0;
    rx_dropped_reported = 0;
}
