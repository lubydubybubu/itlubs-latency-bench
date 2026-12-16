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
 *   ./test_ctl legacy|astra|sweep|guard|dut|drain   one group */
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

void port_sol(int on) { pin_set(P_SOL, on, now_t); }
void port_em(int in1, int in2) { pin_set(P_EM1, in1, now_t), pin_set(P_EM2, in2, now_t); }
void port_marker(int on) { pin_set(P_MARKER, on, now_t); }
void port_stop_board(void) { closers_open_calls++; }
int dut_ready = 1;
int port_dut_ready(void) { return dut_ready; }
int closer_state[4];
uint64_t port_closer(int ch, int on)
{
    closer_state[ch] = on;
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

int port_write(const char *s, uint16_t n)
{
    char line[200];
    assert(n < sizeof line);
    memcpy(line, s, n);
    line[n] = 0;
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
    assert(strstr(log_buf, "RES;1,1500,0;motion_us=10000.000;total_us=11500.000;drive=sense;drive_us=1.000|"));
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
    feed("CLICKRUN 1 100 40 2 b1\r\n");
    loop_pass();
    EXPECT("RUN;mode=click;actuator=closer;ch=1;interval_ms=100;duration_ms=40;count=2;target=b1;onset=sense;capture=board-host|");
    advance_ms(10);
    loop_pass();
    if (closer_state[0] != 1) fail("dut click", "closer not on");
    uint64_t t_on = now_t;
    edge(EV_SENSE, 1, 1, t_on + 1 * US);   /* another channel: ignored */
    edge(EV_SENSE, 0, 1, t_on + 2 * US);   /* switch node closes */
    report(t_on + 100 * US, 0, -1, 1, 0);  /* motion only, button up */
    report(t_on + 702 * US, 1, -1, 0, 0);  /* button 1 down */
    EXPECT("RES;1,700,0;edge=press;onset=sense;onset_us=2.000;total_us=702.000;target=b1|");
    advance_ms(40);
    loop_pass();
    if (closer_state[0] != 0) fail("dut click", "closer not off");
    uint64_t t_off = now_t;
    edge(EV_SENSE, 0, 0, t_off + 3 * US);
    report(t_off + 253 * US, 0, -1, 0, 0);
    EXPECT("RES;1,250,0;edge=release;onset=sense;onset_us=3.000;total_us=253.000;target=b1|");
    /* cycle 2: no SENSE edge on press (flag 1); release window: the button
     * was never reported down, so it is already up at the onset (flag 5) */
    advance_ms(60);
    loop_pass();
    report(now_t + 500 * US, 0, -1, 1, 0);
    advance_ms(40);
    loop_pass();
    EXPECT("RES;2,0,1;edge=press;onset=sense;onset_us=-1.000;total_us=-1.000;target=b1|");
    edge(EV_SENSE, 0, 0, now_t + 3 * US);
    advance_ms(60);
    loop_pass();
    EXPECT("RES;2,0,5;edge=release;");
    EXPECT("DONE;count=2;capture=board-host|");
    if (ctl_run_active()) fail("dut click", "run still active");
    n++;

    /* key run on closer 3, onset = command (matrix keyboards), key usage 4 */
    reset();
    log_buf[0] = 0;
    feed("CLICKRUN 3 50 20 1 k0x04 act\r\n");
    loop_pass();
    EXPECT("RUN;mode=key;actuator=closer;ch=3;interval_ms=50;duration_ms=20;count=1;target=k4;onset=act;");
    advance_ms(10);
    loop_pass();
    t_on = now_t;
    report(t_on + 400 * US, 0, 5, 0, 0);   /* another key */
    report(t_on + 1000 * US, 0, 4, 0, 0);
    EXPECT("RES;1,1000,0;edge=press;onset=act;onset_us=0.000;total_us=1000.000;target=k4|");
    advance_ms(20);
    loop_pass();
    t_off = now_t;
    /* release: no report within the window -> flag 2 (timeout) */
    advance_ms(30);
    loop_pass();
    EXPECT("RES;1,0,2;edge=release;onset=act;onset_us=0.000;total_us=-1.000;target=k4|");
    n++;

    /* press report lost (gap) between onset and the match: flag 4 */
    reset();
    log_buf[0] = 0;
    feed("CLICKRUN 2 100 40 1 b2\r\n");
    loop_pass();
    advance_ms(10);
    loop_pass();
    t_on = now_t;
    edge(EV_SENSE, 1, 1, t_on + 2 * US);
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
    EXPECT("RES;1,0,3;motion_us=10000.000;total_us=-1.000;drive=cmd;drive_us=-1.000|");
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
    EXPECT("RES;1,1000,0;motion_us=10000.000;total_us=11000.000;drive=cmd;drive_us=-1.000|");
    n++;

    /* arguments */
    const char *bad[] = {"CLICKRUN 5 100 40 1 b1", "CLICKRUN 1 100 100 1 b1", "CLICKRUN 1 100 40 0 b1",
                         "CLICKRUN 1 100 40 1 b33", "CLICKRUN 1 100 40 1 k2", "CLICKRUN 1 100 40 1 x1",
                         "CLICKRUN 1 100 40 1 b1 foo", "CLICKRUN 1 70000 40 1 b1", "CLICKRUN"};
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

    /* STOP in the middle of a press window: run ends, closers opened, STOPPED */
    reset();
    log_buf[0] = 0;
    feed("CLICKRUN 1 100 40 5 b1\r\n");
    loop_pass();
    advance_ms(10);
    loop_pass();
    if (closer_state[0] != 1) fail("dut stop", "closer not on");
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
        feed("CLICKRUN 1 100 40 1 b1\r\n");
        main_pass();
        advance_ms(10);
        main_pass();
        if (closer_state[0] != 1) fail("drain", "closer not on");
        uint64_t t_on = now_t;
        q_edge(EV_SENSE, 0, 1, t_on + 2 * US);
        for (int i = 0; i < burst; i++) q_report(t_on + (10 + (uint64_t)i) * US, 0, 1);
        q_report(t_on + 30000 * US, 1, 0); /* button 1 down, 10 ms before the window ends */
        q_edge(EV_SENSE, 0, 0, t_on + 40000 * US + 3 * US); /* release edge: after the press window */
        advance_ms(40); /* main loop late: the press window's end is due */
        main_pass();
        EXPECT("RES;1,29998,0;edge=press;onset=sense;onset_us=2.000;total_us=30000.000;target=b1|");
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
    printf("test_ctl: %d cases passed (%s)\n", n, g);
    return 0;
}
