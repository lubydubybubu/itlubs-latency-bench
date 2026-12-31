/* Host test for STOP: src/ctl.c + src/cmdq.c, linked unchanged, with fake
 * ports. Build and run: make -C firmware/h743/test
 *
 * The fake GPIO records the solenoid gate (SOL_IN), EM OUT IN1/IN2 and
 * MARKER. Every time STOPPED is written the test checks that all of them are
 * off. USB bytes ("the ISR") are delivered
 *   - between main-loop passes,
 *   - at every point inside ctl_commands() where interrupts are enabled
 *     (ctl_test_isr_point), and
 *   - raised while interrupts are disabled (inside the critical section of
 *     cmdq_next(), sol_drive(), actuators_off()): as on Cortex-M the IRQ stays
 *     pending and its handler runs when interrupts are re-enabled.
 * The last case is the reviewed race: SOLRUN/EMRUN then STOP arriving between
 * the STOP check and the pop while the solenoid is on.
 *
 * The fake board also models the hardware guard (guard.c): port_guard_pulse
 * arms a one-shot cutoff and an output going high while all were low starts
 * the max-on timer; when time passes a deadline every output is forced off at
 * that instant. Every on period of every output is measured. (The real
 * guard.c, its TIM1 hardware cutoff and expiry latch are tested at register
 * level in test_guard.c.)
 *
 *   ./test_ctl                 all cases
 *   ./test_ctl legacy|astra|sweep|guard|dut|drain|click|state|stim|closer|failsafe|sol|fuzz|iwdg   one group */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cmdq.h"
#include "ctl.h"
#include "iwdg.h"
#include "loop.h"
#include "timebase.h"

/* ------------------------------------------------------------ fake board */
static int pin_sol, pin_em1, pin_em2, pin_marker, closers_open_calls;
static uint64_t now_t;
static char log_buf[131072]; /* 300 sensor RES lines with the 0.11.8 slide fields */
static int ack_fail; /* STOPPED writes to fail before one succeeds */
static int stopped_count, stopped_bad;

static int irq_off;            /* nesting-free PRIMASK model */
static const char *isr_bytes;  /* bytes the next "interrupt" delivers */
static int isr_mode, isr_point, isr_save_n, save_calls;
static int irq_pending;
enum { ISR_NONE, ISR_AT_POINT, ISR_IN_CRITICAL };

/* every byte "the host" sends goes through here; the heartbeat filler below
 * only adds a byte between whole lines */
static uint8_t rx_last = '\n';
/* '\x01' in the byte stream: the host drops DTR here (usbd_cdc_if.c calls
 * cmdq_port_closed in the same interrupt context as the bytes); '\x02': the
 * CDC is de-initialized (USB reset) */
#define PORT_CLOSE "\x01"
#define USB_RESET "\x02"
static void rx(uint8_t c)
{
    if (c == 1 || c == 2) {
        cmdq_port_closed(c == 1 ? CMDQ_WHY_PORT : CMDQ_WHY_USB);
        rx_last = '\n';
        return;
    }
    rx_last = c;
    cmdq_rx_byte(c);
}

static void deliver(void)
{
    assert(!irq_off); /* the ISR never runs with interrupts disabled */
    const char *s = isr_bytes;
    isr_bytes = NULL;
    while (s && *s) rx((uint8_t)*s++);
}

uint32_t port_irq_save(void)
{
    uint32_t prev = (uint32_t)irq_off;
    irq_off = 1;
    save_calls++;
    if (isr_mode == ISR_IN_CRITICAL && isr_bytes && save_calls == isr_save_n) irq_pending = 1; /* IRQ raised now */
    return prev;
}

void port_irq_restore(uint32_t s)
{
    irq_off = (int)s;
    if (!irq_off && irq_pending) { /* pended IRQ is taken as soon as PRIMASK clears */
        irq_pending = 0;
        deliver();
    }
}

void ctl_test_isr_point(int where)
{
    if (isr_mode == ISR_AT_POINT && isr_bytes && where == isr_point) deliver();
}

/* ---- guard model and on-period tracking ---- */
enum { P_SOL, P_EM1, P_EM2, P_MARKER, NPIN };
static int *const pins[NPIN] = {&pin_sol, &pin_em1, &pin_em2, &pin_marker};
static int guard_hw = 1;            /* 0: software only (tests ctl.c alone) */
static uint64_t guard_cut_at;       /* pulse cutoff deadline, 0 = idle */
static uint64_t guard_maxon_at;     /* max-on deadline, 0 = idle */
static int guard_trips;
static uint64_t on_since[NPIN];
static uint64_t on_limit[NPIN];     /* ticks allowed for the current on period, 0 = unchecked */
static uint64_t max_on[NPIN];       /* longest finished on period */
static int on_over;                 /* on periods longer than their limit */
static uint64_t sol_last_off;       /* for the minimum off gap */
static uint64_t gap_min_seen;
static uint64_t cur_duration;       /* duration of the run last started (ticks), from RUN; */
static uint64_t cur_gap;            /* interval - duration of that run */
static int done_count, done_bad;

int closer_state;
static void closer_off(uint64_t t);
static int any_pin(void) { return pin_sol || pin_em1 || pin_em2 || pin_marker || closer_state; }

/* every solenoid pulse and every EM OUT coil drive (IN1 or IN2 high), pin
 * on to pin off: the 0.11.6 limiter's duty bound is checked on these */
#define PT_MAX 4096
struct ptrace {
    uint64_t on[PT_MAX], off[PT_MAX];
    int n, is_on;
};
static struct ptrace tr_sol, tr_em;
static void pt_edge(struct ptrace *p, int v, uint64_t t)
{
    if (v && !p->is_on && p->n < PT_MAX) p->on[p->n] = t;
    if (!v && p->is_on && p->n < PT_MAX) p->off[p->n++] = t;
    p->is_on = v;
}

static void pin_set(int i, int v, uint64_t t)
{
    if (i == P_SOL) pt_edge(&tr_sol, v, t);
    if (i == P_EM1 || i == P_EM2) pt_edge(&tr_em, v || (i == P_EM1 ? pin_em2 : pin_em1), t);
    if (v && !*pins[i]) {
#ifndef FAKE_NO_MAXON
        if (guard_hw && (!any_pin() || !guard_maxon_at)) guard_maxon_at = t + ms_to_ticks(CTL_MAX_ON_MS);
#endif
        on_since[i] = t;
        on_limit[i] = (i == P_SOL || i == P_MARKER) ? cur_duration + ms_to_ticks(CTL_GUARD_MARGIN_MS) : 0;
        if (i == P_SOL && sol_last_off && t - sol_last_off < gap_min_seen) gap_min_seen = t - sol_last_off;
    } else if (!v && *pins[i]) {
        uint64_t d = t - on_since[i];
        if (d > max_on[i]) max_on[i] = d;
        if (on_limit[i] && d > on_limit[i]) on_over++;
        if (d > ms_to_ticks(CTL_MAX_ON_MS)) on_over++;
        if (i == P_SOL) sol_last_off = t;
    }
    *pins[i] = v;
}

void port_guard_pulse(uint32_t us)
{
    uint64_t at = now_t + (uint64_t)us * (TB_HZ / 1000000u);
    if (!guard_hw) return;
#ifndef FAKE_GUARD_EXTENDS
    if (guard_cut_at && any_pin() && guard_cut_at <= at) return; /* never later while on (guard.c) */
#endif
    guard_cut_at = at;
}

/* The guard "ISR": every output off at the deadline. */
static void guard_fire(uint64_t at)
{
    if (any_pin()) guard_trips++;
    for (int i = 0; i < NPIN; i++) pin_set(i, 0, at);
    if (closer_state) closer_off(at); /* the closer is ISR-guarded like MARKER (guard.c, 0.11.5) */
}

/* Time passes: guard deadlines fire in order at their exact time. */
static void set_time(uint64_t t)
{
    for (;;) {
        uint64_t d = 0;
        if (guard_cut_at && guard_cut_at <= t) d = guard_cut_at;
        if (guard_maxon_at && guard_maxon_at <= t && (!d || guard_maxon_at < d)) d = guard_maxon_at;
        if (!d) break;
        if (d == guard_cut_at) guard_cut_at = 0;
        if (d == guard_maxon_at) guard_maxon_at = 0;
        guard_fire(d);
    }
    now_t = t;
}

static uint64_t sol_off_write; /* ticks a port_sol(0) write takes; the pin is low at its end */
void port_sol(int on)
{
    if (!on && pin_sol) now_t += sol_off_write;
    pin_set(P_SOL, on, now_t);
}
void port_em(int in1, int in2) { pin_set(P_EM1, in1, now_t), pin_set(P_EM2, in2, now_t); }
void port_marker(int on) { pin_set(P_MARKER, on, now_t); }
void port_stop_board(void) { closers_open_calls++; }
int dut_ready = 1;
int port_dut_ready(void) { return dut_ready; }
static int capture_busy; /* MCAP busy (main.c mcap_busy) */
int port_capture_busy(void) { return capture_busy; }
static uint32_t rng_next = 0xc0ffee01u; /* port_rng_seed: what the "hardware RNG" returns next */
uint32_t port_rng_seed(int *hw)
{
    *hw = 1;
    return rng_next;
}
static uint64_t closer_on_since, closer_max_on; /* longest closure */
#define CL_TRACE 4096
static uint64_t cl_on_t[CL_TRACE], cl_off_t[CL_TRACE]; /* every closure (on, off) */
static int cl_n;
static void closer_off(uint64_t t)
{
    if (t - closer_on_since > closer_max_on) closer_max_on = t - closer_on_since;
    if (cl_n < CL_TRACE) cl_off_t[cl_n++] = t;
    closer_state = 0;
}
uint64_t port_closer(int on)
{
    if (on && !closer_state) {
#ifndef FAKE_NO_MAXON
        if (guard_hw && (!any_pin() || !guard_maxon_at)) guard_maxon_at = now_t + ms_to_ticks(CTL_MAX_ON_MS);
#endif
        closer_on_since = now_t;
        if (cl_n < CL_TRACE) cl_on_t[cl_n] = now_t;
        closer_state = 1;
    }
    if (!on && closer_state) closer_off(now_t);
    return now_t;
}
static int fake_latched;
uint32_t port_guard_trips(void) { return (uint32_t)guard_trips; }
uint32_t port_guard_latched(void) { return (uint32_t)fake_latched; }
uint64_t tb_now(void) { return now_t; }

static uint32_t ev_drop_n; /* event-queue drops (ctl.c: a lost SLIDE edge makes the sample ambiguous) */
uint32_t ev_drops(void) { return ev_drop_n; }
static struct event evq[64];
static int ev_n;
void ev_push(const struct event *e)
{
    assert(ev_n < 64);
    evq[ev_n++] = *e;
}

static char last_write[CTL_LINE_MAX + 8];
static unsigned last_write_n;
int port_write(const char *s, uint16_t n)
{
    char line[CTL_LINE_MAX + 8];
    assert(n < sizeof line);
    memcpy(line, s, n);
    line[n] = 0;
    memcpy(last_write, s, n);
    last_write[n] = 0;
    last_write_n = n;
    line[strcspn(line, "\r\n")] = 0;
    if (!strcmp(line, "STOPPED")) {
        if (ack_fail > 0) {
            ack_fail--;
            return -1; /* CDC busy */
        }
        stopped_count++;
        if (pin_sol || pin_em1 || pin_em2 || pin_marker) {
            fprintf(stderr, "STOPPED written with outputs on: sol=%d em=%d/%d marker=%d\n", pin_sol, pin_em1,
                    pin_em2, pin_marker);
            stopped_bad++;
        }
    }
    if (!strncmp(line, "DONE;", 5)) {
        done_count++;
        if (pin_sol || pin_marker) done_bad++;
    }
    const char *du = strstr(line, ";duration_ms=");
    if (!strncmp(line, "RUN;", 4) && du) {
        const char *iv = strstr(line, ";interval_ms=");
        cur_duration = ms_to_ticks((uint32_t)atol(du + 13));
        cur_gap = ms_to_ticks((uint32_t)atol(iv + 13)) - cur_duration;
        /* STIM rand/ab: the longest hold the run may command, minimum off 1 ms */
        const char *hm = strstr(line, ";hold_max_ms=");
        if (hm && ms_to_ticks((uint32_t)atol(hm + 13)) > cur_duration) cur_duration = ms_to_ticks((uint32_t)atol(hm + 13));
        if (hm) cur_gap = ms_to_ticks(1);
        sol_last_off = 0; /* a new run: the gap rule starts again */
    }
    if (strlen(log_buf) + strlen(line) + 2 < sizeof log_buf) {
        strcat(log_buf, line);
        strcat(log_buf, "|");
    }
    return 0;
}

void port_command(char *cmd, char *a1, char *a2, char *a3)
{
    (void)a1, (void)a2, (void)a3;
    if (!strcmp(cmd, "STATUS")) out("STATE");
    else out("ERR;cmd=%s;reason=unknown", cmd);
}

/* ------------------------------------------------------------ helpers */
static void pump_events(void)
{
    for (int i = 0; i < ev_n; i++) ctl_event(&evq[i]);
    ev_n = 0;
}

static int auto_hb = 1; /* the host sends a byte every pass (pages: STATUS every 1-2 s) */
static void loop_pass(void)
{
    if (auto_hb && (rx_last == '\n' || rx_last == '\r')) rx('\n'); /* an empty line: heartbeat only */
    save_calls = 0;
    ctl_commands();
    ctl_poll(now_t);
    pump_events();
    assert(!irq_off);
}

static void feed(const char *s)
{
    while (*s) rx((uint8_t)*s++);
}

static void reset(void)
{
    cmdq_reset();
    ctl_reset();
    pin_sol = pin_em1 = pin_em2 = pin_marker = closers_open_calls = 0;
    now_t = 0;
    guard_hw = 1;
    guard_cut_at = guard_maxon_at = 0;
    guard_trips = on_over = done_count = done_bad = 0;
    memset(on_since, 0, sizeof on_since);
    memset(on_limit, 0, sizeof on_limit);
    memset(max_on, 0, sizeof max_on);
    sol_last_off = 0;
    gap_min_seen = UINT64_MAX;
    cur_duration = cur_gap = 0;
    log_buf[0] = 0;
    ack_fail = stopped_count = stopped_bad = 0;
    irq_off = irq_pending = 0;
    isr_bytes = NULL;
    isr_mode = ISR_NONE;
    ev_n = 0;
    closer_state = 0;
    closer_on_since = closer_max_on = 0;
    cl_n = 0;
    fake_latched = 0;
    auto_hb = 1;
    rx_last = '\n';
    sol_off_write = 0;
    ctl_reset(); /* again, now that the fake clock and guard are reset */
    memset(&tr_sol, 0, sizeof tr_sol);
    memset(&tr_em, 0, sizeof tr_em);
    /* The groups written before 0.11.6 exercise STOP ordering, the pulse
     * timing and the hardware guard with pulses up to 498 ms at up to
     * 498/499 duty, which the solenoid limit now refuses: they run with the
     * limiter at 498 ms / 100 % (it never binds there: refill = elapsed time).
     * reset_prod() keeps the production limits (groups sol, fuzz). */
    ctl_test_limits(CTL_MAX_ON_MS - CTL_GUARD_MARGIN_MS, 100, 100);
}

/* reset() with the production limits (solenoid 100 ms / 20 %, EM OUT 20 %) */
static void reset_prod(void)
{
    reset();
    ctl_reset();
}

static void drain(void)
{
    for (int i = 0; i < 16; i++) loop_pass();
}

static void advance_ms(uint32_t ms) { set_time(now_t + ms_to_ticks(ms)); }
static void loop_pass(void);
/* ms of main loop passing every 100 us (no guard cut from a stalled loop) */
static void run_ms(uint32_t ms)
{
    for (uint32_t i = 0; i < ms * 10u; i++) {
        set_time(now_t + ms_to_ticks(1) / 10u);
        loop_pass();
    }
}
static void at_ms(double ms) { set_time((uint64_t)(ms * (TB_HZ / 1000u))); }

/* After the last STOPPED: no run was started by a line sent before the STOP,
 * no run is active, every output is off, and STOPPED never saw an output on. */
static void check_stopped(const char *what)
{
    const char *st = strstr(log_buf, "STOPPED|"), *last = st;
    while (st && (st = strstr(st + 1, "STOPPED|"))) last = st;
    if (!last || stopped_bad || strstr(last, "RUN;") || ctl_run_active() || pin_sol || pin_em1 || pin_em2) {
        fprintf(stderr, "FAIL %s: log %s run=%d sol=%d em=%d/%d bad=%d\n", what, log_buf, ctl_run_active(), pin_sol,
                pin_em1, pin_em2, stopped_bad);
        exit(1);
    }
}

/* Start a run and advance until the solenoid is on (mid-pulse). */
static void run_until_solenoid_on(void)
{
    feed("SOLRUN 300 150 110\r\n");
    loop_pass();
    assert(ctl_run_active());
    advance_ms(11);
    loop_pass();
    assert(pin_sol == 1 && pin_marker == 1);
    log_buf[0] = 0;
}

static const char BURST[] = "STATUS\r\nSOLRUN 300 150 110\r\nSTOP\r\n";

