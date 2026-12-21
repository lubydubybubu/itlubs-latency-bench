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
 *   ./test_ctl legacy|astra|sweep|guard|dut|drain|click|state|stim   one group */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cmdq.h"
#include "ctl.h"
#include "loop.h"
#include "timebase.h"

/* ------------------------------------------------------------ fake board */
static int pin_sol, pin_em1, pin_em2, pin_marker, closers_open_calls;
static uint64_t now_t;
static char log_buf[8192];
static int ack_fail; /* STOPPED writes to fail before one succeeds */
static int stopped_count, stopped_bad;

static int irq_off;            /* nesting-free PRIMASK model */
static const char *isr_bytes;  /* bytes the next "interrupt" delivers */
static int isr_mode, isr_point, isr_save_n, save_calls;
static int irq_pending;
enum { ISR_NONE, ISR_AT_POINT, ISR_IN_CRITICAL };

static void deliver(void)
{
    assert(!irq_off); /* the ISR never runs with interrupts disabled */
    const char *s = isr_bytes;
    isr_bytes = NULL;
    while (s && *s) cmdq_rx_byte((uint8_t)*s++);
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

static int any_pin(void) { return pin_sol || pin_em1 || pin_em2 || pin_marker; }

static void pin_set(int i, int v, uint64_t t)
{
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
static uint32_t rng_next = 0xc0ffee01u; /* port_rng_seed: what the "hardware RNG" returns next */
uint32_t port_rng_seed(int *hw)
{
    *hw = 1;
    return rng_next;
}
int closer_state;
uint64_t port_closer(int on)
{
    closer_state = on;
    return now_t;
}
uint64_t tb_now(void) { return now_t; }

static struct event evq[64];
static int ev_n;
void ev_push(const struct event *e)
{
    assert(ev_n < 64);
    evq[ev_n++] = *e;
}

static char last_write[600];
static unsigned last_write_n;
int port_write(const char *s, uint16_t n)
{
    char line[600];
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

static void loop_pass(void)
{
    save_calls = 0;
    ctl_commands();
    ctl_poll(now_t);
    pump_events();
    assert(!irq_off);
}

static void feed(const char *s)
{
    while (*s) cmdq_rx_byte((uint8_t)*s++);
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
    sol_off_write = 0;
}

static void drain(void)
{
    for (int i = 0; i < 16; i++) loop_pass();
}

static void advance_ms(uint32_t ms) { set_time(now_t + ms_to_ticks(ms)); }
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
                cmdq_rx_byte((uint8_t)BURST[i]);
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

    /* 5. STOP drives EM OUT off too, whatever the state flags say. */
    reset();
    feed("EMOUT FWD\r\n");
    loop_pass();
    assert(pin_em1 == 1 && pin_em2 == 0);
    run_until_solenoid_on();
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
        while (!done_count && now_t < ms_to_ticks(10000)) {
            loop_pass();
            set_time(now_t + 1 + rnd(gmax * (TB_HZ / 1000000u)));
        }
        if (!done_count || done_bad || any_pin()) fail(what, "done=%d bad=%d", done_count, done_bad);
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
    feed("SOLRUN 900 495 1\r\nEMOUT REV\r\n");
    loop_pass();
    loop_pass();
    guard_cut_at = 0; /* pulse cutoff lost */
    advance_ms(5000);
    if (any_pin() || max_on[P_EM2] != ms_to_ticks(CTL_MAX_ON_MS)) fail("guard max-on", "em on %.3f ms, still on=%d", tms(max_on[P_EM2]), pin_em2);
    n++;

    /* a held output does not re-arm max-on: SOL pulses while EM is held */
    reset();
    feed("EMOUT FWD\r\nSOLRUN 100 50 10\r\n");
    loop_pass();
    loop_pass();
    for (int i = 0; i < 2000; i++) {
        advance_ms(1);
        loop_pass();
    }
    if (max_on[P_EM1] > ms_to_ticks(CTL_MAX_ON_MS) || on_over) fail("guard no re-arm", "em on %.3f ms", tms(max_on[P_EM1]));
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
    advance_ms(300);
    loop_pass();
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
    n++;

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
    };
    char line[CTL_LINE_MAX + 1];
    int len = ctl_format_state(line, sizeof line, &st);
    if (len < 0 || len > CTL_LINE_MAX) {
        fprintf(stderr, "FAIL state: worst-case STATE is %d characters (max %d)\n", len, CTL_LINE_MAX);
        exit(1);
    }
    out("%s", line);
    static const char tail[] = ";rptlog_skipped=4294967295;tx_refused=4294967295\r\n";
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
    EXPECT(";stim=fixed;blk=0;iv_us=60000000;hold_us=498000;phase_us=0;dt_us=-1.000|");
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
    EXPECT("RUN;mode=click;"); /* legacy form unchanged */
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
    EXPECT(";stim=fixed;blk=0;iv_us=50000;hold_us=20000;phase_us=0;dt_us=-1.000|");
    EXPECT(";stim=fixed;blk=0;iv_us=50000;hold_us=20000;phase_us=0;dt_us=50000.000|");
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
    printf("test_ctl: %d cases passed (%s)\n", n, g);
    return 0;
}