static int legacy(void)
{
    int n = 0;

    /* 1. The whole burst arrives before the main loop runs. */
    reset();
    feed(BURST);
    drain();
    check_stopped("burst before loop");
    assert(!strcmp(log_buf, "STOPPED|"));
    n++;

    /* 2. Burst delivered byte by byte with 0..3 main-loop passes at each cut. */
    size_t len = strlen(BURST);
    for (size_t cut = 0; cut <= len; cut++) {
        for (int passes = 0; passes <= 3; passes++) {
            reset();
            for (size_t i = 0; i < len; i++) {
                if (i == cut)
                    for (int p = 0; p < passes; p++) loop_pass();
                rx((uint8_t)BURST[i]);
            }
            drain();
            char what[64];
            snprintf(what, sizeof what, "cut=%zu passes=%d", cut, passes);
            check_stopped(what);
            n++;
        }
    }

    /* 3. Reviewed race (cf8b394): the solenoid is on, and EMRUN (or SOLRUN)
     * then STOP arrive between the STOP check and the pop. Delivered as an
     * IRQ raised inside each critical section of a pass (taken at restore),
     * and at each interrupts-enabled point of ctl_commands(). STOPPED must
     * see every output off; nothing sent before the STOP may start a run. */
    static const char *const RACE[] = {"EMRUN 300 150 110\r\nSTOP\r\n", "SOLRUN 300 150 110\r\nSTOP\r\n",
                                       "STATUS\r\nEMRUN 300 150 110\r\nSTOP\r\n"};
    for (int r = 0; r < 3; r++) {
        for (int save_n = 1; save_n <= 4; save_n++) {
            reset();
            run_until_solenoid_on();
            isr_mode = ISR_IN_CRITICAL;
            isr_save_n = save_n;
            isr_bytes = RACE[r];
            loop_pass();
            if (isr_bytes) { /* this pass had fewer critical sections */
                isr_bytes = NULL;
                continue;
            }
            drain();
            char what[80];
            snprintf(what, sizeof what, "race critical r=%d save=%d", r, save_n);
            check_stopped(what);
            if (strstr(log_buf, "RUN;")) { /* the run line preceded the STOP: it must never run */
                fprintf(stderr, "FAIL %s: pre-STOP run line executed (log %s)\n", what, log_buf);
                exit(1);
            }
            n++;
        }
        for (int point = 0; point <= 3; point++) {
            reset();
            run_until_solenoid_on();
            isr_mode = ISR_AT_POINT;
            isr_point = point;
            isr_bytes = RACE[r];
            loop_pass();
            loop_pass();
            if (isr_bytes) {
                isr_bytes = NULL;
                continue;
            }
            drain();
            char what[80];
            snprintf(what, sizeof what, "race point r=%d point=%d", r, point);
            check_stopped(what);
            if (strstr(log_buf, "RUN;")) {
                fprintf(stderr, "FAIL %s: pre-STOP run line executed (log %s)\n", what, log_buf);
                exit(1);
            }
            n++;
        }
    }

    /* 4. The pre-fix failure directly: a run restarted while the solenoid is
     * on clears the run state; STOP must still drive the gate off. */
    reset();
    run_until_solenoid_on();
    feed("SOLRUN 300 150 110\r\n");
    loop_pass();
    assert(pin_sol == 0); /* run_start turns the solenoid off first */
    advance_ms(11);
    loop_pass();
    assert(pin_sol == 1);
    feed("STOP\r\n");
    drain();
    check_stopped("restart then stop");
    n++;

    /* 5. STOP drives EM OUT off too, whatever the state flags say. Since
     * 0.11.6 a SOLRUN is refused while EM OUT is driven (shared TIM1). */
    reset();
    feed("EMOUT FWD\r\n");
    loop_pass();
    assert(pin_em1 == 1 && pin_em2 == 0);
    feed("SOLRUN 300 50 110\r\n");
    loop_pass();
    if (ctl_run_active() || pin_sol || !strstr(log_buf, "ERR;cmd=SOLRUN;reason=em_on|")) {
        fprintf(stderr, "FAIL em + solenoid: SOLRUN with EM on: %s\n", log_buf);
        exit(1);
    }
    assert(pin_em1 == 1);
    feed("STOP\r\n");
    drain();
    check_stopped("em + solenoid");
    assert(closers_open_calls == 1);
    n++;

    /* 6. Anything sent after STOP runs normally (after STOPPED). */
    reset();
    feed(BURST);
    feed("SOLRUN 200 100 5\r\n");
    drain();
    assert(!strncmp(log_buf, "STOPPED|RUN;", 12));
    assert(ctl_run_active());
    n++;

    /* 7. STOPPED retried while the CDC is busy; lines sent after the STOP wait
     * until it is out, so STOPPED still sees every output off. */
    reset();
    run_until_solenoid_on();
    ack_fail = 3;
    feed("STOP\r\nSOLRUN 300 150 110\r\n");
    loop_pass();
    loop_pass();
    assert(stopped_count == 0 && !strstr(log_buf, "RUN;"));
    drain();
    assert(stopped_count == 1 && stopped_bad == 0);
    assert(!strncmp(log_buf, "STOPPED|RUN;", 12)); /* the later run starts only after STOPPED */
    n++;

    /* 8. Queue full and overflowing, then STOP: nothing queued runs, STOP is
     * not lost, overflow is still counted. */
    reset();
    for (int i = 0; i < CMDQ_DEPTH + 2; i++) feed("SOLRUN 300 150 110\r\n");
    feed("STOP\r\n");
    drain();
    check_stopped("overflow");
    assert(cmdq_dropped() == 2);
    assert(!strncmp(log_buf, "STOPPED|ERR;cmd=RX;reason=overflow;dropped=2|", 46));
    n++;

    /* 9. Two STOPs with a line between them, all before the loop. */
    reset();
    feed("SOLRUN 300 150 110\r\nSTOP\r\nEMRUN 300 150 110\r\nSTOP\r\n");
    drain();
    check_stopped("double stop");
    assert(!strstr(log_buf, "RUN;"));
    n++;

    /* 10. Index wrap: many cycles of line + STOP keep working past 256. */
    reset();
    for (int i = 0; i < 300; i++) {
        log_buf[0] = 0;
        feed("STATUS\r\n");
        loop_pass();
        feed("SOLRUN 300 150 110\r\nSTOP\r\n");
        drain();
        check_stopped("wrap");
    }
    n++;

    /* 11. No STOP: lines run in order; EMRUN is an alias of SOLRUN. */
    reset();
    feed("STATUS\r\nEMRUN 300 150 110\r\n");
    drain();
    assert(!strncmp(log_buf, "STATE|RUN;mode=mouse-move-latch;actuator=solenoid;", 50));
    n++;

    /* 12. Pairing: drive start = sensed SW falling edge, then MOTION, then
     * the DUT report. Times in ticks (200 MHz). */
    reset();
    feed("SOLRUN 300 150 1\r\n");
    loop_pass();
    advance_ms(10);
    loop_pass(); /* solenoid on at t_cmd = 10 ms */
    uint64_t t_cmd = now_t;
    struct event e = {0};
    e.kind = EV_SOLSENSE, e.level = 0, e.t = t_cmd + 200; /* +1 us */
    ctl_event(&e);
    e.kind = EV_MOTION, e.level = 1, e.t = t_cmd + 200 + 2000000; /* +10 ms */
    ctl_event(&e);
    struct hid_state st = {0};
    struct dut_report rp = {.t = t_cmd + 200 + 2000000 + 300000, .motion = 1, .dx = 3, .state = &st}; /* +1.5 ms */
    ctl_report(&rp);
    assert(strstr(log_buf, "RES;1,1500,0;motion_us=10000.000;total_us=11500.000;drive=sense;drive_us=1.000;stim=fixed;"));
    n++;

    return n;
}


/* ------------------------------------------------------------ actuator-on bounds */
static void fail(const char *what, const char *fmt, ...) __attribute__((format(printf, 2, 3), noreturn));
static void fail(const char *what, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "FAIL %s: ", what);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n  log: %.600s\n", log_buf);
    exit(1);
}

static double tms(uint64_t t) { return (double)t / (TB_HZ / 1000u); }

/* 13. Review of e36575b: "SOLRUN 10 9 1", the first pulse is late (12 ms)
 * so off_at (21 ms) is after next_on (20 ms). The run must not report DONE
 * at 20 ms with the solenoid on; the off edge is serviced at 21 ms and the
 * outputs stay off afterwards. Run with the guard model off (ctl.c alone)
 * and on. */
static int astra(void)
{
    int n = 0;
    for (int hw = 0; hw <= 1; hw++) {
        char what[48];
        snprintf(what, sizeof what, "astra delayed poll guard=%d", hw);
        reset();
        guard_hw = hw;
        feed("SOLRUN 10 9 1\r\n");
        loop_pass(); /* t = 0: run starts, first pulse due at 10 ms */
        at_ms(12);
        loop_pass(); /* late: pulse on at 12 ms, off_at = 21 ms */
        if (!pin_sol || !pin_marker) fail(what, "pulse not on at 12 ms");
        at_ms(20);
        loop_pass(); /* next_on (20 ms) passed, pulse still on */
        if (done_count) fail(what, "DONE at 20 ms with the pulse still on");
        if (!pin_sol) fail(what, "pulse cut before its 9 ms");
        at_ms(21);
        loop_pass();
        if (pin_sol || pin_marker) fail(what, "outputs on at 21 ms (off_at)");
        if (done_count != 1 || done_bad) fail(what, "DONE count=%d bad=%d", done_count, done_bad);
        at_ms(120);
        loop_pass();
        if (any_pin()) fail(what, "outputs on at 120 ms");
        if (max_on[P_SOL] != ms_to_ticks(9)) fail(what, "pulse %.3f ms, want 9", tms(max_on[P_SOL]));
        if (ctl_run_active()) fail(what, "run still active");
        n++;
    }
    /* The same with every poll late: the pulse stays exactly 9 ms when the
     * off poll is on time, and DONE always follows the off edge. */
    for (int hw = 0; hw <= 1; hw++) {
        for (int late = 0; late <= 30; late++) {
            char what[64];
            snprintf(what, sizeof what, "astra late=%d guard=%d", late, hw);
            reset();
            guard_hw = hw;
            feed("SOLRUN 10 9 2\r\n");
            loop_pass();
            at_ms(10 + late);
            loop_pass();
            for (double t = 10 + late + 0.5; t < 200; t += 0.5) {
                at_ms(t);
                loop_pass();
                if (pin_sol && now_t - on_since[P_SOL] >= cur_duration) fail(what, "on past off_at after a poll");
            }
            if (done_count != 1 || done_bad || any_pin() || on_over) fail(what, "done=%d bad=%d over=%d", done_count, done_bad, on_over);
            if (gap_min_seen < ms_to_ticks(1)) fail(what, "off gap %.3f ms < interval - duration", tms(gap_min_seen));
            n++;
        }
    }
    return n;
}

/* 14. Property sweep. Random interval/duration/count, random poll gaps
 * (jitter profiles from 50 us to 30 ms plus rare stalls up to 700 ms),
 * random STOP timing, random restarts and EMOUT. Checked:
 *   - DONE and STOPPED are written with every pulse output off;
 *   - after every poll, a pulse that is on is younger than its duration
 *     (ctl.c alone: the off edge is serviced on the first poll past off_at);
 *   - consecutive pulses are at least interval - duration apart;
 *   - with the guard model on, no output is ever on longer than duration +
 *     CTL_GUARD_MARGIN_MS (SOL, MARKER) or CTL_MAX_ON_MS (any), whatever the
 *     polls do; with it off, the same holds when polls are closer than the
 *     margin;
 *   - after DONE or STOPPED the outputs stay off. */
static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint32_t rnd(uint32_t n)
{
    rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17;
    return (uint32_t)(rng % n);
}

static int sweep(void)
{
    static const uint32_t gap_us[] = {50, 300, 1000, 5000, 30000};
    int n = 0, trip_runs = 0;
    for (int it = 0; it < 6000; it++) {
        int hw = it & 1;
        reset();
        guard_hw = hw;
        uint32_t iv = 2 + rnd(39), du = 1 + rnd(iv - 1), cnt = 1 + rnd(6);
        uint32_t gmax = gap_us[rnd(5)];
        int stalls = rnd(4) == 0;
        uint64_t run_len = ms_to_ticks(10 + iv * (cnt + 1));
        uint64_t stop_at = rnd(2) ? 1 + rnd((uint32_t)(run_len / 1000)) * 1000ull : 0;
        uint64_t restart_at = rnd(4) == 0 ? 1 + rnd((uint32_t)(run_len / 1000)) * 1000ull : 0;
        uint64_t em_at = rnd(4) == 0 ? 1 + rnd((uint32_t)(run_len / 1000)) * 1000ull : 0;
        int em_dir = rnd(2);
        char cmd[48], what[160];
        snprintf(what, sizeof what, "sweep it=%d guard=%d SOLRUN %u %u %u gmax=%uus stalls=%d stop=%.3f restart=%.3f em=%.3f",
                 it, hw, iv, du, cnt, gmax, stalls, tms(stop_at), tms(restart_at), tms(em_at));
        snprintf(cmd, sizeof cmd, "SOLRUN %u %u %u\r\n", iv, du, cnt);
        feed(cmd);
        int big_gaps = stalls || gmax >= CTL_GUARD_MARGIN_MS * 1000u;
        uint64_t end_at = 0;
        while (now_t < run_len * 3 + ms_to_ticks(20000)) {
            if (stop_at && now_t >= stop_at) {
                feed("STOP\r\n");
                stop_at = 0;
            }
            if (restart_at && now_t >= restart_at) {
                uint32_t iv2 = 2 + rnd(39), du2 = 1 + rnd(iv2 - 1);
                snprintf(cmd, sizeof cmd, "SOLRUN %u %u %u\r\n", iv2, du2, 1 + rnd(3));
                feed(cmd);
                restart_at = 0;
            }
            if (em_at && now_t >= em_at) {
                feed(em_dir ? "EMOUT FWD\r\n" : "EMOUT REV\r\n");
                em_at = 0;
            }
            loop_pass();
            if (pin_sol && now_t - on_since[P_SOL] >= cur_duration) fail(what, "pulse on %.3f ms after a poll, duration %.3f", tms(now_t - on_since[P_SOL]), tms(cur_duration));
            if (pin_marker != pin_sol) fail(what, "MARKER %d != SOL %d", pin_marker, pin_sol);
            if (done_bad || stopped_bad) fail(what, "DONE/STOPPED with outputs on (done_bad=%d stopped_bad=%d)", done_bad, stopped_bad);
            if (!ctl_run_active() && (pin_sol || pin_marker)) fail(what, "pulse output on with no run active");
            if (ctl_run_active()) end_at = 0;
            if (!end_at && !ctl_run_active() && !stop_at && !restart_at && (done_count || stopped_count)) end_at = now_t;
            if (end_at && now_t > end_at + ms_to_ticks(100)) break;
            uint64_t gap = 1 + rnd(gmax * (TB_HZ / 1000000u));
            if (stalls && rnd(40) == 0) gap = ms_to_ticks(1 + rnd(700));
            set_time(now_t + gap);
        }
        if (!end_at) fail(what, "run never ended");
        if (pin_sol || pin_marker) fail(what, "pulse outputs on at the end");
        if (hw || !big_gaps)
            if (on_over) fail(what, "on longer than allowed: sol %.3f marker %.3f em %.3f/%.3f ms (duration %.3f + %u ms)",
                              tms(max_on[P_SOL]), tms(max_on[P_MARKER]), tms(max_on[P_EM1]), tms(max_on[P_EM2]),
                              tms(cur_duration), CTL_GUARD_MARGIN_MS);
        if (guard_trips) trip_runs++;
        n++;
    }
    printf("sweep: %d runs, guard cut the outputs in %d of them\n", n, trip_runs);
    /* minimum off gap, single runs only (no restart) */
    for (int it = 0; it < 2000; it++) {
        reset();
        guard_hw = it & 1;
        uint32_t iv = 2 + rnd(39), du = 1 + rnd(iv - 1), cnt = 2 + rnd(5);
        uint32_t gmax = gap_us[rnd(5)];
        char cmd[48], what[96];
        snprintf(cmd, sizeof cmd, "SOLRUN %u %u %u\r\n", iv, du, cnt);
        snprintf(what, sizeof what, "sweep gap it=%d %s", it, cmd);
        feed(cmd);
        while (!done_count && !stopped_count && now_t < ms_to_ticks(10000)) {
            loop_pass();
            set_time(now_t + 1 + rnd(gmax * (TB_HZ / 1000000u)));
        }
        /* 0.11.5: a pulse the guard had to cut (a poll later than the 2 ms
         * margin) ends the run with a fail-safe stop instead of DONE */
        int fs_stop = stopped_count && guard_trips && strstr(log_buf, "ERR;cmd=FAILSAFE;reason=guard|STOPPED|");
        if ((!done_count && !fs_stop) || done_bad || stopped_bad || any_pin())
            fail(what, "done=%d stopped=%d trips=%d bad=%d", done_count, stopped_count, guard_trips, done_bad);
        if (gap_min_seen < ms_to_ticks(iv - du)) fail(what, "off gap %.3f ms < %u", tms(gap_min_seen), iv - du);
        n++;
    }
    return n;
}

/* 15. Hardware guard alone: the main loop stops polling (stuck, blocked in a
 * write) with an output on. The pulse cutoff ends a solenoid pulse at
 * duration + margin; EMOUT is cut at CTL_MAX_ON_MS; with the pulse cutoff
 * broken the max-on timer still ends any output at CTL_MAX_ON_MS. */
static int guard_cases(void)
{
    int n = 0;
    reset();
    feed("SOLRUN 300 150 3\r\n");
    loop_pass();
    advance_ms(10);
    loop_pass();
    if (!pin_sol) fail("guard hung loop", "pulse not on");
    advance_ms(5000); /* no polls at all */
    if (any_pin() || max_on[P_SOL] != ms_to_ticks(150 + CTL_GUARD_MARGIN_MS) || guard_trips != 1)
        fail("guard hung loop", "sol on %.3f ms trips=%d", tms(max_on[P_SOL]), guard_trips);
    n++;

    reset();
    feed("EMOUT FWD\r\n");
    loop_pass();
    if (!pin_em1) fail("guard em", "EM not on");
    for (int i = 0; i < 2000; i++) { /* main loop alive but never turns EM off */
        advance_ms(1);
        loop_pass();
    }
    if (any_pin() || max_on[P_EM1] != ms_to_ticks(CTL_MAX_ON_MS)) fail("guard em", "em on %.3f ms, still on=%d", tms(max_on[P_EM1]), pin_em1);
    n++;

    /* max-on independent of the pulse cutoff: cutoff never armed */
    reset();
    feed("EMOUT REV\r\n");
    loop_pass();
    guard_cut_at = 0; /* pulse cutoff lost */
    advance_ms(5000);
    if (any_pin() || max_on[P_EM2] != ms_to_ticks(CTL_MAX_ON_MS)) fail("guard max-on", "em on %.3f ms, still on=%d", tms(max_on[P_EM2]), pin_em2);
    n++;

    /* a held output does not re-arm max-on; since 0.11.6 a SOLRUN while EM
     * is held is refused (em_on) and never pulses SOL */
    reset();
    feed("EMOUT FWD\r\nSOLRUN 100 50 10\r\n");
    loop_pass();
    loop_pass();
    for (int i = 0; i < 2000; i++) {
        advance_ms(1);
        loop_pass();
    }
    if (max_on[P_EM1] > ms_to_ticks(CTL_MAX_ON_MS) || on_over || max_on[P_SOL])
        fail("guard no re-arm", "em on %.3f ms, sol on %.3f ms", tms(max_on[P_EM1]), tms(max_on[P_SOL]));
    n++;

    /* argument limit: a pulse may not need more than max-on */
    reset();
    feed("SOLRUN 1000 499 1\r\n");
    loop_pass();
    if (!strstr(log_buf, "ERR;cmd=SOLRUN;reason=args") || ctl_run_active()) fail("guard args", "accepted");
    n++;
    return n;
}

/* ------------------------------------------------------------ DUT host capture results (ctl.c + match.c)
 * The board's USB host hands decoded reports to ctl_report; closer and
 * SENSE/MOTION edges come as events. Checks the RES lines of the click/key
 * run (press and release), the sensor run with no DUT and with a lost
 * report, argument checks and STOP. */
#define US 200u /* ticks per microsecond */
static void edge(uint8_t kind, uint8_t ch, uint8_t level, uint64_t t)
{
    struct event e = {0};
    e.kind = kind, e.ch = ch, e.level = level, e.t = t;
    ctl_event(&e);
}
static void report(uint64_t t, uint32_t buttons, int key, int motion, int gap)
{
    static struct hid_state st;
    memset(&st, 0, sizeof st);
    st.buttons = buttons;
    if (key > 0) st.keys[key >> 3] |= (uint8_t)(1u << (key & 7));
    struct dut_report r = {.t = t, .gap = (uint8_t)gap, .motion = (uint8_t)motion, .dx = motion, .state = &st};
    ctl_report(&r);
}
#define EXPECT(sub)                                                                  \
    do {                                                                             \
        if (!strstr(log_buf, sub)) {                                                 \
            fprintf(stderr, "FAIL dut line %d: missing %s\n  log: %s\n", __LINE__, sub, log_buf); \
            exit(1);                                                                 \
        }                                                                            \
    } while (0)

static int dut_cases(void)
{
    int n = 0;

    /* click run: 2 cycles of 100 ms, closer held 40 ms, target button 1 */
    reset();
    log_buf[0] = 0;
    dut_ready = 1;
    feed("CLICKCH b1\r\n");
    loop_pass();
    EXPECT("CLICKCH;target=b1;wiring=gnd;onset=sense|");
    feed("CLICKRUN 100 40 2\r\n");
    loop_pass();
    EXPECT("RUN;mode=click;actuator=closer;interval_ms=100;duration_ms=40;count=2;target=b1;wiring=gnd;onset=sense;capture=board-host;stim=fixed|");
    advance_ms(10);
    loop_pass();
    if (closer_state != 1) fail("dut click", "closer not on");
    uint64_t t_on = now_t;
    edge(EV_SENSE, 0, 0, t_on + 1 * US);   /* glitch towards open: ignored */
    edge(EV_SENSE, 0, 1, t_on + 2 * US);   /* switch node closes */
    report(t_on + 100 * US, 0, -1, 1, 0);  /* motion only, button up */
    report(t_on + 702 * US, 1, -1, 0, 0);  /* button 1 down */
    EXPECT("RES;1,700,0;edge=press;onset=sense;onset_us=2.000;total_us=702.000;target=b1;stim=fixed;");
    advance_ms(40);
    loop_pass();
    if (closer_state != 0) fail("dut click", "closer not off");
    uint64_t t_off = now_t;
    edge(EV_SENSE, 0, 0, t_off + 3 * US);
    report(t_off + 253 * US, 0, -1, 0, 0);
    EXPECT("RES;1,250,0;edge=release;onset=sense;onset_us=3.000;total_us=253.000;target=b1;stim=fixed;");
    /* cycle 2: no SENSE edge on press (flag 1); release window: the button
     * was never reported down, so it is already up at the onset (flag 5) */
    advance_ms(60);
    loop_pass();
    report(now_t + 500 * US, 0, -1, 1, 0);
    advance_ms(40);
    loop_pass();
    EXPECT("RES;2,0,1;edge=press;onset=sense;onset_us=-1.000;total_us=-1.000;target=b1;stim=fixed;");
    edge(EV_SENSE, 0, 0, now_t + 3 * US);
    advance_ms(60);
    loop_pass();
    EXPECT("RES;2,0,5;edge=release;");
    EXPECT("DONE;count=2;capture=board-host;stim=fixed|");
    if (ctl_run_active()) fail("dut click", "run still active");
    n++;

    /* key run, onset = command, key usage 4 */
    reset();
    log_buf[0] = 0;
    feed("CLICKCH k0x04 gnd act\r\n");
    loop_pass();
    feed("CLICKRUN 50 20 1\r\n");
    loop_pass();
    EXPECT("RUN;mode=key;actuator=closer;interval_ms=50;duration_ms=20;count=1;target=k4;wiring=gnd;onset=act;");
    advance_ms(10);
    loop_pass();
    t_on = now_t;
    report(t_on + 400 * US, 0, 5, 0, 0);   /* another key */
    report(t_on + 1000 * US, 0, 4, 0, 0);
    EXPECT("RES;1,1000,0;edge=press;onset=act;onset_us=0.000;total_us=1000.000;target=k4;stim=fixed;");
    advance_ms(20);
    loop_pass();
    t_off = now_t;
    /* release: no report within the window -> flag 2 (timeout) */
    advance_ms(30);
    loop_pass();
    EXPECT("RES;1,0,2;edge=release;onset=act;onset_us=0.000;total_us=-1.000;target=k4;stim=fixed;");
    n++;

    /* press report lost (gap) between onset and the match: flag 4 */
    reset();
    log_buf[0] = 0;
    feed("CLICKCH b2\r\n");
    loop_pass();
    feed("CLICKRUN 100 40 1\r\n");
    loop_pass();
    advance_ms(10);
    loop_pass();
    t_on = now_t;
    edge(EV_SENSE, 0, 1, t_on + 2 * US);
    report(t_on + 900 * US, 2, -1, 0, 1);
    EXPECT("RES;1,0,4;edge=press;");
    n++;

    /* sensor run with no DUT configured: flag 3 even with a MOTION edge */
    reset();
    log_buf[0] = 0;
    dut_ready = 0;
    feed("SOLRUN 300 150 1\r\n");
    loop_pass();
    advance_ms(10);
    loop_pass();
    uint64_t t_cmd = now_t;
    edge(EV_MOTION, 0, 1, t_cmd + 10000 * US);
    run_ms(300);
    EXPECT("RES;1,0,3;motion_us=10000.000;total_us=-1.000;drive=cmd;drive_us=-1.000;stim=fixed;");
    dut_ready = 1;
    n++;

    /* sensor run: a loss after the MOTION edge, then a motion report: flag 4 */
    reset();
    log_buf[0] = 0;
    feed("SOLRUN 300 150 1\r\n");
    loop_pass();
    advance_ms(10);
    loop_pass();
    t_cmd = now_t;
    edge(EV_MOTION, 0, 1, t_cmd + 10000 * US);
    ctl_dut_lost(t_cmd + 10500 * US);
    report(t_cmd + 11000 * US, 0, -1, 1, 0);
    EXPECT("RES;1,0,4;motion_us=10000.000;total_us=-1.000;drive=cmd;");
    n++;

    /* sensor run: motion report handed in before its MOTION edge (separate
     * queues) still pairs, and a report before the edge does not */
    reset();
    log_buf[0] = 0;
    feed("SOLRUN 300 150 1\r\n");
    loop_pass();
    advance_ms(10);
    loop_pass();
    t_cmd = now_t;
    report(t_cmd + 9000 * US, 0, -1, 1, 0);
    report(t_cmd + 11000 * US, 0, -1, 1, 0);
    edge(EV_MOTION, 0, 1, t_cmd + 10000 * US);
    EXPECT("RES;1,1000,0;motion_us=10000.000;total_us=11000.000;drive=cmd;drive_us=-1.000;stim=fixed;");
    /* no slide-start contact edge (board v1.0, or J21 not wired): slide=none, fields -1 */
    EXPECT("dt_us=-1.000;slide=none;slide_us=-1.000;e2e_us=-1.000;wake_us=-1.000;gap_us=-1.000|");
    n++;

    /* sensor run, slide-start contact (0.11.8, board v1.1 J21): a spike right after the gate
     * command (solenoid switching) is discarded, the slide leaves the stop at +8 ms with contact
     * bounce (the first opening edge counts), MOTION at +10 ms, the report at +11 ms:
     * latency 1000 (MOTION-based), e2e 3000 (from the slide start), wake 2000 (the difference) */
    reset();
    log_buf[0] = 0;
    ctl_slide_line(0, now_t); /* boot read: contact closed (slide on the home stop) */
    feed("SOLRUN 300 50 1\r\n");
    loop_pass();
    advance_ms(10);
    loop_pass();
    t_cmd = now_t;
    edge(EV_SLIDE, 0, 1, t_cmd + 3 * US);       /* spike: open 1 us */
    edge(EV_SLIDE, 0, 0, t_cmd + 4 * US);       /* closed again for > 500 us */
    edge(EV_SLIDE, 0, 1, t_cmd + 8000 * US);    /* the slide leaves the home stop */
    edge(EV_SLIDE, 0, 0, t_cmd + 8002 * US);    /* bounce */
    edge(EV_SLIDE, 0, 1, t_cmd + 8005 * US);
    edge(EV_MOTION, 0, 1, t_cmd + 10000 * US);
    report(t_cmd + 11000 * US, 0, -1, 1, 0);
    EXPECT("RES;1,1000,0;motion_us=10000.000;total_us=11000.000;drive=cmd;drive_us=-1.000;stim=fixed;");
    EXPECT(";slide=contact;slide_us=8000.000;e2e_us=3000.000;wake_us=2000.000;gap_us=-1.000|");
    n++;
    {
        /* timeout: the slide opens, MOTION follows, no report: flag 2, slide and wake known, e2e -1;
         * the slide returning to the stop after the pulse does not undo the onset */
        reset();
        log_buf[0] = 0;
        ctl_slide_line(0, now_t); /* boot read: contact closed (slide on the home stop) */
        feed("SOLRUN 300 50 1\r\n");
        loop_pass();
        advance_ms(10);
        loop_pass();
        t_cmd = now_t;
        edge(EV_SLIDE, 0, 1, t_cmd + 7000 * US);
        edge(EV_MOTION, 0, 1, t_cmd + 9500 * US);
        edge(EV_SLIDE, 0, 0, t_cmd + 70000 * US); /* back on the stop after the pulse */
        run_ms(300);
        EXPECT("RES;1,0,2;motion_us=9500.000;total_us=-1.000;");
        EXPECT(";slide=contact;slide_us=7000.000;e2e_us=-1.000;wake_us=2500.000;gap_us=-1.000|");
        n++;
    }

    {
        /* slide=ambiguous keeps the MOTION-based result (latency 1000) and reports no e2e:
         *   0 review trace: a 60 us lift-off at +100 us, closed for 2840 us, departure at +3000 us
         *   1 an overcapture on the departure edge (timebase.c ch = 1)
         *   2 the contact was open at the command (never home), bounces closed and reopens
         *   3 an event-queue drop inside the window */
        for (int k = 0; k < 4; k++) {
            reset();
            log_buf[0] = 0;
            ctl_slide_line(k == 2 ? 1 : 0, now_t);
            feed("SOLRUN 300 50 1\r\n");
            loop_pass();
            advance_ms(10);
            loop_pass();
            t_cmd = now_t;
            if (k == 0) {
                edge(EV_SLIDE, 0, 1, t_cmd + 100 * US);
                edge(EV_SLIDE, 0, 0, t_cmd + 160 * US);
                edge(EV_SLIDE, 0, 1, t_cmd + 3000 * US);
            } else if (k == 1) {
                edge(EV_SLIDE, 1, 1, t_cmd + 3000 * US);
            } else if (k == 2) {
                edge(EV_SLIDE, 0, 0, t_cmd + 200 * US);
                edge(EV_SLIDE, 0, 1, t_cmd + 1000 * US);
            } else {
                edge(EV_SLIDE, 0, 1, t_cmd + 3000 * US);
                ev_drop_n++;
            }
            edge(EV_MOTION, 0, 1, t_cmd + 10000 * US);
            report(t_cmd + 11000 * US, 0, -1, 1, 0);
            EXPECT("RES;1,1000,0;motion_us=10000.000;total_us=11000.000;");
            if (!strstr(log_buf, ";slide=ambiguous;slide_us=-1.000;e2e_us=-1.000;wake_us=-1.000;gap_us=-1.000|"))
                fail("slide ambiguous", "case %d: %s", k, log_buf);
            n++;
        }
        /* home not proven: closed only 1 ms before the command (return chatter just ended) */
        reset();
        log_buf[0] = 0;
        feed("SOLRUN 300 50 1\r\n");
        loop_pass();
        advance_ms(10);
        edge(EV_SLIDE, 0, 0, now_t - 1000 * US); /* seen between runs: the line tracker keeps it */
        loop_pass();
        t_cmd = now_t;
        edge(EV_SLIDE, 0, 1, t_cmd + 3000 * US);
        edge(EV_MOTION, 0, 1, t_cmd + 10000 * US);
        report(t_cmd + 11000 * US, 0, -1, 1, 0);
        EXPECT(";slide=ambiguous;");
        n++;
    }

    {
        /* gap_us (0.11.8): the measured idle time before each push. SOLRUN 40 5 2: the second push
         * is due 35 ms after the first went off, but the main loop stalls 55 ms: gap_us shows the
         * real 56 ms (off at +5, push at +61; the page then takes the row out of a continuous-use run's statistics) */
        reset();
        log_buf[0] = 0;
        feed("SOLRUN 40 5 2\r\n");
        loop_pass();
        advance_ms(10);
        loop_pass(); /* push 1 */
        run_ms(6);   /* off at +5 ms */
        advance_ms(55);
        loop_pass(); /* push 2, late */
        run_ms(100);
        const char *r2 = strstr(log_buf, "RES;2,");
        const char *g = r2 ? strstr(r2, ";gap_us=") : NULL;
        double gap = g ? atof(g + 8) : -1;
        if (!strstr(log_buf, ";gap_us=-1.000|") || gap < 55900.0 || gap > 56100.0)
            fail("gap_us", "first -1, second 56000: %s", log_buf);
        n++;
        /* click: the release row carries the hold as it happened */
        reset();
        log_buf[0] = 0;
        feed("CLICKCH b1\r\n");
        loop_pass();
        feed("CLICKRUN 100 40 1\r\n");
        run_ms(400);
        const char *rel = strstr(log_buf, "edge=release");
        g = rel ? strstr(rel, ";gap_us=") : NULL;
        gap = g ? atof(g + 8) : -1;
        if (gap < 40000.0 || gap > 40200.0) fail("gap_us click", "release gap ~40000: %s", log_buf);
        n++;
    }

    /* arguments */
    const char *bad[] = {"CLICKRUN 100 100 1", "CLICKRUN 100 40 0", "CLICKRUN 70000 40 1", "CLICKRUN 100 40",
                         "CLICKRUN 100 40 1 b1", "CLICKRUN 1 100 40 1", "CLICKRUN 1,2 100 40 1 alt", "CLICKRUN"};
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        reset();
        log_buf[0] = 0;
        char line[64];
        snprintf(line, sizeof line, "%s\r\n", bad[i]);
        feed(line);
        loop_pass();
        if (!strstr(log_buf, "ERR;cmd=CLICKRUN;reason=args") || ctl_run_active()) fail("dut args", "%s accepted", bad[i]);
        n++;
    }

    /* STOP in the middle of a press window: run ends, closer opened, STOPPED */
    reset();
    log_buf[0] = 0;
    feed("CLICKCH b1\r\n");
    loop_pass();
    feed("CLICKRUN 100 40 5\r\n");
    loop_pass();
    advance_ms(10);
    loop_pass();
    if (closer_state != 1) fail("dut stop", "closer not on");
    feed("STOP\r\n");
    loop_pass();
    if (ctl_run_active() || closers_open_calls < 1 || !strstr(log_buf, "STOPPED|")) fail("dut stop", "not stopped");
    advance_ms(200);
    loop_pass();
    if (strstr(log_buf, "RES;")) fail("dut stop", "result after STOP");
    n++;
    return n;
}

/* ------------------------------------------------------------ main-loop drain (loop.c)
 * Edges and DUT reports wait in two queues (events.c, usbh.c) until the main
 * loop hands them to ctl.c. A window's timeout must never be evaluated while
 * an item stamped inside the window is still queued: the match is already
 * captured and must be reported, not flag 2. */
#define QN 256
static struct event qev[QN];
static int qev_h, qev_t;
static struct {
    uint64_t t;
    uint32_t buttons;
    int motion;
} qrp[QN];
static int qrp_h, qrp_t;
static int q_ev_peek(struct event *e)
{
    if (qev_t == qev_h) return 0;
    *e = qev[qev_t];
    return 1;
}
static int q_ev_pop(struct event *e)
{
    if (!q_ev_peek(e)) return 0;
    qev_t++;
    return 1;
}
static int q_rpt_peek_t(uint64_t *t)
{
    if (qrp_t == qrp_h) return 0;
    *t = qrp[qrp_t].t;
    return 1;
}
static void q_rpt_take(void)
{
    if (qrp_t == qrp_h) return;
    report(qrp[qrp_t].t, qrp[qrp_t].buttons, -1, qrp[qrp_t].motion, 0);
    qrp_t++;
}
static const struct loop_src qsrc = {q_ev_peek, q_ev_pop, ctl_event, q_rpt_peek_t, q_rpt_take};
static void q_edge(uint8_t kind, uint8_t ch, uint8_t level, uint64_t t)
{
    assert(qev_h < QN);
    qev[qev_h++] = (struct event){.t = t, .kind = kind, .ch = ch, .level = level};
}
static void q_report(uint64_t t, uint32_t buttons, int motion)
{
    assert(qrp_h < QN);
    qrp[qrp_h].t = t, qrp[qrp_h].buttons = buttons, qrp[qrp_h].motion = motion;
    qrp_h++;
}
/* the target's main loop: commands, then the queued input and run timing */
static void main_pass(void)
{
    save_calls = 0;
    ctl_commands();
    loop_inputs(&qsrc, now_t);
    pump_events();
    assert(!irq_off);
}

static int drain_cases(void)
{
    int n = 0;
    for (int burst = 0; burst <= 150; burst += 150) {
        /* press window of a click run: SENSE edge, `burst` reports without
         * the button, then the button-down report, all inside the window but
         * still queued when the main loop reaches the window's end */
        reset();
        log_buf[0] = 0;
        qev_h = qev_t = qrp_h = qrp_t = 0;
        dut_ready = 1;
        feed("CLICKCH b1\r\n");
        main_pass();
        feed("CLICKRUN 100 40 1\r\n");
        main_pass();
        advance_ms(10);
        main_pass();
        if (closer_state != 1) fail("drain", "closer not on");
        uint64_t t_on = now_t;
        q_edge(EV_SENSE, 0, 1, t_on + 2 * US);
        for (int i = 0; i < burst; i++) q_report(t_on + (10 + (uint64_t)i) * US, 0, 1);
        q_report(t_on + 30000 * US, 1, 0); /* button 1 down, 10 ms before the window ends */
        q_edge(EV_SENSE, 0, 0, t_on + 40000 * US + 3 * US); /* release edge: after the press window */
        advance_ms(40); /* main loop late: the press window's end is due */
        main_pass();
        EXPECT("RES;1,29998,0;edge=press;onset=sense;onset_us=2.000;total_us=30000.000;target=b1;stim=fixed;");
        if (strstr(log_buf, "RES;1,0,2;edge=press")) fail("drain", "press reported as timeout (burst %d)", burst);
        if (qev_t != 1 || qrp_t != qrp_h) fail("drain", "queue not drained up to now (burst %d)", burst);
        /* release: the edge stamped after `now` of the previous pass is taken now */
        q_report(now_t + 500 * US, 0, 0);
        advance_ms(1);
        main_pass();
        EXPECT("RES;1,497,0;edge=release;onset=sense;onset_us=3.000;");
        n++;
    }
    return n;
}


/* ------------------------------------------------------------ click/key matcher (ctl.c + match.c + hidparse.c)
 * Reports go through the real descriptor decoder (hid_apply): a 5-button
 * mouse (L/R/M/back/forward bit masks), a boot keyboard (6-key array,
 * ErrorRollOver) and an NKRO bitmap keyboard, the last two merged as two
 * interfaces of one device the way main.c merges them. SENSE edges carry the
 * node level (1 = low) so wiring direction, chatter and matrix scan pulses
 * are exercised. */
static const uint8_t mouse5[] = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x05, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x05, 0x81, 0x02,
    0x95, 0x03, 0x81, 0x03,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06,
    0xC0, 0xC0};
static const uint8_t nkro_desc[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x04, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00,
    0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x19, 0x00, 0x29, 0x77, 0x95, 0x78, 0x81, 0x02, 0xC0};
static struct hid_layout lay[2];
static struct hid_state ist[2], merged;
static void dev_reset(void)
{
    memset(ist, 0, sizeof ist);
    memset(&merged, 0, sizeof merged);
}
/* one report on interface i: decode, merge all interfaces, hand to ctl.c */
static void rpt(int i, uint64_t t, int gap, const uint8_t *b, uint16_t len)
{
    struct hid_delta d;
    hid_apply(&lay[i], b, len, &ist[i], &d);
    memset(&merged, 0, sizeof merged);
    hid_state_merge(&merged, &ist[0]);
    hid_state_merge(&merged, &ist[1]);
    struct dut_report r = {.t = t, .gap = (uint8_t)gap, .motion = d.motion, .dx = d.dx, .dy = d.dy, .state = &merged};
    ctl_report(&r);
}
#define RPT(i, t, gap, ...)                                  \
    do {                                                     \
        const uint8_t b_[] = {__VA_ARGS__};                  \
        rpt(i, t, gap, b_, (uint16_t)sizeof b_);             \
    } while (0)
static void cmd(const char *line)
{
    char b[80];
    snprintf(b, sizeof b, "%s\r\n", line);
    feed(b);
    loop_pass();
}
/* advance to the next closer edge of the run (closer goes on or off) */
static uint64_t next_edge(int *on)
{
    int before = closer_state;
    for (int i = 0; i < 200000; i++) {
        set_time(now_t + 10 * US);
        loop_pass();
        if (closer_state != before) {
            *on = closer_state;
            return now_t;
        }
        if (!ctl_run_active()) return 0;
    }
    fail("click", "no closer edge");
}
static void expect_not(const char *sub, int line)
{
    if (strstr(log_buf, sub)) {
        fprintf(stderr, "FAIL click line %d: unexpected %s\n  log: %s\n", line, sub, log_buf);
        exit(1);
    }
}
#define EXPECT_NOT(sub) expect_not(sub, __LINE__)

static int click_cases(void)
{
    int n = 0, on;
    uint64_t t;
    if (hid_parse_report(mouse5, sizeof mouse5, &lay[0]) || !lay[0].has_buttons) fail("click", "mouse5 descriptor");

    /* mouse L/R/M/forward, one run per target, 2 cycles each. Every press
     * report also holds another button (R held during the L run...): only
     * the target bit decides. */
    static const uint8_t bit[4] = {0x01, 0x02, 0x04, 0x10};
    static const int tgt[4] = {1, 2, 3, 5};
    for (int c = 0; c < 4; c++) {
        reset();
        dev_reset();
        dut_ready = 1;
        char line[32], want[192];
        snprintf(line, sizeof line, "CLICKCH b%d%s", tgt[c], c == 1 ? " gnd sense" : c == 2 ? " gnd" : "");
        cmd(line);
        snprintf(want, sizeof want, "CLICKCH;target=b%d;wiring=gnd;onset=sense|", tgt[c]);
        EXPECT(want);
        log_buf[0] = 0;
        cmd("CLICKRUN 20 8 2");
        snprintf(want, sizeof want, "RUN;mode=click;actuator=closer;interval_ms=20;duration_ms=8;count=2;target=b%d;"
                 "wiring=gnd;onset=sense;capture=board-host;stim=fixed|", tgt[c]);
        EXPECT(want);
        uint8_t other = bit[(c + 1) & 3];
        for (int k = 0; k < 2; k++) {
            t = next_edge(&on);
            if (!on) fail("click", "b%d cycle %d: expected press", tgt[c], k);
            edge(EV_SENSE, 0, 1, t + 2 * US);
            RPT(0, t + 50 * US, 0, other, 0, 0);            /* another button down: no match */
            RPT(0, t + 402 * US + (uint64_t)k * US, 0, (uint8_t)(other | bit[c]), 0, 0);
            snprintf(want, sizeof want, "RES;%d,%d,0;edge=press;onset=sense;onset_us=2.000;total_us=%d.000;target=b%d;stim=fixed;",
                     k + 1, 400 + k, 402 + k, tgt[c]);
            EXPECT(want);
            t = next_edge(&on);
            if (on) fail("click", "b%d cycle %d: expected release", tgt[c], k);
            edge(EV_SENSE, 0, 0, t + 3 * US);
            RPT(0, t + 203 * US, 0, other, 0, 0);           /* target up, the other still down */
            snprintf(want, sizeof want, "RES;%d,200,0;edge=release;onset=sense;onset_us=3.000;total_us=203.000;target=b%d;stim=fixed;",
                     k + 1, tgt[c]);
            EXPECT(want);
            RPT(0, t + 300 * US, 0, 0, 0, 0);
        }
        next_edge(&on);
        EXPECT("DONE;count=2;capture=board-host;stim=fixed|");
        EXPECT_NOT("ch=");
        n++;
    }

    /* chatter / bounce on the switch node (gnd wiring): a glitch towards
     * the open level before the close does not count, the first edge to low
     * is the onset, bounce after it is ignored; same on release */
    reset();
    dev_reset();
    cmd("CLICKCH b1");
    log_buf[0] = 0;
    cmd("CLICKRUN 20 8 1");
    t = next_edge(&on);
    edge(EV_SENSE, 0, 0, t + 1 * US);   /* glitch: node high (open) */
    edge(EV_SENSE, 0, 1, t + 5 * US);   /* real close */
    edge(EV_SENSE, 0, 0, t + 6 * US);   /* bounce */
    edge(EV_SENSE, 0, 1, t + 7 * US);
    edge(EV_SENSE, 0, 0, t + 9 * US);
    edge(EV_SENSE, 0, 1, t + 12 * US);
    RPT(0, t + 505 * US, 0, 1, 0, 0);
    EXPECT("RES;1,500,0;edge=press;onset=sense;onset_us=5.000;total_us=505.000;target=b1;stim=fixed;");
    t = next_edge(&on);
    edge(EV_SENSE, 0, 1, t + 1 * US);   /* glitch towards closed */
    edge(EV_SENSE, 0, 0, t + 4 * US);   /* real open */
    edge(EV_SENSE, 0, 1, t + 5 * US);
    edge(EV_SENSE, 0, 0, t + 8 * US);
    RPT(0, t + 304 * US, 0, 0, 0, 0);
    EXPECT("RES;1,300,0;edge=release;onset=sense;onset_us=4.000;total_us=304.000;target=b1;stim=fixed;");
    n++;

    /* only wrong-direction edges in the window: no onset (flag 1); a
     * pressed report on the mouse does not change that */
    reset();
    dev_reset();
    cmd("CLICKCH b1");
    log_buf[0] = 0;
    cmd("CLICKRUN 20 8 1");
    t = next_edge(&on);
    edge(EV_SENSE, 0, 0, t + 1 * US);
    RPT(0, t + 300 * US, 0, 1, 0, 0);
    t = next_edge(&on);
    EXPECT("RES;1,0,1;edge=press;onset=sense;onset_us=-1.000;total_us=-1.000;target=b1;stim=fixed;");
    n++;

    /* vcc wiring: closed = node high (level 0), open = node low (level 1) */
    reset();
    dev_reset();
    cmd("CLICKCH b2 vcc");
    log_buf[0] = 0;
    cmd("CLICKRUN 20 8 1");
    EXPECT(";wiring=vcc;onset=sense;");
    t = next_edge(&on);
    edge(EV_SENSE, 0, 1, t + 1 * US);   /* towards low: not a close here */
    edge(EV_SENSE, 0, 0, t + 3 * US);
    RPT(0, t + 203 * US, 0, 2, 0, 0);
    EXPECT("RES;1,200,0;edge=press;onset=sense;onset_us=3.000;");
    t = next_edge(&on);
    edge(EV_SENSE, 0, 1, t + 2 * US);
    RPT(0, t + 102 * US, 0, 0, 0, 0);
    EXPECT("RES;1,100,0;edge=release;onset=sense;onset_us=2.000;");
    n++;

    /* keyboard: boot interface (6-key array) + NKRO bitmap interface,
     * merged. Key A (k4) on a matrix-wired key: the node goes low only on the
     * first scan of the row after the close (onset = that scan, onset_us =
     * the scan wait), scan pulses after it are ignored; the release onset is
     * the open command. */
    hid_layout_boot(1, &lay[0]);
    if (hid_parse_report(nkro_desc, sizeof nkro_desc, &lay[1]) || !lay[1].has_keys) fail("click", "nkro descriptor");
    reset();
    dev_reset();
    cmd("CLICKCH k4 matrix");
    EXPECT("CLICKCH;target=k4;wiring=matrix;onset=sense|");
    log_buf[0] = 0;
    cmd("CLICKRUN 20 8 2");
    EXPECT("RUN;mode=key;actuator=closer;interval_ms=20;duration_ms=8;count=2;target=k4;wiring=matrix;");
    t = next_edge(&on);
    edge(EV_SENSE, 0, 1, t + 730 * US);  /* first scan of the row */
    edge(EV_SENSE, 0, 0, t + 735 * US);
    edge(EV_SENSE, 0, 1, t + 1730 * US); /* next scan */
    edge(EV_SENSE, 0, 0, t + 1735 * US);
    RPT(0, t + 900 * US, 0, 0, 0, 0x05, 0x06, 0, 0, 0, 0);         /* B and C, not A */
    RPT(0, t + 1230 * US, 0, 0x02, 0, 0x05, 0x06, 0x04, 0, 0, 0);  /* A in slot 3, shift held */
    EXPECT("RES;1,500,0;edge=press;onset=sense;onset_us=730.000;total_us=1230.000;target=k4;stim=fixed;");
    t = next_edge(&on);
    edge(EV_SENSE, 0, 0, t + 100 * US);  /* the node: irrelevant for a matrix release */
    RPT(0, t + 400 * US, 0, 0, 0, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01); /* ErrorRollOver: state held */
    RPT(0, t + 1800 * US, 0, 0, 0, 0x05, 0x06, 0, 0, 0, 0);        /* A gone, B/C still down */
    EXPECT("RES;1,1800,0;edge=release;onset=act;onset_us=0.000;total_us=1800.000;target=k4;stim=fixed;");
    EXPECT_NOT("RES;1,400,0;edge=release");
    RPT(0, t + 2000 * US, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    /* cycle 2: the key comes on the NKRO interface (report ID 4, bitmap
     * byte 1 bit 4 after the modifiers) while the boot interface is idle */
    t = next_edge(&on);
    edge(EV_SENSE, 0, 1, t + 200 * US);
    RPT(1, t + 600 * US, 0, 0x04, 0x00, 0x10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    EXPECT("RES;2,400,0;edge=press;onset=sense;onset_us=200.000;total_us=600.000;target=k4;stim=fixed;");
    t = next_edge(&on);
    RPT(1, t + 700 * US, 0, 0x04, 0x00, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    EXPECT("RES;2,700,0;edge=release;onset=act;onset_us=0.000;total_us=700.000;target=k4;stim=fixed;");
    n++;

    /* NKRO Space (k0x2C) on a gnd-wired key, onset forced to act for both
     * edges; a report lost after the press onset -> flag 4; a loss before
     * the onset (previous window) does not flag; release timeout -> flag 2 */
    reset();
    dev_reset();
    cmd("CLICKCH k0x2C gnd act");
    EXPECT("CLICKCH;target=k44;wiring=gnd;onset=act|");
    log_buf[0] = 0;
    cmd("CLICKRUN 20 8 2");
    t = next_edge(&on);
    ctl_dut_lost(t + 100 * US);
    RPT(1, t + 900 * US, 0, 0x04, 0x00, 0, 0, 0, 0, 0, 0x10, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    EXPECT("RES;1,0,4;edge=press;onset=act;");
    t = next_edge(&on);
    RPT(1, t + 300 * US, 0, 0x04, 0x00, 0, 0, 0, 0, 0, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    EXPECT("RES;1,300,0;edge=release;onset=act;onset_us=0.000;total_us=300.000;target=k44;stim=fixed;");
    ctl_dut_lost(now_t);               /* loss while idle between windows */
    t = next_edge(&on);
    RPT(1, t + 800 * US, 1, 0x04, 0x00, 0, 0, 0, 0, 0, 0x10, 0, 0, 0, 0, 0, 0, 0, 0, 0); /* gap on the match itself */
    EXPECT("RES;2,0,4;edge=press;");
    t = next_edge(&on);           /* release window: no report until it ends */
    next_edge(&on);
    EXPECT("RES;2,0,2;edge=release;onset=act;onset_us=0.000;total_us=-1.000;target=k44;stim=fixed;");
    EXPECT("DONE;count=2;");
    n++;

    /* press timeout with an onset (flag 2); key already held at the press
     * onset (flag 5); a missed press report: the next state report still
     * shows the key down after the onset -> matched by that report */
    hid_layout_boot(1, &lay[0]);
    reset();
    dev_reset();
    cmd("CLICKCH k5");
    log_buf[0] = 0;
    cmd("CLICKRUN 20 8 3");
    t = next_edge(&on);
    edge(EV_SENSE, 0, 1, t + 2 * US);
    t = next_edge(&on);
    EXPECT("RES;1,0,2;edge=press;onset=sense;onset_us=2.000;total_us=-1.000;target=k5;stim=fixed;");
    RPT(0, t + 50 * US, 0, 0, 0, 0x05, 0, 0, 0, 0, 0);            /* key down only now (late) */
    t = next_edge(&on);
    edge(EV_SENSE, 0, 1, t + 2 * US);
    t = next_edge(&on);
    EXPECT("RES;1,0,1;edge=release;");                            /* no open edge on the node: flag 1 */
    EXPECT("RES;2,0,5;edge=press;");                              /* still held at the press onset */
    RPT(0, t + 10 * US, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    t = next_edge(&on);
    edge(EV_SENSE, 0, 1, t + 2 * US);
    ctl_dut_lost(t + 300 * US);                                   /* the down report itself was lost */
    RPT(0, t + 1500 * US, 0, 0, 0, 0x05, 0x07, 0, 0, 0, 0);
    EXPECT("RES;3,0,4;edge=press;");
    n++;

    /* poll slip: the main loop stalls past the nominal open (8 ms) and opens
     * at 15 ms. The release window and the next close are scheduled from
     * the actual open: the window stays open for the whole enforced gap
     * (interval - hold = 12 ms) and a release report 11 ms after the open
     * still matches; the next close comes no earlier than open + gap. */
    if (hid_parse_report(mouse5, sizeof mouse5, &lay[0])) fail("click", "mouse5 descriptor");
    reset();
    guard_hw = 0; /* ctl.c's scheduling alone: on the board the guard opens at 10 ms and stops the run (failsafe) */
    dev_reset();
    cmd("CLICKCH b1 gnd act");
    log_buf[0] = 0;
    cmd("CLICKRUN 20 8 2");
    t = next_edge(&on);
    RPT(0, t + 100 * US, 0, 1, 0, 0);
    EXPECT("RES;1,100,0;edge=press;onset=act;");
    set_time(t + 15000 * US);           /* stalled: no poll between 8 and 15 ms */
    loop_pass();
    if (closer_state) fail("click slip", "closer not opened");
    uint64_t t_open = now_t;
    for (uint64_t s = 1; s <= 11; s++) {
        set_time(t_open + s * 1000 * US);
        loop_pass();
    }
    EXPECT_NOT("edge=release");         /* not timed out at the nominal 20 ms */
    RPT(0, t_open + 11000 * US, 0, 0, 0, 0);
    EXPECT("RES;1,11000,0;edge=release;onset=act;onset_us=0.000;total_us=11000.000;target=b1;stim=fixed;");
    t = next_edge(&on);
    if (!on || t < t_open + 12000 * US) fail("click slip", "next close %.3f ms after the open, gap 12 ms", tms(t - t_open));
    if (t > t_open + 12100 * US) fail("click slip", "next close late: %.3f ms after the open", tms(t - t_open));
    n++;

    /* argument checks and configuration errors */
    reset();
    static const char *const bad_ch[] = {"CLICKCH", "CLICKCH 1 b1", "CLICKCH b0", "CLICKCH b1 gnd foo", "CLICKCH k3",
                                         "CLICKCH k256", "CLICKCH b1 diode", "CLICKCH b1x", "CLICKCH b1 gnd act x",
                                         "CLICKCH off x"};
    for (unsigned i = 0; i < sizeof bad_ch / sizeof bad_ch[0]; i++) {
        log_buf[0] = 0;
        cmd(bad_ch[i]);
        if (!strstr(log_buf, "ERR;cmd=CLICKCH;reason=args")) fail("click args", "%s accepted", bad_ch[i]);
        n++;
    }
    cmd("CLICKCH b1");
    static const char *const bad_run[] = {"CLICKRUN 20 8", "CLICKRUN 20 20 1", "CLICKRUN 20 8 0", "CLICKRUN 20 8 1 alt",
                                          "CLICKRUN 1 20 8 1", "CLICKRUN 1,2 20 8 1", "CLICKRUN x 8 1", "CLICKRUN"};
    for (unsigned i = 0; i < sizeof bad_run / sizeof bad_run[0]; i++) {
        log_buf[0] = 0;
        cmd(bad_run[i]);
        if (!strstr(log_buf, "ERR;cmd=CLICKRUN;reason=args") || ctl_run_active()) fail("click args", "%s accepted", bad_run[i]);
        n++;
    }
    log_buf[0] = 0;
    cmd("CLICKCH off");
    EXPECT("CLICKCH;target=off|");
    cmd("CLICKRUN 20 8 1");
    EXPECT("ERR;cmd=CLICKRUN;reason=unconfigured|");
    cmd("CLICKCH b1");
    cmd("CLICKRUN 20 8 1");
    if (!ctl_run_active()) fail("click", "run not started");
    log_buf[0] = 0;
    cmd("CLICKCH b3");
    EXPECT("ERR;cmd=CLICKCH;reason=busy|");
    n += 3;
    return n;
}

/* STATUS: the whole STATE line reaches the CDC through out(), last field
 * included, with every counter at its 32-bit maximum and the longest strings
 * (the 512-byte CDC buffer, CTL_LINE_MAX) */
static int state_cases(void)
{
    struct ctl_state st = {
        .fw = "0.11.2", .tb_hz = 200000000ul, .ctl = 255, .run = 1, .drops = 4294967295ul,
        .guard_latched = 4294967295ul, .guard_crit_cyc = 4294967295ul, .dut = "configured", .vid = 0xffff,
        .pid = 0xffff, .speed = "high", .binterval = 255, .period_us = 4096000ul, .lost = 4294967295ul,
        .resync = 4294967295ul, .hb = "unsupported", .report_period_us = "1365333.333", .pid_odd = 4294967295ul,
        .q_max = 4294967295ul, .isr_max_cyc = 4294967295ul, .isr_mean_cyc = 4294967295ul,
        .rpt_max_cyc = 4294967295ul, .rptlog_skipped = 4294967295ul, .tx_refused = 4294967295ul,
        .closer_lim = "custom", .closer_max_ms = 4294967295ul, .closer_duty_pct = 4294967295ul,
        .closer_waits = 4294967295ul, .hb_ms = 4294967295ul, .failsafes = 4294967295ul, .failsafe = "heartbeat",
        .reset = "other", .sol_lim = "default", .sol_max_ms = 4294967295ul, .sol_duty_pct = 4294967295ul,
        .sol_waits = 4294967295ul,
    };
    char line[CTL_LINE_MAX + 1];
    int len = ctl_format_state(line, sizeof line, &st);
    if (len < 0 || len > CTL_LINE_MAX) {
        fprintf(stderr, "FAIL state: worst-case STATE is %d characters (max %d)\n", len, CTL_LINE_MAX);
        exit(1);
    }
    out("%s", line);
    /* the 0.11.4 fields unchanged, then the 0.11.5 safety fields, then the 0.11.6 solenoid limits */
    static const char tail[] = ";rptlog_skipped=4294967295;tx_refused=4294967295;closer_lim=custom;closer_max_ms=4294967295;"
                               "closer_duty_pct=4294967295;closer_waits=4294967295;hb_ms=4294967295;failsafes=4294967295;"
                               "failsafe=heartbeat;reset=other;sol_lim=default;sol_max_ms=4294967295;"
                               "sol_duty_pct=4294967295;sol_waits=4294967295\r\n";
    if (last_write_n != (unsigned)len + 2 || strcmp(last_write + len + 2 - (sizeof tail - 1), tail) ||
        strncmp(last_write, "STATE;fw=itlubs-bench-0.11.2;tb_hz=200000000;", 45) ||
        !strstr(last_write, ";dut_period_us=4096000;dut_lost=4294967295;dut_resync=4294967295;dut_hb=unsupported;"
                            "dut_report_period_us=1365333.333;")) {
        fprintf(stderr, "FAIL state: line cut or wrong (%u bytes): %s\n", last_write_n, last_write);
        exit(1);
    }
    printf("state: worst-case STATE line %d characters (limit %d)\n", len, CTL_LINE_MAX);
    /* out() itself: a line of exactly CTL_LINE_MAX characters goes out whole */
    char big[CTL_LINE_MAX + 1];
    memset(big, 'x', CTL_LINE_MAX);
    big[CTL_LINE_MAX] = 0;
    out("%s", big);
    if (last_write_n != CTL_LINE_MAX + 2 || last_write[CTL_LINE_MAX - 1] != 'x' || last_write[CTL_LINE_MAX] != '\r') {
        fprintf(stderr, "FAIL state: out() cut a %d-character line to %u\n", CTL_LINE_MAX, last_write_n);
        exit(1);
    }
    return 2;
}

/* ------------------------------------------------------------ STIM (stim.c through ctl.c)
 * RUN/DONE echo mode and seed, each RES carries its cycle's plan, the
 * actuator really follows the plan (hold, interval + phase), the guard and
 * the off gap hold for every random cycle, AB blocks, one-shot arming, STOP
 * disarms, busy, argument errors. */
static uint32_t res_field(const char *res, const char *key)
{
    const char *p = strstr(res, key);
    if (!p) fail("stim", "no %s in %.200s", key, res);
    return (uint32_t)strtoul(p + strlen(key), NULL, 10);
}

/* Run the armed sensor run to the end in step_us steps and record every
 * solenoid on/off edge (us resolution). Returns the number of pulses. */
#define TRACE_MAX 8
static uint64_t tr_on[TRACE_MAX], tr_off[TRACE_MAX];
static int sol_trace(uint32_t step_us)
{
    int k = 0, prev = pin_sol;
    while (ctl_run_active() || pin_sol) {
        set_time(now_t + (uint64_t)step_us * US);
        loop_pass();
        if (pin_sol != prev) {
            if (pin_sol && k < TRACE_MAX) tr_on[k] = now_t;
            if (!pin_sol && k < TRACE_MAX) tr_off[k++] = now_t;
            prev = pin_sol;
        }
    }
    return k;
}

/* Review fixes (0.11.3): interval limits (no 32-bit us wrap, fixed and ABX
 * separately), the reviewer's huge iv_min case at us resolution, firmware-
 * side minimum off gap, block-only clamp flag, STOP while a RAND pulse is on. */
static int stim_limits(void)
{
    int n = 0, k;

    /* fixed: SOLRUN over the interval limit is refused (it used to wrap to
     * 498.704 ms, 704 us off); CLICKRUN keeps its limit */
    static const char *const too_long[] = {"SOLRUN 4295466 498 2", "SOLRUN 60001 498 2", "EMRUN 4295466 498 2",
                                           "SOLRUN 4294967295 10 2"};
    for (unsigned i = 0; i < sizeof too_long / sizeof too_long[0]; i++) {
        reset();
        log_buf[0] = 0;
        cmd(too_long[i]);
        if (!strstr(log_buf, "reason=args|") || ctl_run_active() || pin_sol)
            fail("stim limits", "%s accepted: %s", too_long[i], log_buf);
        n++;
    }
    reset();
    cmd("CLICKCH b1");
    log_buf[0] = 0;
    cmd("CLICKRUN 4295466 498 2");
    EXPECT("ERR;cmd=CLICKRUN;reason=args|");
    /* ABX (A = the exact fixed pattern): also refused over the limit */
    reset();
    cmd("STIM ABX 1 60 80 10 20 3");
    log_buf[0] = 0;
    cmd("SOLRUN 4295466 498 2");
    EXPECT("ERR;cmd=SOLRUN;reason=args|");
    n += 2;

    /* fixed at the limit: 60 s interval, 498 ms on, off 59.502 s (us resolution) */
    reset();
    log_buf[0] = 0;
    cmd("SOLRUN 60000 498 2");
    EXPECT("interval_ms=60000;duration_ms=498;count=2;capture=board-host;stim=fixed|");
    k = sol_trace(50);
    if (k != 2 || tr_off[0] - tr_on[0] > 498000ull * US + 50 * US || tr_on[1] - tr_off[0] < 59502000ull * US ||
        tr_on[1] - tr_on[0] < 60000000ull * US || tr_on[1] - tr_on[0] > 60000000ull * US + 100 * US)
        fail("stim limits", "fixed 60000/498: %d pulses, on %.3f ms off %.3f ms", k, tms(tr_off[0] - tr_on[0]),
             tms(tr_on[1] - tr_off[0]));
    EXPECT(";stim=fixed;blk=0;iv_us=60000000;hold_us=498000;phase_us=0;dt_us=-1.000;slide=none;");
    EXPECT(";iv_us=60000000;hold_us=498000;phase_us=0;dt_us=600");
    if (guard_trips || on_over) fail("stim limits", "fixed: guard trips %d over %d", guard_trips, on_over);
    n++;

    /* ABX at the limit: A cycles = the same fixed pattern, block 1 is B */
    reset();
    cmd("STIM ABX 1 600 700 10 20 4");
    log_buf[0] = 0;
    cmd("SOLRUN 60000 498 2");
    EXPECT(";stim=abx;");
    k = sol_trace(50);
    {
        const char *a = strstr(log_buf, ";stim=fixed;blk=");
        int a_first = a && strstr(log_buf, "RES;1,") < a && (!strstr(log_buf, "RES;2,") || a < strstr(log_buf, "RES;2,"));
        int ia = a_first ? 0 : 1;
        if (!a || k != 2 || !strstr(a, ";iv_us=60000000;hold_us=498000;phase_us=0;") ||
            tr_off[ia] - tr_on[ia] > 498000ull * US + 50 * US || (ia == 0 && tr_on[1] - tr_off[0] < 59502000ull * US))
            fail("stim limits", "abx 60000/498: %d pulses %s", k, log_buf);
    }
    if (guard_trips || on_over) fail("stim limits", "abx: guard trips %d over %d", guard_trips, on_over);
    n++;

    /* the reviewer's case: STIM RAND 4295465 4295465 498 498 53 + SOLRUN
     * 1000 40 2. Both interval endpoints are capped (60000), so the plan is
     * 60 s / 498 ms, off >= 59.502 s at us resolution (was 1 us off). */
    reset();
    log_buf[0] = 0;
    cmd("STIM RAND 4295465 4295465 498 498 53");
    EXPECT("STIM;mode=rand;block=0;iv_min_ms=60000;iv_max_ms=60000;hold_min_ms=498;hold_max_ms=498;phase_max_us=999;"
           "seed=0x00000035;clamped=1|");
    log_buf[0] = 0;
    cmd("SOLRUN 1000 40 2");
    EXPECT(";stim=rand;seed=0x00000035;seed_src=cmd;block=0;iv_min_ms=60000;iv_max_ms=60000;hold_min_ms=498;"
           "hold_max_ms=498;phase_max_us=999;clamped=1|");
    k = sol_trace(1);
    {
        const char *r1 = strstr(log_buf, "RES;1,");
        uint32_t ph = r1 ? res_field(r1, ";phase_us=") : 0;
        if (k != 2 || !r1 || res_field(r1, ";iv_us=") != 60000000u || res_field(r1, ";hold_us=") != 498000u ||
            tr_off[0] - tr_on[0] > 498000ull * US + US || tr_on[1] - tr_off[0] < (59502000ull + ph) * US ||
            tr_on[1] - tr_on[0] != (60000000ull + ph) * US)
            fail("stim limits", "huge iv_min: %d pulses, on %.3f ms, off %.3f ms, phase %u", k,
                 tms(tr_off[0] - tr_on[0]), tms(tr_on[1] - tr_off[0]), ph);
    }
    if (guard_trips || on_over || gap_min_seen < 59502000ull * US)
        fail("stim limits", "huge iv_min: trips %d over %d min gap %.3f ms", guard_trips, on_over, tms(gap_min_seen));
    n++;

    /* block-only clamp is flagged */
    reset();
    log_buf[0] = 0;
    cmd("STIM AB 100001 60 140 20 40");
    EXPECT("STIM;mode=ab;block=100000;iv_min_ms=60;iv_max_ms=140;hold_min_ms=20;hold_max_ms=40;phase_max_us=999;"
           "seed=hw;clamped=1|");
    log_buf[0] = 0;
    cmd("SOLRUN 100 40 1");
    EXPECT(";stim=ab;");
    EXPECT(";block=100000;iv_min_ms=60;iv_max_ms=140;hold_min_ms=20;hold_max_ms=40;phase_max_us=999;clamped=1|");
    feed("STOP\r\n");
    loop_pass();
    n++;

    /* STOP while a RAND pulse is high: solenoid (every STOP arrival point
     * in the loop) and closer */
    for (int at = 0; at < 3; at++) {
        reset();
        cmd("STIM RAND 100 300 50 498 9");
        cmd("SOLRUN 1000 400 1000");
        for (int i = 0; i < 100000 && !pin_sol; i++) {
            set_time(now_t + 10 * US);
            loop_pass();
        }
        if (!pin_sol) fail("stim stop", "no pulse");
        set_time(now_t + (uint64_t)at * 20000 * US); /* 0, 20, 40 ms into the >= 50 ms pulse */
        if (!pin_sol) fail("stim stop", "pulse ended early");
        log_buf[0] = 0;
        feed("STOP\r\n");
        loop_pass();
        check_stopped("STOP during a RAND pulse");
        for (int i = 0; i < 2000; i++) {
            advance_ms(1);
            loop_pass();
            if (pin_sol || pin_marker || ctl_run_active()) fail("stim stop", "output or run after STOP");
        }
        log_buf[0] = 0;
        cmd("STIM");
        EXPECT("STIM;mode=fixed|");
        n++;
    }

    /* the off gap runs from the moment the pin actually went low: a slow
     * off write (300 us here) never counts towards it. SOLRUN 499 498 is the
     * tightest fixed plan (1 ms off); the off time used to be taken before
     * port_sol(0), which left 700 us. */
    reset();
    sol_off_write = 300 * US;
    cmd("SOLRUN 499 498 3");
    k = sol_trace(10);
    if (k != 3 || gap_min_seen < 1000 * US || on_over || guard_trips)
        fail("stim limits", "slow off write: %d pulses, min gap %.3f ms, over %d trips %d", k, tms(gap_min_seen),
             on_over, guard_trips);
    for (int i = 0; i + 1 < k; i++)
        if (tr_on[i + 1] - tr_off[i] < 1000 * US)
            fail("stim limits", "slow off write: gap %d = %.3f ms", i, tms(tr_on[i + 1] - tr_off[i]));
    n++;

    /* commanded hold vs hardware limit (STIMULUS.md): 498 ms is the commanded
     * hold, the TIM1/TIM6 pulse cutoff is hold + 2 ms = 500 ms. A poll late by
     * 1 ms leaves the pin high 499 ms (inside the cutoff, no trip); a poll late
     * by more than 2 ms finds the pin already cut at exactly 500 ms (trip). */
    for (int late = 0; late < 2; late++) {
        reset();
        cmd("SOLRUN 499 498 2");
        for (int i = 0; i < 100000 && !pin_sol; i++) {
            set_time(now_t + 10 * US);
            loop_pass();
        }
        if (!pin_sol) fail("stim limits", "late poll: no pulse");
        uint64_t t_on = now_t;
        set_time(t_on + (late ? 505000ull : 499000ull) * US); /* main loop stalled until here */
        loop_pass();
        if (pin_sol) fail("stim limits", "late poll: still on after the poll");
        uint64_t want = late ? 500000ull * US : 499000ull * US;
        if (max_on[P_SOL] != want || guard_trips != late || on_over)
            fail("stim limits", "late poll %d: on %.3f ms, trips %d, over %d", late, tms(max_on[P_SOL]), guard_trips,
                 on_over);
        feed("STOP\r\n");
        loop_pass();
        n++;
    }

    reset();
    dev_reset();
    cmd("CLICKCH b1 gnd act");
    cmd("STIM RAND 100 300 50 200 9");
    cmd("CLICKRUN 100 40 1000");
    {
        int on;
        if (!next_edge(&on) || !on) fail("stim stop", "closer did not close");
        int opened = closers_open_calls;
        log_buf[0] = 0;
        feed("STOP\r\n");
        loop_pass();
        EXPECT("STOPPED|");
        if (ctl_run_active() || closers_open_calls != opened + 1) fail("stim stop", "click: run %d", ctl_run_active());
        for (int i = 0; i < 1000; i++) {
            advance_ms(1);
            loop_pass();
        }
        if (strstr(log_buf, "RES;") || ctl_run_active()) fail("stim stop", "click run went on after STOP: %s", log_buf);
    }
    n++;
    return n;
}

static int stim_cases(void)
{
    int n = 0, on;
    char want[256];

    /* arming, reply, one-shot, STOP, busy, errors */
    reset();
    cmd("STIM");
    EXPECT("STIM;mode=fixed|");
    log_buf[0] = 0;
    cmd("STIM RAND 50 90 10 900 0x2a");
    EXPECT("STIM;mode=rand;block=0;iv_min_ms=499;iv_max_ms=499;hold_min_ms=10;hold_max_ms=498;phase_max_us=999;"
           "seed=0x0000002a;clamped=1|");
    log_buf[0] = 0;
    cmd("STIM RAND 90 50 10 20");
    EXPECT("ERR;cmd=STIM;reason=args|");
    cmd("STIM");
    EXPECT("STIM;mode=rand;"); /* a bad line leaves the armed one */
    feed("STOP\r\n");
    loop_pass();
    log_buf[0] = 0;
    cmd("STIM");
    EXPECT("STIM;mode=fixed|"); /* STOP disarms */
    cmd("STIM AB 10 50 90 10 20");
    cmd("SOLRUN 1000 600 1");
    EXPECT("ERR;cmd=SOLRUN;reason=args|");
    cmd("CLICKCH b1");
    log_buf[0] = 0;
    cmd("CLICKRUN 1000 600 1");
    EXPECT("ERR;cmd=CLICKRUN;reason=hold|"); /* AB A blocks would exceed the guard */
    cmd("STIM OFF");
    log_buf[0] = 0;
    cmd("CLICKRUN 1000 600 1");
    EXPECT("ERR;cmd=CLICKRUN;reason=hold|"); /* 0.11.5: the closer's per-closure maximum (498 ms) */
    log_buf[0] = 0;
    cmd("CLICKRUN 1000 400 1");
    EXPECT("RUN;mode=click;");
    log_buf[0] = 0;
    cmd("STIM RAND 50 90 10 20");
    EXPECT("ERR;cmd=STIM;reason=busy|");
    feed("STOP\r\n");
    loop_pass();
    n += 10;

    /* click RAND with a given seed: the closer follows each RES plan */
    reset();
    dev_reset();
    cmd("CLICKCH b1 gnd act");
    cmd("STIM RAND 21 40 5 20 7");
    log_buf[0] = 0;
    cmd("CLICKRUN 30 10 40");
    EXPECT("capture=board-host;stim=rand;seed=0x00000007;seed_src=cmd;block=0;iv_min_ms=21;iv_max_ms=40;hold_min_ms=5;"
           "hold_max_ms=20;phase_max_us=999;clamped=0|");
    uint64_t t_on = 0, t_prev_on = 0;
    uint32_t hold = 0, prev_iv = 0, prev_ph = 0;
    for (int k = 1; k <= 40; k++) {
        t_on = next_edge(&on);
        if (!on) fail("stim", "cycle %d: expected close", k);
        uint64_t t_off = next_edge(&on);
        if (on) fail("stim", "cycle %d: expected open", k);
        /* press RES (timeout at the open, no DUT reports): the plan of this cycle */
        snprintf(want, sizeof want, "RES;%d,0,2;edge=press;", k);
        const char *r = strstr(log_buf, want);
        if (!r) fail("stim", "cycle %d: no press RES", k);
        if (!strstr(r, ";stim=rand;blk=0;")) fail("stim", "cycle %d: stim field", k);
        hold = res_field(r, ";hold_us=");
        uint32_t iv = res_field(r, ";iv_us="), ph = res_field(r, ";phase_us=");
        if (hold < 5000 || hold > 20000 || iv < 21000 || iv > 40000 || ph > 999) fail("stim", "cycle %d: plan %u/%u/%u", k, iv, hold, ph);
        /* closer held for the plan (+ one 10 us poll step) */
        if (t_off - t_on < (uint64_t)hold * US || t_off - t_on > (uint64_t)(hold + 10) * US)
            fail("stim", "cycle %d: held %.1f us, plan %u", k, (double)(t_off - t_on) / US, hold);
        if (k > 1) {
            /* close-to-close = previous iv + phase (+ poll steps); dt_us reports it */
            uint64_t dt = t_on - t_prev_on;
            if (dt < (uint64_t)(prev_iv + prev_ph) * US || dt > (uint64_t)(prev_iv + prev_ph + 20) * US)
                fail("stim", "cycle %d: dt %.1f us, plan %u", k, (double)dt / US, prev_iv + prev_ph);
            snprintf(want, sizeof want, ";dt_us=%.3f", (double)dt / US);
            if (!strstr(r, want)) fail("stim", "cycle %d: dt_us %s", k, want);
        } else if (!strstr(r, ";dt_us=-1.000")) {
            fail("stim", "first cycle dt_us");
        }
            t_prev_on = t_on, prev_iv = iv, prev_ph = ph;
        log_buf[0] = 0;
    }
    next_edge(&on);
    EXPECT("DONE;count=40;capture=board-host;stim=rand;seed=0x00000007|");
    n++;

    /* replay: the same STIM line gives the same plans */
    char first[2][4096];
    for (int rep = 0; rep < 2; rep++) {
        reset();
        cmd("CLICKCH b1 gnd act");
        cmd("STIM RAND 21 40 5 20 7");
        log_buf[0] = 0;
        cmd("CLICKRUN 30 10 5");
        while (ctl_run_active()) next_edge(&on);
        /* keep only the plan fields */
        char *o = first[rep];
        *o = 0;
        for (const char *p = log_buf; (p = strstr(p, ";iv_us=")); p++) {
            const char *e = strstr(p, ";dt_us=");
            if (!e || strlen(o) + (size_t)(e - p) + 1 > sizeof first[0]) fail("stim", "replay log");
            strncat(o, p, (size_t)(e - p));
        }
    }
    if (strcmp(first[0], first[1]) || !first[0][0]) fail("stim", "replay differs");
    n++;

    /* sensor RAND, seed from the "hardware RNG": guard and off gap for
     * every random hold, solenoid on time = plan */
    reset();
    rng_next = 0xc0ffee01u;
    cmd("STIM RAND 100 300 50 498");
    log_buf[0] = 0;
    cmd("SOLRUN 1000 400 30");
    EXPECT("stim=rand;seed=0xc0ffee01;seed_src=hw;");
    while (ctl_run_active()) {
        advance_ms(1);
        loop_pass();
    }
    EXPECT("DONE;count=30;capture=board-host;stim=rand;seed=0xc0ffee01|");
    if (on_over || guard_trips || gap_min_seen < ms_to_ticks(1) || max_on[P_SOL] > ms_to_ticks(498) + ms_to_ticks(1))
        fail("stim sensor", "over=%d trips=%d gap %.3f ms max on %.3f ms", on_over, guard_trips, tms(gap_min_seen),
             tms(max_on[P_SOL]));
    n++;

    /* AB blocks of 2: blk and stim per RES, blocks 2p/2p+1 one A and one B
     * in the drawn order, A = the run's interval/hold */
    reset();
    cmd("STIM AB 2 60 80 10 20 5");
    log_buf[0] = 0;
    cmd("SOLRUN 50 20 16");
    EXPECT(";stim=ab;seed=0x00000005;seed_src=cmd;block=2;");
    while (ctl_run_active()) {
        advance_ms(1);
        loop_pass();
    }
    {
        int blk_b[8], orders[2] = {0, 0};
        for (int k = 1; k <= 16; k++) {
            int blk = (k - 1) / 2;
            snprintf(want, sizeof want, "RES;%d,0,1;", k); /* no MOTION edges here */
            const char *r = strstr(log_buf, want);
            if (!r) fail("stim ab", "no RES %d", k);
            snprintf(want, sizeof want, ";blk=%d;", blk);
            if (!strstr(r, want)) fail("stim ab", "RES %d: want %s", k, want);
            int b = strncmp(strstr(r, ";stim=") + 6, "rand", 4) == 0;
            if ((k - 1) % 2 == 0) blk_b[blk] = b;
            else if (b != blk_b[blk]) fail("stim ab", "RES %d: block %d mixes A and B", k, blk);
            if (!b && !strstr(r, ";iv_us=50000;hold_us=20000;phase_us=")) fail("stim ab", "RES %d: A plan", k);
            if (blk & 1 && (k - 1) % 2 == 0) {
                if (blk_b[blk] == blk_b[blk - 1]) fail("stim ab", "pair %d: not one A and one B", blk / 2);
                orders[blk_b[blk - 1]]++;
            }
        }
        if (!orders[0] || !orders[1]) fail("stim ab", "pair order never varies (%d A first, %d B first)", orders[0], orders[1]);
    }
    EXPECT("DONE;count=16;capture=board-host;stim=ab;seed=0x00000005|");
    /* ABX: A blocks are the exact legacy pattern */
    reset();
    cmd("STIM ABX 2 60 80 10 20 3");
    log_buf[0] = 0;
    cmd("SOLRUN 50 20 4");
    EXPECT(";stim=abx;seed=0x00000003;");
    while (ctl_run_active()) {
        advance_ms(1);
        loop_pass();
    }
    /* seed 3: pair 0 runs A first */
    EXPECT(";stim=fixed;blk=0;iv_us=50000;hold_us=20000;phase_us=0;dt_us=-1.000;slide=none;");
    EXPECT(";stim=fixed;blk=0;iv_us=50000;hold_us=20000;phase_us=0;dt_us=50000.000;slide=none;");
    EXPECT(";stim=rand;blk=1;");
    EXPECT("DONE;count=4;capture=board-host;stim=abx;seed=0x00000003|");
    /* one-shot: the next run is fixed again */
    log_buf[0] = 0;
    cmd("SOLRUN 50 20 1");
    EXPECT("capture=board-host;stim=fixed|");
    n++;
    n += stim_limits();
    return n;
}

/* ------------------------------------------------------------ closer limits (0.11.5)
 * Every closer path (CLOSE, PULSE, CLICKRUN fixed / RAND / AB) under one
 * per-closure maximum and one rolling duty limit (ctl.h). duty_bound()
 * checks the physical closure trace (pin on to pin off, late polls and guard
 * cuts included) against the promise: over any window from a closure's
 * start to a later closure's end, on-time <= (max + guard margin + cutoff
 * slack) + duty x window. No per-closure allowance: a late off edge is paid
 * from the credit, never forgiven. */
static void duty_bound(const char *what, uint32_t max_ms, uint32_t duty_pct)
{
    for (int i = 0; i < cl_n; i++) {
        uint64_t on = 0;
        for (int j = i; j < cl_n; j++) {
            on += cl_off_t[j] - cl_on_t[j];
            uint64_t w = cl_off_t[j] - cl_on_t[i];
            uint64_t lim = ms_to_ticks(max_ms + CTL_GUARD_MARGIN_MS) + (uint64_t)CTL_CLOSER_CUT_SLACK_US * (TB_HZ / 1000000u) +
                           w * duty_pct / 100u;
            if (on > lim)
                fail(what, "closures %d..%d: %.3f ms closed in %.3f ms (limit %.3f: %u ms + %u %%)", i, j, tms(on), tms(w),
                     tms(lim), max_ms, duty_pct);
        }
    }
}

static int closer_cases(void)
{
    int n = 0;
    /* PULSE bounds and strict numbers */
    reset();
    static const char *const bad_pulse[] = {"PULSE 0", "PULSE 499", "PULSE 5000", "PULSE -1", "PULSE +5", "PULSE 100abc",
                                            "PULSE 4294967296", "PULSE 99999999999999999999", "PULSE 00000000000000000100",
                                            "PULSE 0x10", "PULSE 1e2"};
    for (unsigned i = 0; i < sizeof bad_pulse / sizeof *bad_pulse; i++) {
        log_buf[0] = 0;
        cmd(bad_pulse[i]);
        if (!strstr(log_buf, "ERR;cmd=PULSE;reason=hold_ms;max_ms=498|") || closer_state)
            fail("closer pulse args", "%s -> %s", bad_pulse[i], log_buf);
        n++;
    }
    log_buf[0] = 0;
    cmd("PULSE");
    cmd("PULSE 10 20");
    cmd("CLOSE 10");
    cmd("OPEN 1");
    if (!strstr(log_buf, "ERR;cmd=PULSE;reason=args|ERR;cmd=PULSE;reason=args|ERR;cmd=CLOSE;reason=args|ERR;cmd=OPEN;reason=args|"))
        fail("closer args", "%s", log_buf);
    n++;

    /* PULSE 498: open at 498 ms; CLOSE = a 498 ms closure; the next one waits for credit */
    reset();
    cmd("PULSE 498");
    if (!closer_state) fail("closer pulse", "not closed");
    run_ms(600);
    if (closer_state || closer_max_on < ms_to_ticks(498) || closer_max_on > ms_to_ticks(498) + ms_to_ticks(1) / 10u)
        fail("closer pulse", "closed %.3f ms", tms(closer_max_on));
    reset();
    cmd("CLOSE");
    run_ms(499);
    if (closer_state || closer_max_on > ms_to_ticks(498) + ms_to_ticks(1) / 10u) fail("closer close", "closed %.3f ms", tms(closer_max_on));
    log_buf[0] = 0;
    cmd("CLOSE");
    if (closer_state || !strstr(log_buf, "ERR;cmd=CLOSE;reason=duty;wait_ms=")) fail("closer duty", "%s", log_buf);
    uint32_t wait = (uint32_t)atol(strstr(log_buf, "wait_ms=") + 8);
    if (wait < 490 || wait > 500) fail("closer duty", "wait_ms=%u (about 498 expected at 50 %%)", wait);
    run_ms(wait);
    log_buf[0] = 0;
    cmd("CLOSE");
    if (!closer_state || strstr(log_buf, "ERR")) fail("closer duty", "refused after wait_ms: %s", log_buf);
    cmd("OPEN");
    if (closer_state) fail("closer open", "still closed");
    n += 4;

    /* random manual closures: the duty bound holds whatever the timing */
    for (int it = 0; it < 40; it++) {
        reset();
        int hall = it & 1;
        if (hall) cmd("CLOSERLIM HALL");
        uint32_t mx = hall ? CTL_HALL_MAX_MS : CTL_CLOSER_MAX_MS, dp = hall ? CTL_HALL_DUTY_PCT : CTL_CLOSER_DUTY_PCT;
        for (int k = 0; k < 300; k++) {
            char line[40];
            int c = (int)rnd(4);
            if (c == 0) snprintf(line, sizeof line, "PULSE %u", 1 + rnd(mx));
            else if (c == 1) snprintf(line, sizeof line, "CLOSE");
            else if (c == 2) snprintf(line, sizeof line, "OPEN");
            else snprintf(line, sizeof line, "PULSE %u", 1 + rnd(mx + 50));
            cmd(line);
            run_ms(1 + rnd(hall ? 60 : 600));
        }
        run_ms(600);
        if (closer_state || closer_max_on > ms_to_ticks(mx) + ms_to_ticks(1) / 10u) fail("closer random", "closed %.3f ms", tms(closer_max_on));
        duty_bound(hall ? "closer random hall" : "closer random switch", mx, dp);
        n++;
    }

    /* CLICKRUN limits, SWITCH: hold <= 498, hold / interval <= 50 % */
    reset();
    cmd("CLICKCH b1 gnd act");
    static const char *const sw_bad[][2] = {{"CLICKRUN 1000 499 1", "hold"}, {"CLICKRUN 100 51 1", "duty"},
                                            {"CLICKRUN 2 2 1", "args"},      {"CLICKRUN 100 90 5", "duty"},
                                            {"CLICKRUN 60000 59999 1", "hold"}};
    for (unsigned i = 0; i < sizeof sw_bad / sizeof *sw_bad; i++) {
        char want[64];
        log_buf[0] = 0;
        cmd(sw_bad[i][0]);
        snprintf(want, sizeof want, "ERR;cmd=CLICKRUN;reason=%s", sw_bad[i][1]);
        if (!strstr(log_buf, want) || ctl_run_active()) fail("closer clickrun switch", "%s -> %s", sw_bad[i][0], log_buf);
        n++;
    }
    log_buf[0] = 0;
    cmd("CLICKRUN 1000 498 1"); /* the page's longest hold: 49.8 % */
    if (!ctl_run_active()) fail("closer clickrun 498", "%s", log_buf);
    feed("STOP\r\n");
    loop_pass();
    cmd("CLICKRUN 100 50 20"); /* exactly 50 % */
    run_ms(2200);
    if (!done_count || cl_n != 20) fail("closer clickrun 50%%", "closures %d: %s", cl_n, log_buf);
    duty_bound("closer clickrun 50%", CTL_CLOSER_MAX_MS, CTL_CLOSER_DUTY_PCT);
    n += 2;

    /* HALL: 20 ms, 10 % */
    reset();
    log_buf[0] = 0;
    cmd("CLOSERLIM HALL");
    if (!strstr(log_buf, "CLOSERLIM;profile=hall;max_ms=20;duty_pct=10|")) fail("closerlim hall", "%s", log_buf);
    cmd("CLICKCH k4 gnd act");
    static const char *const hall_bad[][2] = {{"CLICKRUN 1000 21 1", "hold"}, {"CLICKRUN 199 20 1", "duty"},
                                              {"CLICKRUN 100 40 1", "hold"}, {"CLICKRUN 49 5 1", "duty"}};
    for (unsigned i = 0; i < sizeof hall_bad / sizeof *hall_bad; i++) {
        char want[64];
        log_buf[0] = 0;
        cmd(hall_bad[i][0]);
        snprintf(want, sizeof want, "ERR;cmd=CLICKRUN;reason=%s", hall_bad[i][1]);
        if (!strstr(log_buf, want) || ctl_run_active()) fail("closer clickrun hall", "%s -> %s", hall_bad[i][0], log_buf);
        n++;
    }
    log_buf[0] = 0;
    cmd("STIM RAND 100 300 5 25"); /* hold_max over 20 */
    cmd("CLICKRUN 200 20 10");
    if (!strstr(log_buf, "ERR;cmd=CLICKRUN;reason=hold")) fail("closer hall rand hold", "%s", log_buf);
    feed("STOP\r\n"); /* disarms */
    loop_pass();
    log_buf[0] = 0;
    cmd("STIM RAND 21 100 5 20"); /* mean 12.5 / 60.5 = 21 % */
    cmd("CLICKRUN 200 20 10");
    if (!strstr(log_buf, "ERR;cmd=CLICKRUN;reason=duty")) fail("closer hall rand duty", "%s", log_buf);
    feed("STOP\r\n");
    loop_pass();
    cmd("STIM RAND 150 300 5 20"); /* mean 12.5 / 225 = 5.6 %, single cycles up to 13 % */
    log_buf[0] = 0;
    cmd("CLICKRUN 200 20 200");
    if (!ctl_run_active()) fail("closer hall rand", "%s", log_buf);
    for (int i = 0; i < 700 && ctl_run_active(); i++) run_ms(100);
    if (ctl_run_active() || !done_count || cl_n != 200) fail("closer hall rand", "closures %d", cl_n);
    if (closer_max_on > ms_to_ticks(20) + ms_to_ticks(1) / 10u) fail("closer hall rand", "closure %.3f ms", tms(closer_max_on));
    duty_bound("closer hall rand", CTL_HALL_MAX_MS, CTL_HALL_DUTY_PCT);
    n += 3;
    reset();
    cmd("CLOSERLIM HALL");
    cmd("CLICKCH b1 gnd act");
    cmd("CLICKRUN 200 20 50"); /* exactly 10 % */
    run_ms(10200);
    if (!done_count || cl_n != 50) fail("closer hall 10%%", "closures %d", cl_n);
    duty_bound("closer hall 10%", CTL_HALL_MAX_MS, CTL_HALL_DUTY_PCT);
    n++;

    /* SWITCH with long random holds: the rolling limit stretches gaps, never exceeded */
    reset();
    cmd("CLICKCH b1 gnd act");
    cmd("STIM RAND 10 600 1 300 0x99"); /* clamped iv_min 301: mean 150.5 / 450.5 = 33 % */
    log_buf[0] = 0;
    cmd("CLICKRUN 1000 300 300");
    if (!ctl_run_active()) fail("closer switch rand", "%s", log_buf);
    for (int i = 0; i < 4000 && ctl_run_active(); i++) run_ms(100);
    if (ctl_run_active() || cl_n != 300) fail("closer switch rand", "closures %d", cl_n);
    duty_bound("closer switch rand", CTL_CLOSER_MAX_MS, CTL_CLOSER_DUTY_PCT);
    n++;

    /* late off edges at depleted credit (review of 8279969): HALL, PULSE 1
     * every 12 ms, the release serviced `late` after the close (1 ms
     * commanded, the 3 ms cutoff not reached), then open until the next
     * PULSE. 0.11.5 as first written accepted all 100 (200 ms closed in
     * 1200 ms): the overrun was forgiven at zero credit. Now the physical
     * on-time is charged, closures are admitted on their worst case (hold +
     * 2 ms + slack), PULSEs are refused for duty and the bound holds. */
    for (uint32_t late = 1500; late <= 2900; late += 350) { /* > 1.2 ms: over 10 % physical */
        reset();
        cmd("CLOSERLIM HALL");
        int refused = 0;
        for (int k = 0; k < 100; k++) {
            uint64_t t0 = ms_to_ticks(1) + (uint64_t)k * ms_to_ticks(12);
            set_time(t0);
            log_buf[0] = 0;
            cmd("PULSE 1");
            if (!closer_state) {
                if (!strstr(log_buf, "ERR;cmd=PULSE;reason=duty;wait_ms=")) fail("closer late", "not closed: %s", log_buf);
                refused++;
            }
            set_time(t0 + late * (TB_HZ / 1000000u));
            loop_pass(); /* the late release */
            if (closer_state) fail("closer late", "still closed after the release");
        }
        if (guard_trips || strstr(log_buf, "FAILSAFE")) fail("closer late", "guard cut at %u us", late);
        if (!refused) fail("closer late", "late %u us: all 100 PULSEs accepted", late);
        duty_bound("closer late", CTL_HALL_MAX_MS, CTL_HALL_DUTY_PCT);
        n++;
    }
    /* the same through a run: CLICKRUN under HALL with the main loop
     * polling only every 1.9 ms (each open up to 1.9 ms late) */
    for (int sw = 0; sw < 2; sw++) {
        reset();
        if (!sw) cmd("CLOSERLIM HALL");
        cmd("CLICKCH b1 gnd act");
        cmd(sw ? "CLICKRUN 100 50 40" : "CLICKRUN 200 20 40");
        for (int i = 0; i < 20000 && ctl_run_active(); i++) {
            set_time(now_t + 1900 * (TB_HZ / 1000000u));
            loop_pass();
        }
        if (ctl_run_active() || cl_n != 40 || guard_trips) fail("closer late run", "closures %d trips %d", cl_n, guard_trips);
        duty_bound("closer late run", sw ? CTL_CLOSER_MAX_MS : CTL_HALL_MAX_MS, sw ? CTL_CLOSER_DUTY_PCT : CTL_HALL_DUTY_PCT);
        n++;
    }
    /* worst-case admission: a 20 ms HALL closure needs credit for 22 ms
     * (+ slack), not 20: with ~20.2 ms of credit it is refused, after the
     * reported wait it is accepted */
    reset();
    cmd("CLOSERLIM HALL");
    cmd("PULSE 20");
    run_ms(21);  /* credit ~4.1 ms */
    run_ms(161); /* ~20.2 ms */
    log_buf[0] = 0;
    cmd("PULSE 20");
    if (closer_state || !strstr(log_buf, "ERR;cmd=PULSE;reason=duty;wait_ms=")) fail("closer worst", "%s", log_buf);
    uint32_t w20 = (uint32_t)atol(strstr(log_buf, "wait_ms=") + 8);
    if (w20 < 15 || w20 > 20) fail("closer worst", "wait_ms=%u (about 18 expected)", w20);
    run_ms(w20);
    log_buf[0] = 0;
    cmd("PULSE 20");
    if (!closer_state || strstr(log_buf, "ERR")) fail("closer worst", "refused after wait_ms: %s", log_buf);
    n++;

    /* CLOSERLIM: custom tighter only, busy, query */
    reset();
    static const char *const lim_bad[] = {"CLOSERLIM 499 10", "CLOSERLIM 100 51", "CLOSERLIM 0 10", "CLOSERLIM 10 0",
                                          "CLOSERLIM 10", "CLOSERLIM 10 10 10", "CLOSERLIM hall", "CLOSERLIM -1 5",
                                          "CLOSERLIM 99999999999 5", "CLOSERLIM HALL 1"};
    for (unsigned i = 0; i < sizeof lim_bad / sizeof *lim_bad; i++) {
        log_buf[0] = 0;
        cmd(lim_bad[i]);
        if (!strstr(log_buf, "ERR;cmd=CLOSERLIM;reason=args")) fail("closerlim args", "%s -> %s", lim_bad[i], log_buf);
        n++;
    }
    log_buf[0] = 0;
    cmd("CLOSERLIM 100 25");
    cmd("CLOSERLIM");
    if (!strstr(log_buf, "CLOSERLIM;profile=custom;max_ms=100;duty_pct=25|CLOSERLIM;profile=custom;max_ms=100;duty_pct=25|"))
        fail("closerlim custom", "%s", log_buf);
    cmd("PULSE 100");
    log_buf[0] = 0;
    cmd("CLOSERLIM SWITCH");
    if (!strstr(log_buf, "ERR;cmd=CLOSERLIM;reason=busy")) fail("closerlim busy", "%s", log_buf);
    run_ms(150);
    log_buf[0] = 0;
    cmd("CLOSERLIM SWITCH");
    if (!strstr(log_buf, "CLOSERLIM;profile=switch;max_ms=498;duty_pct=50|")) fail("closerlim switch", "%s", log_buf);
    n += 3;

    /* manual closer during a run, STOP during a closure, guard latch */
    reset();
    cmd("CLICKCH b1 gnd act");
    cmd("CLICKRUN 100 40 5");
    log_buf[0] = 0;
    cmd("CLOSE");
    cmd("PULSE 10");
    cmd("OPEN");
    cmd("CLOSERLIM HALL");
    if (!strstr(log_buf, "ERR;cmd=CLOSE;reason=busy|ERR;cmd=PULSE;reason=busy|ERR;cmd=OPEN;reason=busy|ERR;cmd=CLOSERLIM;reason=busy|"))
        fail("closer busy", "%s", log_buf);
    reset();
    cmd("CLOSE");
    feed("STOP\r\n");
    loop_pass();
    if (closer_state || !strstr(log_buf, "STOPPED|")) fail("closer stop", "closer %d", closer_state);
    reset();
    feed("PULSE 300\r\nCLICKCH b1\r\nCLICKRUN 100 40 5\r\nSTOP\r\n"); /* one burst: STOP wins over every line before it */
    loop_pass();
    loop_pass();
    if (closer_state || cl_n || strstr(log_buf, "RUN;") || !strstr(log_buf, "STOPPED|")) fail("closer stop burst", "%s", log_buf);
    reset();
    fake_latched = 1;
    log_buf[0] = 0;
    cmd("CLOSE");
    cmd("PULSE 10");
    cmd("EMOUT FWD");
    cmd("SOLRUN 300 150 1");
    cmd("CLICKCH b1");
    cmd("CLICKRUN 100 40 1");
    if (!strstr(log_buf, "ERR;cmd=CLOSE;reason=guard|ERR;cmd=PULSE;reason=guard|ERR;cmd=EMOUT;reason=guard|"
                         "ERR;cmd=SOLRUN;reason=guard|") || !strstr(log_buf, "ERR;cmd=CLICKRUN;reason=guard|") ||
        closer_state || any_pin() || ctl_run_active())
        fail("closer guard latched", "%s", log_buf);
    fake_latched = 0;
    /* MCAP busy (0.11.7): runs are refused while the motion stream owns the CDC */
    reset();
    capture_busy = 1;
    log_buf[0] = 0;
    cmd("SOLRUN 300 50 3");
    cmd("CLICKCH b1 gnd act");
    cmd("CLICKRUN 100 40 3");
    if (!strstr(log_buf, "ERR;cmd=SOLRUN;reason=busy|") || !strstr(log_buf, "ERR;cmd=CLICKRUN;reason=busy|") ||
        ctl_run_active() || any_pin() || closer_state)
        fail("mcap busy refuses runs", "%s", log_buf);
    capture_busy = 0;
    log_buf[0] = 0;
    cmd("CLICKRUN 100 40 3");
    if (!strstr(log_buf, "RUN;") || !ctl_run_active()) fail("run after mcap", "%s", log_buf);
    reset();
    n += 5;
    return n;
}

/* ------------------------------------------------------------ fail-safe stops (0.11.5) */
static void expect_failsafe(const char *what, const char *reason)
{
    char want[64];
    snprintf(want, sizeof want, "ERR;cmd=FAILSAFE;reason=%s|STOPPED|", reason);
    if (!strstr(log_buf, want) || ctl_run_active() || any_pin() || closer_state || stopped_bad)
        fail(what, "want %s, run=%d pins=%d closer=%d log %s", want, ctl_run_active(), any_pin(), closer_state, log_buf);
}

static int failsafe_cases(void)
{
    int n = 0;
    /* heartbeat: silent host, active run -> stop after hb_ms; bytes keep it alive */
    reset();
    auto_hb = 0;
    cmd("SOLRUN 300 150 1000");
    run_ms(CTL_HB_MS - 100);
    if (!ctl_run_active() || strstr(log_buf, "FAILSAFE")) fail("hb early", "%s", log_buf);
    run_ms(200);
    expect_failsafe("hb", "heartbeat");
    n++;
    reset();
    auto_hb = 0;
    cmd("HEARTBEAT 3000");
    cmd("CLICKCH b1 gnd act");
    cmd("CLICKRUN 100 40 1000");
    run_ms(2900);
    if (!ctl_run_active()) fail("hb 3000 early", "%s", log_buf);
    feed("\r\n"); /* any byte counts */
    run_ms(2900);
    if (!ctl_run_active()) fail("hb byte", "%s", log_buf);
    run_ms(200);
    expect_failsafe("hb 3000", "heartbeat");
    n++;
    reset();
    log_buf[0] = 0;
    cmd("HEARTBEAT 1999");
    cmd("HEARTBEAT 60001");
    cmd("HEARTBEAT 0");
    cmd("HEARTBEAT x");
    cmd("HEARTBEAT 5000 1");
    cmd("HEARTBEAT");
    if (!strstr(log_buf, "ERR;cmd=HEARTBEAT;reason=args|ERR;cmd=HEARTBEAT;reason=args|ERR;cmd=HEARTBEAT;reason=args|"
                         "ERR;cmd=HEARTBEAT;reason=args|ERR;cmd=HEARTBEAT;reason=args|HEARTBEAT;ms=10000|"))
        fail("hb args", "%s", log_buf);
    n++;
    reset(); /* host present (bytes every pass): a 30 s run is never stopped */
    cmd("SOLRUN 300 150 100");
    for (int i = 0; i < 310 && ctl_run_active(); i++) run_ms(100);
    if (strstr(log_buf, "FAILSAFE") || !done_count) fail("hb alive", "%s", log_buf);
    n++;
    reset(); /* idle and silent: nothing happens */
    auto_hb = 0;
    run_ms(30000);
    if (strstr(log_buf, "FAILSAFE") || strstr(log_buf, "STOPPED")) fail("hb idle", "%s", log_buf);
    n++;
    reset(); /* a manual closure is active too (it ends itself first: 498 < hb) */
    auto_hb = 0;
    cmd("HEARTBEAT 2000");
    cmd("CLOSE");
    run_ms(3000);
    if (strstr(log_buf, "FAILSAFE") || closer_state) fail("hb close", "%s", log_buf);
    n++;

    /* host link: USB unconfigured or DTR dropped while active -> stop, queued lines discarded */
    reset();
    ctl_link(1, 1);
    cmd("SOLRUN 300 150 10");
    run_ms(20);
    ctl_link(0, 1);
    loop_pass();
    expect_failsafe("usb", "usb");
    n++;
    reset();
    ctl_link(1, 1);
    cmd("CLICKCH b1 gnd act");
    cmd("CLICKRUN 100 40 10");
    run_ms(20);
    if (!closer_state) fail("port", "not closed");
    log_buf[0] = 0;
    feed("CLICKRUN 100 40 10\r\nPULSE 10\r\nCLO"); /* queued and partial lines the closed port left behind */
    ctl_link(1, 0);
    run_ms(5);
    feed("SE\r\n"); /* rest of the partial line: dropped */
    run_ms(5);
    expect_failsafe("port", "port");
    if (strstr(log_buf, "RUN;") || cl_n != 1 || closer_state) fail("port flush", "closures %d: %s", cl_n, log_buf);
    ctl_link(1, 1); /* the host comes back: the first line runs */
    log_buf[0] = 0;
    cmd("CLOSERLIM");
    if (!strstr(log_buf, "CLOSERLIM;profile=switch")) fail("port reopen", "%s", log_buf);
    n++;
    reset(); /* idle link drops: no stop line, EM OUT off at once */
    ctl_link(1, 1);
    cmd("EMOUT FWD");
    log_buf[0] = 0;
    ctl_link(1, 0);
    loop_pass();
    if (strstr(log_buf, "STOPPED") || strstr(log_buf, "FAILSAFE") || any_pin()) fail("link idle", "em %d log %s", pin_em1, log_buf);
    n++;
    reset(); /* STOPPED is retried until it goes out; ERR first */
    ctl_link(1, 1);
    cmd("SOLRUN 300 150 10");
    run_ms(20);
    ack_fail = 3;
    ctl_link(0, 0);
    for (int i = 0; i < 5; i++) loop_pass();
    expect_failsafe("usb retry", "usb");
    n++;

    /* DUT: configured during the run and gone -> stop; never there -> flag 3 run goes on */
    reset();
    dut_ready = 1;
    cmd("SOLRUN 300 150 10");
    run_ms(400);
    dut_ready = 0;
    run_ms(1);
    expect_failsafe("dut", "dut");
    dut_ready = 1;
    n++;
    reset();
    dut_ready = 0;
    cmd("SOLRUN 50 10 5");
    run_ms(400);
    if (strstr(log_buf, "FAILSAFE") || !done_count) fail("dut absent", "%s", log_buf);
    dut_ready = 1;
    n++;

    /* guard trip during a run -> stop (the guard cut the output; the run must not go on) */
    reset();
    cmd("SOLRUN 300 150 10");
    run_ms(20);
    if (!pin_sol) fail("guard stop", "no pulse");
    advance_ms(200); /* stalled loop: the guard cuts at 152 ms */
    loop_pass(); /* sees the trip: stops */
    loop_pass(); /* reports it */
    expect_failsafe("guard stop", "guard");
    run_ms(1000);
    if (pin_sol || ctl_run_active()) fail("guard stop", "pulsed again");
    n++;
    reset(); /* EMOUT alone ending at the 500 ms guard is not a fail-safe stop */
    cmd("EMOUT FWD");
    run_ms(700);
    if (strstr(log_buf, "FAILSAFE") || any_pin()) fail("guard em", "%s", log_buf);
    n++;

    /* manual closure ended by the guard (review of 8279969): the loop stalls
     * after CLOSE / PULSE until the cutoff opens the pin. When it resumes,
     * the release has come due as well; the trip is still a FAILSAFE stop
     * (reported once), whichever ends the closure in ctl.c: the release,
     * OPEN or STOP. */
    for (int how = 0; how < 4; how++) {
        reset();
        if (how == 1) cmd("CLOSERLIM HALL");
        cmd(how == 1 ? "PULSE 20" : "CLOSE");
        if (!closer_state) fail("manual guard", "not closed");
        advance_ms(how == 1 ? 30 : 600); /* stalled: the guard opens at hold + 2 ms */
        if (closer_state || !guard_trips) fail("manual guard", "guard did not open");
        log_buf[0] = 0;
        if (how == 2) cmd("OPEN");
        else if (how == 3) feed("STOP\r\n");
        loop_pass();
        loop_pass();
        loop_pass();
        expect_failsafe(how == 0 ? "manual guard close" : how == 1 ? "manual guard hall" : how == 2 ? "manual guard open" : "manual guard stop",
                        "guard");
        run_ms(100);
        const char *f = strstr(log_buf, "FAILSAFE");
        if (!f || strstr(f + 1, "FAILSAFE")) fail("manual guard", "reported %s: %s", f ? "twice" : "never", log_buf);
        n++;
    }
    reset(); /* a manual closure that ends on time: no trip, no stop */
    cmd("PULSE 100");
    run_ms(300);
    if (strstr(log_buf, "FAILSAFE") || guard_trips || closer_state) fail("manual on time", "%s", log_buf);
    n++;

    /* EMOUT: exactly one token; junk after it never arms the bridge */
    reset();
    static const char *const em_bad[] = {"EMOUT FWD x", "EMOUT REV 1", "EMOUT FWD FWD", "EMOUT OFF now", "EMOUT", "EMOUT fwd"};
    for (unsigned i = 0; i < sizeof em_bad / sizeof *em_bad; i++) {
        log_buf[0] = 0;
        cmd(em_bad[i]);
        if (!strstr(log_buf, "ERR;cmd=EMOUT;reason=args|") || any_pin() || guard_cut_at)
            fail("emout args", "%s -> %s (em %d/%d)", em_bad[i], log_buf, pin_em1, pin_em2);
        n++;
    }
    log_buf[0] = 0;
    cmd("EMOUT REV");
    if (!pin_em2 || pin_em1 || !strstr(log_buf, "EMOUT;state=REV|")) fail("emout rev", "%s", log_buf);
    cmd("EMOUT OFF");
    if (any_pin()) fail("emout off", "em %d/%d", pin_em1, pin_em2);
    n++;

    /* port closed and reopened within one main-loop pass (review of
     * 8279969): DTR falls and rises again before ctl_link samples it, so
     * both samples read 1. The close is latched in the USB interrupt
     * (cmdq_port_closed): the run stops (FAILSAFE port, STOPPED), lines of
     * the closed session (queued, partial, a STOP) never run, the reopened
     * session's lines run after STOPPED. */
    reset();
    ctl_link(1, 1);
    cmd("CLICKCH b1 gnd act");
    cmd("CLICKRUN 100 40 10");
    run_ms(20);
    if (!closer_state) fail("port blip", "not closed");
    log_buf[0] = 0;
    feed("CLICKRUN 100 40 10\r\nPULSE 10\r\nCLO" PORT_CLOSE "STATUS\r\n");
    loop_pass();
    loop_pass();
    loop_pass();
    expect_failsafe("port blip", "port");
    if (!strstr(log_buf, "ERR;cmd=FAILSAFE;reason=port|STOPPED|STATE|") || strstr(log_buf, "RUN;") || strstr(log_buf, "busy") ||
        strstr(log_buf, "PULSE") || cl_n != 1)
        fail("port blip", "closures %d: %s", cl_n, log_buf);
    n++;
    /* the close at every point of one command step where the USB IRQ can
     * run (and raised inside each critical section): a line already popped
     * before it may run, nothing queued before it runs after it, the run is
     * stopped and the new session's STATUS answers after STOPPED */
    for (int mode = 0; mode < 2; mode++) {
        for (int pt = 0; pt < 4; pt++) {
            reset();
            ctl_link(1, 1);
            cmd("SOLRUN 300 150 10");
            run_ms(20);
            log_buf[0] = 0;
            feed("SOLRUN 300 150 10\r\nEMOUT FWD\r\n");
            isr_bytes = PORT_CLOSE "STATUS\r\n";
            isr_mode = mode ? ISR_IN_CRITICAL : ISR_AT_POINT;
            isr_point = pt;
            isr_save_n = pt + 1;
            for (int i = 0; i < 6; i++) loop_pass();
            if (isr_bytes) continue; /* this critical section does not exist in this path */
            const char *f = strstr(log_buf, "ERR;cmd=FAILSAFE;reason=port|STOPPED|");
            if (!f || strstr(f, "RUN;") || strstr(f, "EMOUT;") || !strstr(f, "STATE|") || ctl_run_active() || any_pin())
                fail("port blip point", "mode %d point %d: %s", mode, pt, log_buf);
            n++;
        }
    }
    reset(); /* idle: no stop lines, EM OUT off at once, nothing queued before it runs */
    ctl_link(1, 1);
    cmd("EMOUT FWD");
    log_buf[0] = 0;
    feed("EMOUT FWD\r\n" PORT_CLOSE "STATUS\r\n");
    loop_pass();
    loop_pass();
    if (strstr(log_buf, "STOPPED") || strstr(log_buf, "FAILSAFE") || strstr(log_buf, "EMOUT;") || any_pin() ||
        !strstr(log_buf, "STATE|"))
        fail("port blip idle", "em %d log %s", pin_em1, log_buf);
    n++;
    reset(); /* a USB reset between two passes: reason usb */
    ctl_link(1, 1);
    cmd("SOLRUN 300 150 10");
    run_ms(20);
    log_buf[0] = 0;
    feed(USB_RESET);
    loop_pass();
    loop_pass();
    expect_failsafe("usb blip", "usb");
    n++;
    reset(); /* a STOP of the closed session is answered by the fail-safe STOPPED; one after the reopen by its own */
    ctl_link(1, 1);
    cmd("SOLRUN 300 150 10");
    run_ms(20);
    log_buf[0] = 0;
    feed("STOP\r\n" PORT_CLOSE);
    for (int i = 0; i < 4; i++) loop_pass();
    {
        const char *st = strstr(log_buf, "ERR;cmd=FAILSAFE;reason=port|STOPPED|");
        if (!st || strstr(st + 1, "STOPPED|STOPPED") || strstr(log_buf, "STOPPED|ERR")) fail("port blip stop", "%s", log_buf);
    }
    reset();
    ctl_link(1, 1);
    cmd("SOLRUN 300 150 10");
    run_ms(20);
    log_buf[0] = 0;
    feed(PORT_CLOSE "STOP\r\n");
    for (int i = 0; i < 4; i++) loop_pass();
    if (!strstr(log_buf, "ERR;cmd=FAILSAFE;reason=port|STOPPED|STOPPED|")) fail("port blip new stop", "%s", log_buf);
    n += 2;
    return n;
}

/* ------------------------------------------------------------ solenoid / EM OUT limits (0.11.6)
 * trace_bound(): over any window from a drive's start to a later drive's end,
 * physical on-time <= (max + guard margin + cutoff slack) + duty x window, on
 * the pin trace (late polls and guard cuts included). */
static void trace_bound(const char *what, const struct ptrace *p, uint32_t max_ms, uint32_t duty_pct)
{
    for (int i = 0; i < p->n; i++) {
        uint64_t on = 0;
        for (int j = i; j < p->n; j++) {
            on += p->off[j] - p->on[j];
            uint64_t w = p->off[j] - p->on[i];
            uint64_t lim = ms_to_ticks(max_ms + CTL_GUARD_MARGIN_MS) + (uint64_t)CTL_CUT_SLACK_US * (TB_HZ / 1000000u) +
                           w * duty_pct / 100u;
            if (on > lim)
                fail(what, "drives %d..%d: %.3f ms on in %.3f ms (limit %.3f: %u ms + %u %%)", i, j, tms(on), tms(w),
                     tms(lim), max_ms, duty_pct);
        }
    }
}

/* the whole run, the main loop polling every step_us */
static void run_to_end(uint32_t step_us)
{
    for (uint64_t guard = 0; (ctl_run_active() || pin_sol) && guard < 100000000u; guard++) {
        set_time(now_t + (uint64_t)step_us * US);
        loop_pass();
    }
}

static unsigned long sol_waits(void)
{
    struct ctl_safety sf;
    ctl_safety(&sf);
    return sf.sol_waits;
}

static uint32_t wait_ms_of(const char *log)
{
    const char *w = strstr(log, "wait_ms=");
    if (!w) fail("sol", "no wait_ms in %s", log);
    return (uint32_t)atol(w + 8);
}

static int sol_cases(void)
{
    int n = 0;
    struct ctl_safety sf;
    static const char HOLD[] = "reason=hold;max_ms=100;duty_pct=20|", DUTY[] = "reason=duty;max_ms=100;duty_pct=20|";

    /* boot defaults, STATE fields, SOLLIM reply */
    reset_prod();
    ctl_safety(&sf);
    if (strcmp(sf.sol_lim, "default") || sf.sol_max_ms != CTL_SOL_MAX_MS || sf.sol_duty_pct != CTL_SOL_DUTY_PCT ||
        sf.sol_waits || CTL_SOL_MAX_MS != 100 || CTL_SOL_DUTY_PCT != 20 || CTL_EM_DUTY_PCT != 20)
        fail("sol defaults", "%s %lu %lu %lu", sf.sol_lim, sf.sol_max_ms, sf.sol_duty_pct, sf.sol_waits);
    log_buf[0] = 0;
    cmd("SOLLIM");
    EXPECT("SOLLIM;profile=default;max_ms=100;duty_pct=20|");
    n++;

    /* SOLRUN refused up front at the boundaries, accepted exactly at them */
    static const struct {
        const char *line, *want;
    } up[] = {
        {"SOLRUN 300 150 110", HOLD}, /* the 0.11.5 page default (50 %) */
        {"SOLRUN 600 101 1", HOLD},
        {"SOLRUN 1000 498 1", HOLD},
        {"SOLRUN 499 100 1", DUTY},   /* 20.04 % */
        {"SOLRUN 300 61 1", DUTY},    /* 20.33 % */
        {"SOLRUN 101 100 5", DUTY},   /* 99 % */
        {"SOLRUN 102 101 5", HOLD},   /* hold is checked first */
        {"SOLRUN 1000 499 1", "ERR;cmd=SOLRUN;reason=args|"},
        {"SOLRUN 500 100 3", "RUN;"}, /* exactly 100 ms and exactly 20 % */
        {"SOLRUN 300 60 3", "RUN;"},
        {"SOLRUN 300 50 3", "RUN;"},  /* the jig's setting (16.7 %) */
        {"SOLRUN 60000 100 1", "RUN;"},
        {"SOLRUN 5 1 3", "RUN;"},
    };
    for (unsigned i = 0; i < sizeof up / sizeof *up; i++) {
        for (int alias = 0; alias < 2; alias++) {
            char line[64], want[80];
            snprintf(line, sizeof line, "%s%s", alias ? "EMRUN" : "SOLRUN", up[i].line + 6);
            if (up[i].want[0] == 'r') snprintf(want, sizeof want, "ERR;cmd=%s;%s", alias ? "EMRUN" : "SOLRUN", up[i].want);
            else if (up[i].want[0] == 'E') snprintf(want, sizeof want, "ERR;cmd=%s;reason=args|", alias ? "EMRUN" : "SOLRUN");
            else snprintf(want, sizeof want, "%s", up[i].want);
            reset_prod();
            log_buf[0] = 0;
            cmd(line);
            if (!strstr(log_buf, want)) fail("sol up-front", "%s -> %s (want %s)", line, log_buf, want);
            if (want[0] == 'E') {
                run_ms(20);
                if (ctl_run_active() || any_pin() || tr_sol.n) fail("sol up-front", "%s drove the solenoid", line);
            } else {
                run_to_end(100);
                if (!strstr(log_buf, "DONE;") || on_over) fail("sol up-front", "%s did not finish: %s", line, log_buf);
                trace_bound(line, &tr_sol, CTL_SOL_MAX_MS, CTL_SOL_DUTY_PCT);
            }
            n++;
        }
    }

    /* STIM: random holds over the maximum, random mean over the duty, AB base hold */
    static const struct {
        const char *stim, *run, *want;
    } st[] = {
        {"STIM RAND 400 600 50 101 7", "SOLRUN 500 80 1", HOLD},
        {"STIM RAND 200 300 40 70 7", "SOLRUN 250 50 1", DUTY}, /* mean 110 / 500 = 22 % */
        {"STIM AB 4 500 600 50 60 7", "SOLRUN 500 101 1", HOLD},
        {"STIM AB 4 500 600 50 60 7", "SOLRUN 400 90 1", DUTY},  /* A block 22.5 % */
        {"STIM AB 4 300 300 70 80 7", "SOLRUN 500 50 1", DUTY},  /* B blocks 25 % */
    };
    for (unsigned i = 0; i < sizeof st / sizeof *st; i++) {
        reset_prod();
        cmd(st[i].stim);
        log_buf[0] = 0;
        cmd(st[i].run);
        if (!strstr(log_buf, st[i].want) || ctl_run_active()) fail("sol stim", "%s + %s -> %s", st[i].stim, st[i].run, log_buf);
        n++;
    }

    /* runtime limiter: random holds with a mean inside the limit but single
     * cycles at 25 % (hold 100 / iv 400): the credit delays those, the trace
     * keeps the bound, every pulse still runs */
    reset_prod();
    cmd("STIM RAND 400 600 60 100 12345");
    log_buf[0] = 0;
    cmd("SOLRUN 500 80 300");
    if (!strstr(log_buf, "RUN;")) fail("sol rand", "%s", log_buf);
    run_to_end(700);
    if (!strstr(log_buf, "DONE;") || tr_sol.n != 300 || on_over) fail("sol rand", "pulses %d", tr_sol.n);
    trace_bound("sol rand", &tr_sol, CTL_SOL_MAX_MS, CTL_SOL_DUTY_PCT);
    printf("sol: RAND 400-600 / 60-100 ms, 300 pulses, %lu delayed for credit\n", sol_waits());
    n++;

    /* the page's default measurement (owner decision: 1010 cycles for every
     * run) at the jig setting 300 / 50 ms: 16.7 %, inside 20 %. The page
     * narrows its random ranges for sensor runs until the shortest interval
     * refills the longest pulse + 3 ms at 20 % (protocol.js stimRanges /
     * solWaitFree): the default +-40 % becomes RAND 265-335 / 50 ms (mean
     * interval 300 kept) and A/B uses the same B range with A = 300 / 50.
     * A credit wait would stretch a random off gap, so none may happen: every
     * seed, every mode, 1010 pulses, polled every 500 us and every 1.9 ms
     * (each pulse up to 1.9 ms late off). The old +-40 % range (180-420 /
     * 30-70) is run once for contrast: it does wait. */
    {
        static const char *const stims[] = {"STIM FIXED", "STIM RAND 265 335 50 50", "STIM AB 200 265 335 50 50",
                                            "STIM ABX 200 265 335 50 50", "STIM RAND 270 330 49 51"};
        static const uint32_t seeds[] = {2026, 1, 42, 777, 12345, 0x7fffffffu, 0xa5a5a5a5u, 0xdeadbeefu};
        int runs = 0;
        for (unsigned m = 0; m < sizeof stims / sizeof *stims; m++) {
            for (unsigned k = 0; k < (m ? sizeof seeds / sizeof *seeds : 1u); k++) {
                for (int late = 0; late < 2; late++) {
                    char what[96], line[80];
                    if (m) snprintf(line, sizeof line, "%s %lu", stims[m], (unsigned long)seeds[k]);
                    else snprintf(line, sizeof line, "%s", stims[m]);
                    snprintf(what, sizeof what, "sol 1010 %s%s", line, late ? " late" : "");
                    reset_prod();
                    cmd(line);
                    log_buf[0] = 0;
                    uint64_t t0 = now_t;
                    cmd("SOLRUN 300 50 1010");
                    if (!strstr(log_buf, "RUN;")) fail(what, "%s", log_buf);
                    run_to_end(late ? 1900 : 500);
                    uint64_t on_sum = 0;
                    for (int q = 0; q < tr_sol.n; q++) on_sum += tr_sol.off[q] - tr_sol.on[q];
                    double duty = tms(on_sum) / tms(now_t - t0) * 100.0;
                    /* the 8 KiB log keeps only the start of 1010 RES lines: completion = all pulses, run over */
                    if (ctl_run_active() || tr_sol.n != 1010 || on_over || duty > CTL_SOL_DUTY_PCT)
                        fail(what, "pulses %d, duty %.2f %%, run=%d on_over=%d", tr_sol.n, duty, ctl_run_active(), on_over);
                    if (sol_waits()) fail(what, "%lu pulses waited for credit", sol_waits());
                    trace_bound(what, &tr_sol, CTL_SOL_MAX_MS, CTL_SOL_DUTY_PCT);
                    if (k == 0 && !late)
                        printf("sol: %s + SOLRUN 300 50 1010 in %.1f s, duty %.2f %%, 0 delayed for credit\n", line,
                               tms(now_t - t0) / 1000.0, duty);
                    runs++;
                    n++;
                }
            }
        }
        printf("sol: %d runs x 1010 pulses (fixed, RAND, AB, ABX; %u seeds; polls 0.5 / 1.9 ms), 0 credit waits\n", runs,
               (unsigned)(sizeof seeds / sizeof *seeds));
        reset_prod();
        cmd("STIM RAND 180 420 30 70 2026"); /* the un-narrowed +-40 % range */
        cmd("SOLRUN 300 50 1010");
        run_to_end(500);
        if (tr_sol.n != 1010 || !sol_waits()) fail("sol 1010 old rand", "pulses %d waits %lu", tr_sol.n, sol_waits());
        trace_bound("sol 1010 old rand", &tr_sol, CTL_SOL_MAX_MS, CTL_SOL_DUTY_PCT);
        printf("sol: un-narrowed RAND 180-420 / 30-70 ms (seed 2026): %lu of 1010 delayed for credit (why the page narrows)\n",
               sol_waits());
        n++;
    }

    /* PR #32 review: no EM drive during the whole sensor run (initial
     * delay, pulses, gaps); OFF always answers; after DONE EMOUT works
     * again. SOLRUN while EM OUT is driven: em_on, until OFF or its 500 ms
     * run is over. */
    reset_prod();
    log_buf[0] = 0;
    cmd("SOLRUN 300 50 4");
    cmd("EMOUT FWD"); /* initial delay */
    int em_busy = 0;
    for (int k = 0; k < 1400 && ctl_run_active(); k++) {
        run_ms(1);
        if (k % 37 == 0) {
            log_buf[0] = 0;
            cmd(k & 1 ? "EMOUT REV" : "EMOUT FWD");
            if (!strstr(log_buf, "ERR;cmd=EMOUT;reason=busy|") || pin_em1 || pin_em2) fail("sol em busy", "k=%d %s", k, log_buf);
            em_busy++;
            log_buf[0] = 0;
            cmd("EMOUT OFF");
            if (!strstr(log_buf, "EMOUT;state=OFF|")) fail("sol em busy", "OFF refused: %s", log_buf);
        }
    }
    if (ctl_run_active() || tr_em.n || em_busy < 20) fail("sol em busy", "run=%d em drives=%d", ctl_run_active(), tr_em.n);
    log_buf[0] = 0;
    cmd("EMOUT FWD");
    if (strcmp(log_buf, "EMOUT;state=FWD|") || !pin_em1) fail("sol em after", "%s", log_buf);
    log_buf[0] = 0;
    cmd("SOLRUN 300 50 4");
    if (strcmp(log_buf, "ERR;cmd=SOLRUN;reason=em_on|") || ctl_run_active()) fail("sol em_on", "%s", log_buf);
    run_ms(510); /* EM OUT's run is over (cut by the guard) */
    log_buf[0] = 0;
    cmd("SOLRUN 300 50 4");
    if (!strstr(log_buf, "RUN;mode=")) fail("sol em_on over", "%s", log_buf);
    n++;

    /* deficit recovery: exactly 20 % with late polls (every 1.9 ms, each
     * pulse up to 1.9 ms longer than commanded): the overrun is paid from the
     * credit, later pulses wait for it, the bound holds, nothing is skipped */
    reset_prod();
    cmd("SOLRUN 500 100 60");
    run_to_end(1900);
    if (!strstr(log_buf, "DONE;") || tr_sol.n != 60 || on_over) fail("sol late", "pulses %d", tr_sol.n);
    if (!sol_waits()) fail("sol late", "no pulse waited for credit");
    trace_bound("sol late", &tr_sol, CTL_SOL_MAX_MS, CTL_SOL_DUTY_PCT);
    printf("sol: 500/100 ms polled every 1.9 ms, 60 pulses, %lu delayed for credit\n", sol_waits());
    n++;

    /* defence in depth: a run restarted every 50 ms (each restart's first
     * pulse 10 ms in) would hold the coil ~80 %; the credit carries across
     * runs and keeps the bound; back to back runs share one budget */
    reset_prod();
    for (int k = 0; k < 200; k++) {
        cmd("SOLRUN 500 100 1");
        run_ms(50);
    }
    feed("STOP\r\n");
    loop_pass();
    if (on_over || any_pin()) fail("sol restart", "on_over=%d", on_over);
    trace_bound("sol restart", &tr_sol, CTL_SOL_MAX_MS, CTL_SOL_DUTY_PCT);
    uint64_t on_sum = 0;
    for (int k = 0; k < tr_sol.n; k++) on_sum += tr_sol.off[k] - tr_sol.on[k];
    if (tr_sol.n < 10) fail("sol restart", "only %d pulses", tr_sol.n); /* the credit refills: runs still drive */
    printf("sol: 200 restarts 50 ms apart -> %d pulses, %.1f ms on in 10 s (bound held)\n", tr_sol.n, tms(on_sum));
    n++;

    /* SOLLIM: tighter only, strict numbers, busy, DEFAULT, boot */
    static const char *const bad[] = {"SOLLIM 101 20", "SOLLIM 100 21", "SOLLIM 0 10", "SOLLIM 10 0", "SOLLIM 50",
                                      "SOLLIM 50 10 1", "SOLLIM -5 10", "SOLLIM 4294967346 10", "SOLLIM 0x10 10",
                                      "SOLLIM default", "SOLLIM DEFAULT 1", "SOLLIM 50 10abc", "SOLLIM 99999999999999999999 5",
                                      "SOLLIM HALL"};
    reset_prod();
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) {
        log_buf[0] = 0;
        cmd(bad[i]);
        ctl_safety(&sf);
        if (!strstr(log_buf, "ERR;cmd=SOLLIM;reason=args;max_ms=100;duty_pct=20|") || sf.sol_max_ms != 100 ||
            sf.sol_duty_pct != 20 || strcmp(sf.sol_lim, "default"))
            fail("sollim args", "%s -> %s", bad[i], log_buf);
        n++;
    }
    log_buf[0] = 0;
    cmd("SOLLIM 100 20");
    EXPECT("SOLLIM;profile=custom;max_ms=100;duty_pct=20|");
    cmd("SOLLIM 50 10");
    EXPECT("SOLLIM;profile=custom;max_ms=50;duty_pct=10|");
    log_buf[0] = 0;
    cmd("SOLRUN 500 60 1");
    EXPECT("ERR;cmd=SOLRUN;reason=hold;max_ms=50;duty_pct=10|");
    cmd("SOLRUN 400 50 1");
    EXPECT("ERR;cmd=SOLRUN;reason=duty;max_ms=50;duty_pct=10|");
    memset(&tr_sol, 0, sizeof tr_sol);
    cmd("SOLRUN 500 50 40");
    EXPECT("RUN;");
    run_ms(30);
    log_buf[0] = 0;
    cmd("SOLLIM 20 5");
    cmd("SOLLIM DEFAULT");
    EXPECT("ERR;cmd=SOLLIM;reason=busy|ERR;cmd=SOLLIM;reason=busy|");
    run_to_end(1900);
    trace_bound("sollim custom", &tr_sol, 50, 10);
    ctl_safety(&sf);
    if (strcmp(sf.sol_lim, "custom") || sf.sol_max_ms != 50 || sf.sol_duty_pct != 10) fail("sollim", "changed while busy");
    log_buf[0] = 0;
    cmd("SOLLIM DEFAULT");
    EXPECT("SOLLIM;profile=default;max_ms=100;duty_pct=20|");
    cmd("SOLLIM 30 15");
    ctl_reset(); /* boot */
    ctl_safety(&sf);
    if (strcmp(sf.sol_lim, "default") || sf.sol_max_ms != 100 || sf.sol_duty_pct != 20) fail("sollim", "not reset at boot");
    n += 3;

    /* overflow: a 64-bit clock far from zero, an idle gap past the 2^40
     * clamp, the longest interval; UBSan watches the arithmetic */
    reset_prod();
    set_time((uint64_t)1 << 62);
    cmd("SOLRUN 500 100 5");
    run_to_end(100);
    set_time(now_t + ((uint64_t)1 << 41));
    loop_pass();
    cmd("SOLRUN 60000 100 2");
    run_to_end(5000);
    if (tr_sol.n != 7 || on_over || !strstr(log_buf, "DONE;count=2")) fail("sol overflow", "pulses %d %s", tr_sol.n, log_buf);
    trace_bound("sol overflow", &tr_sol, CTL_SOL_MAX_MS, CTL_SOL_DUTY_PCT);
    n++;

    /* EM OUT: a drive joins while its run lasts; a new one needs credit for a
     * whole 500 ms run; wait_ms is exact to the ms; a host repeating EMOUT
     * every 20 ms cannot hold the bridge on more than the bound */
    reset_prod();
    advance_ms(5000);
    log_buf[0] = 0;
    cmd("EMOUT FWD");
    for (int k = 0; k < 24; k++) {
        run_ms(20);
        cmd(k & 1 ? "EMOUT REV" : "EMOUT FWD");
    }
    if (strstr(log_buf, "ERR;") || !pin_em2) fail("em join", "%s", log_buf); /* last: REV */
    run_ms(100); /* the 500 ms guard ended it */
    if (pin_em1 || pin_em2) fail("em join", "still on");
    log_buf[0] = 0;
    cmd("EMOUT FWD");
    if (!strstr(log_buf, "ERR;cmd=EMOUT;reason=duty;wait_ms=") || !strstr(log_buf, ";duty_pct=20|") || pin_em1 || pin_em2)
        fail("em duty", "%s", log_buf);
    uint32_t w = wait_ms_of(log_buf);
    /* on at 0, cut at 500.02 ms, asked at about 580 ms: (500.02 - 0.2 x 580) / 0.2 = 1920.1 */
    if (w < 1915 || w > 1925) fail("em duty", "wait_ms=%u (about 1921 expected)", w);
    advance_ms(w - 1);
    log_buf[0] = 0;
    cmd("EMOUT FWD");
    if (!strstr(log_buf, "ERR;cmd=EMOUT;reason=duty;wait_ms=1;") || pin_em1) fail("em duty", "1 ms early: %s", log_buf);
    advance_ms(1);
    log_buf[0] = 0;
    cmd("EMOUT FWD");
    if (strcmp(log_buf, "EMOUT;state=FWD|") || !pin_em1) fail("em duty", "after wait_ms: %s", log_buf);
    /* OFF after 100 ms: charged what it was on, a new drive after (500 - 80) / 0.2 */
    run_ms(100);
    cmd("EMOUT OFF");
    log_buf[0] = 0;
    cmd("EMOUT FWD");
    w = wait_ms_of(log_buf);
    if (w < 399 || w > 402 || pin_em1) fail("em off", "wait_ms=%u %s", w, log_buf);
    cmd("EMOUT OFF"); /* OFF is never refused */
    if (strstr(log_buf, "ERR;cmd=EMOUT;reason=duty;wait_ms=0")) fail("em off", "%s", log_buf);
    /* the host keeps sending EMOUT FWD every 20 ms for 30 s */
    reset_prod();
    for (int k = 0; k < 1500; k++) {
        cmd(k % 7 == 3 ? "EMOUT REV" : "EMOUT FWD");
        run_ms(20);
    }
    if (on_over) fail("em repeat", "on past 500 ms");
    trace_bound("em repeat", &tr_em, CTL_EM_MAX_MS, CTL_EM_DUTY_PCT);
    uint64_t em_sum = 0; /* FWD <-> REV switches split a drive into segments */
    for (int k = 0; k < tr_em.n; k++) em_sum += tr_em.off[k] - tr_em.on[k];
    if (em_sum < ms_to_ticks(5000)) fail("em repeat", "only %.1f ms on: the credit should refill", tms(em_sum));
    printf("sol: EMOUT every 20 ms for 30 s -> coil on %.1f ms (bound 500.02 + 20 %% x 30 s)\n", tms(em_sum));
    n += 4;
    return n;
}

/* ------------------------------------------------------------ fuzz: timing arguments (0.11.5)
 * Random CLOSE / OPEN / PULSE / CLICKRUN / SOLRUN / EMRUN / STIM / CLOSERLIM /
 * HEARTBEAT lines with hostile numbers (signs, 20 digits, 2^32, 2^63, hex,
 * suffixes, leading zeros) mixed with valid ones, random time steps and
 * STOPs. ASan/UBSan catch overflow; the invariants: every closure <= the
 * active maximum, the duty bound, every RUN within its limits, solenoid on
 * <= 500 ms, all off after STOP. */
static const char *fuzz_num(char *b, int n)
{
    static const char *const hostile[] = {"0", "1", "-1", "+5", "4294967295", "4294967296", "18446744073709551615",
                                          "18446744073709551616", "99999999999999999999", "2147483648", "9223372036854775808",
                                          "00000000000000000001", "0001", "1e3", "0x10", "12abc", "60000", "60001", "498",
                                          "499", "500", "20", "21", "100000", "100001", ""};
    switch (rnd(4)) {
    case 0: return hostile[rnd(sizeof hostile / sizeof *hostile)];
    case 1: snprintf(b, (size_t)n, "%u", rnd(600)); return b;
    case 2: snprintf(b, (size_t)n, "%u", 1 + rnd(60000)); return b;
    default: {
        int len = 1 + (int)rnd(24);
        for (int i = 0; i < len && i < n - 1; i++) b[i] = (char)('0' + rnd(10));
        b[len < n - 1 ? len : n - 1] = 0;
        return b;
    }
    }
}

static int fuzz_cases(void)
{
    static const char *const cmds[] = {"CLOSE", "OPEN", "PULSE", "CLICKRUN", "SOLRUN", "EMRUN", "STIM RAND", "STIM AB",
                                       "CLOSERLIM", "HEARTBEAT", "STOP", "CLICKCH b1 gnd act", "CLOSERLIM HALL",
                                       "CLOSERLIM SWITCH", "EMOUT FWD", "EMOUT OFF", "SOLLIM", "SOLLIM DEFAULT",
                                       "EMOUT REV"};
    int n = 0;
    for (int it = 0; it < 300; it++) {
        reset_prod();
        cmd("CLICKCH b1 gnd act");
        for (int k = 0; k < 60; k++) {
            char line[CMDQ_LINE_MAX], a[4][32];
            const char *c = cmds[rnd(sizeof cmds / sizeof *cmds)];
            int na = (int)rnd(7);
            int len = snprintf(line, sizeof line, "%s", c);
            for (int i = 0; i < na && len < (int)sizeof line - 1; i++)
                len += snprintf(line + len, sizeof line - (size_t)len, " %s", fuzz_num(a[i & 3], sizeof a[0]));
            if (len >= (int)sizeof line - 1) continue; /* over-long lines are cmdq's (dropped) */
            log_buf[0] = 0;
            cmd(line);
            const char *r = strstr(log_buf, "RUN;");
            if (r && strstr(r, "actuator=")) {
                uint32_t iv = (uint32_t)atol(strstr(r, "interval_ms=") + 12), du = (uint32_t)atol(strstr(r, "duration_ms=") + 12);
                if (!iv || iv > CTL_MAX_INTERVAL_MS || !du || du >= iv || du > CTL_CLOSER_MAX_MS)
                    fail("fuzz", "accepted %s -> %s", line, r);
                /* solenoid (0.11.6): fixed plans within the default limit (or a tighter SOLLIM) */
                if (strstr(r, "actuator=solenoid") && strstr(r, "stim=fixed") &&
                    (du > CTL_SOL_MAX_MS || (uint64_t)du * 100u > (uint64_t)CTL_SOL_DUTY_PCT * iv))
                    fail("fuzz", "solenoid run over the limit: %s -> %s", line, r);
            }
            run_ms(1 + rnd(rnd(8) ? 50 : 900));
            if (closer_max_on > ms_to_ticks(CTL_CLOSER_MAX_MS) + ms_to_ticks(1) / 10u)
                fail("fuzz", "closure %.3f ms after %s", tms(closer_max_on), line);
            if (on_over) fail("fuzz", "output on past its limit after %s", line);
            n++;
        }
        feed("STOP\r\n");
        loop_pass();
        loop_pass();
        if (any_pin() || closer_state || ctl_run_active()) fail("fuzz", "outputs after STOP");
        trace_bound("fuzz solenoid", &tr_sol, CTL_SOL_MAX_MS, CTL_SOL_DUTY_PCT);
        trace_bound("fuzz em", &tr_em, CTL_EM_MAX_MS, CTL_EM_DUTY_PCT);
    }
    /* each line with a whole HALL session: bound by the HALL limits */
    for (int it = 0; it < 60; it++) {
        reset();
        cmd("CLOSERLIM HALL");
        cmd("CLICKCH b1 gnd act");
        for (int k = 0; k < 40; k++) {
            char line[CMDQ_LINE_MAX], a[3][32];
            static const char *const hc[] = {"PULSE", "CLOSE", "CLICKRUN", "STIM RAND", "OPEN"};
            const char *c = hc[rnd(5)];
            snprintf(line, sizeof line, "%s %s %s %s", c, fuzz_num(a[0], 32), fuzz_num(a[1], 32), fuzz_num(a[2], 32));
            if (strlen(line) >= CMDQ_LINE_MAX - 1) continue;
            if (!strcmp(c, "CLOSE") || !strcmp(c, "OPEN")) snprintf(line, sizeof line, "%s", c);
            cmd(line);
            run_ms(1 + rnd(400));
            if (closer_max_on > ms_to_ticks(CTL_HALL_MAX_MS) + ms_to_ticks(1) / 10u)
                fail("fuzz hall", "closure %.3f ms after %s", tms(closer_max_on), line);
            n++;
        }
        feed("STOP\r\n");
        loop_pass();
        duty_bound("fuzz hall", CTL_HALL_MAX_MS, CTL_HALL_DUTY_PCT);
    }
    printf("fuzz: %d hostile command lines, closer limits and duty held\n", n);
    return n;
}

/* the watchdog window against the slowest normal main-loop pass (iwdg.h) */
static int iwdg_cases(void)
{
    printf("iwdg: timeout %u..%u ms (LSI %u..%u Hz), pass budget %u ms\n", IWDG_MIN_TIMEOUT_MS, IWDG_MAX_TIMEOUT_MS,
           IWDG_LSI_MIN_HZ, IWDG_LSI_MAX_HZ, IWDG_PASS_BUDGET_MS);
    if (IWDG_MIN_TIMEOUT_MS < 900 || IWDG_MAX_TIMEOUT_MS > 1200) fail("iwdg", "window moved");
    return 1;
}

int main(int argc, char **argv)
{
    const char *g = argc > 1 ? argv[1] : "all";
    int all = !strcmp(g, "all"), n = 0;
    if (all || !strcmp(g, "legacy")) n += legacy();
    if (all || !strcmp(g, "astra")) n += astra();
    if (all || !strcmp(g, "sweep")) n += sweep();
    if (all || !strcmp(g, "guard")) n += guard_cases();
    if (all || !strcmp(g, "dut")) n += dut_cases();
    if (all || !strcmp(g, "drain")) n += drain_cases();
    if (all || !strcmp(g, "click")) n += click_cases();
    if (all || !strcmp(g, "state")) n += state_cases();
    if (all || !strcmp(g, "stim")) n += stim_cases();
    if (all || !strcmp(g, "closer")) n += closer_cases();
    if (all || !strcmp(g, "failsafe")) n += failsafe_cases();
    if (all || !strcmp(g, "sol")) n += sol_cases();
    if (all || !strcmp(g, "fuzz")) n += fuzz_cases();
    if (all || !strcmp(g, "iwdg")) n += iwdg_cases();
    printf("test_ctl: %d cases passed (%s)\n", n, g);
    return 0;
}
