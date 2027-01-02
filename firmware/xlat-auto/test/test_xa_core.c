/*
 * Host tests for firmware/xlat-auto/src/xa_core.c (ASan + UBSan, see Makefile).
 *
 * Copyright (c) 2027 lubydubybubu
 * SPDX-License-Identifier: GPL-3.0-only
 *
 *   timer wrap          32-bit differences across 2^32, fixed-point microsecond printing
 *   jitter              unbiased uniform draws, delay range/mean, uniform SOF phase with jitter
 *                       vs a locked phase without it (the XLAT web-trigger schedule)
 *   reference edge      capture / EXTI / calibrated / bare output edge, window, report bound
 *   statistics          Welford mean and population SD, chi-square of the phase histogram
 *   HID                 button bit at any bit position, report ID byte
 *   DUT strings         product/manufacturer that repeat the serial
 *   direct drive        open drain only (released = Hi-Z, no push-pull path, opto refused),
 *                       host watchdog (silent host stops a run, never disabled),
 *                       D6 NC hold timing (break before make), PROBE verdicts
 *   manual presses      A0 reference of a hand press: bounce bursts, previous change, ring loss
 *   output              per-edge, miss, summary and self-test lines (golden file shared with the
 *                       web/benchmark-legacy parser test), commands, configuration
 */
#include "xa_core.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;

#define CHECK(cond) do { checks++; if (!(cond)) { failures++; \
    fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_STR(a, b) do { checks++; if (strcmp((a), (b)) != 0) { failures++; \
    fprintf(stderr, "%s:%d: got \"%s\"\n  want \"%s\"\n", __FILE__, __LINE__, (a), (b)); } } while (0)

/* ------------------------------------------------------------------------------------------ */

static void test_time(void)
{
    CHECK(xa_tdiff(5u, 0xFFFFFFF0u) == 21);
    CHECK(xa_tdiff(0xFFFFFFF0u, 5u) == -21);
    CHECK(xa_tdiff(100u, 100u) == 0);
    /* a 150 ms latency measured across the wrap */
    uint32_t t0 = 0xFFFFFFFFu - xa_us_to_ticks(50000);
    uint32_t t1 = t0 + xa_us_to_ticks(150000);
    CHECK(t1 < t0);
    CHECK(xa_tdiff(t1, t0) == (int32_t)xa_us_to_ticks(150000));

    char b[32];
    xa_fmt_us(b, sizeof(b), 123456);
    CHECK_STR(b, "1234.56");
    xa_fmt_us(b, sizeof(b), 5);
    CHECK_STR(b, "0.05");
    xa_fmt_us(b, sizeof(b), 0xFFFFFFFFu);
    CHECK_STR(b, "42949672.95");
    xa_fmt_us_signed(b, sizeof(b), -150);
    CHECK_STR(b, "-1.50");
    xa_fmt_us_signed(b, sizeof(b), (int32_t)0x80000000);
    CHECK_STR(b, "-21474836.48");
}

/* ------------------------------------------------------------------------------------------ */

static void test_rng(void)
{
    xa_rng_t r, r2;
    xa_rng_seed(&r, 0);
    CHECK(r.s != 0);
    xa_rng_seed(&r2, 0);
    CHECK(xa_rng_next(&r) == xa_rng_next(&r2));   /* deterministic for a seed */
    xa_rng_seed(&r2, 1);
    CHECK(xa_rng_next(&r) != xa_rng_next(&r2));

    CHECK(xa_rng_below(&r, 0) == 0);
    for (int i = 0; i < 1000; i++) {
        CHECK(xa_rng_below(&r, 1) == 0);
    }
    /* large bounds: rejection keeps the result in range */
    for (int i = 0; i < 100000; i++) {
        uint32_t v = xa_rng_below(&r, 0x80000001u);
        if (v >= 0x80000001u) {
            CHECK(0);
            break;
        }
    }
    /* uniformity: chi-square over 10 cells, 200000 draws (9 dof, p = 0.001 -> 27.88) */
    uint32_t cells[10] = {0};
    for (int i = 0; i < 200000; i++) {
        cells[xa_rng_below(&r, 10)]++;
    }
    double chi2 = 0;
    for (int i = 0; i < 10; i++) {
        double d = cells[i] - 20000.0;
        chi2 += d * d / 20000.0;
    }
    CHECK(chi2 < 27.88);
}

/* ------------------------------------------------------------------------------------------ */

static void test_config_and_delay(void)
{
    xa_config_t c;
    xa_config_default(&c);
    CHECK(c.trials == 1010 && c.hold_us == 40000 && c.gap_us == 60000 && c.jitter_us == 20000);
    CHECK(xa_config_set(&c, "jitter_us", "8000") == 0 && c.jitter_us == 8000);
    CHECK(xa_config_set(&c, "jitter_us", "-1") == -2 && c.jitter_us == 8000);
    CHECK(xa_config_set(&c, "jitter_us", "1000001") == -2);
    CHECK(xa_config_set(&c, "hold_us", "4999") == -2);
    CHECK(xa_config_set(&c, "trials", "99999999999") == -2);
    CHECK(xa_config_set(&c, "nope", "1") == -1);

    const char *bad;
    xa_config_t before = c;
    CHECK(xa_config_apply(&c, "hold_us=30000 gap_us=oops", &bad) == -2);
    CHECK(memcmp(&c, &before, sizeof(c)) == 0);                     /* all or nothing */
    CHECK(bad && strncmp(bad, "gap_us", 6) == 0);
    CHECK(xa_config_apply(&c, "  hold_us=30000   gap_us=50000 ", &bad) == 0);
    CHECK(c.hold_us == 30000 && c.gap_us == 50000);
    CHECK(xa_config_apply(&c, "hold_us", &bad) == -2);
    CHECK(xa_config_apply(&c, "averyveryverylongkey=1", &bad) == -1);

    char b[256];
    xa_config_default(&c);
    xa_fmt_config(b, sizeof(b), &c);
    CHECK_STR(b, "trials=1010;hold_us=40000;gap_us=60000;jitter_us=20000;timeout_us=200000;window_us=2000;drive_d11=1;sense_a0=1;sense_d12=1;out_mode=direct;nc_d6=0;nc_lead_us=200;host_timeout_ms=3000");

    /* delays: [base, base + jitter) in ticks, mean in the middle */
    xa_rng_t r;
    xa_rng_seed(&r, 42);
    uint64_t sum = 0;
    uint32_t lo = UINT32_MAX, hi = 0;
    const int n = 100000;
    for (int i = 0; i < n; i++) {
        uint32_t d = xa_next_delay_ticks(&c, &r, true);
        sum += d;
        lo = d < lo ? d : lo;
        hi = d > hi ? d : hi;
    }
    CHECK(lo >= xa_us_to_ticks(60000));
    CHECK(hi < xa_us_to_ticks(80000));
    double mean = (double)sum / n;
    CHECK(fabs(mean - xa_us_to_ticks(70000)) < xa_us_to_ticks(100));
    CHECK(xa_next_delay_ticks(&c, &r, false) >= xa_us_to_ticks(40000));
    c.jitter_us = 0;
    CHECK(xa_next_delay_ticks(&c, &r, true) == xa_us_to_ticks(60000));
}

/* ------------------------------------------------------------------------------------------ */

/*
 * Phase of the trigger edge inside the USB frame. The host's SOF comes from its own clock,
 * here 30 ppm off the trigger timer. With the XLAT web-trigger schedule (whole milliseconds of
 * the same crystal) the phase barely moves over a run; with U[0, jitter) in 10 ns ticks it is
 * uniform. The derived "time to the next poll" SD shows what the phase does to a polling-rate
 * estimate: ~period/sqrt(12) when uniform, near 0 when locked.
 */
typedef struct { uint32_t chi2_x100; double wait_sd_us; } phase_run_t;

static phase_run_t run_phase(bool jitter, uint32_t trials, uint32_t period_ticks)
{
    xa_config_t c;
    xa_config_default(&c);
    if (!jitter) {
        c.jitter_us = 0;
    }
    xa_rng_t r;
    xa_rng_seed(&r, 7);
    xa_hist_t h;
    xa_hist_reset(&h);
    const double drift = 1.0 + 30e-6;                  /* SOF clock vs timer */
    uint32_t t = 0xFFF00000u;                          /* start near the wrap on purpose */
    double sum = 0, sum2 = 0;
    for (uint32_t i = 0; i < trials; i++) {
        /* jitter off: the 1 ms RTOS tick schedule, i.e. whole ms of the timer clock */
        t += jitter ? xa_next_delay_ticks(&c, &r, true) + xa_next_delay_ticks(&c, &r, false)
                    : xa_us_to_ticks(150000);
        /* the last SOF before t on the drifting frame grid, as the ISR would stamp it */
        double frames = (double)(uint32_t)(t - 0xFFF00000u) / (period_ticks * drift);
        uint32_t sof = 0xFFF00000u + (uint32_t)(floor(frames) * period_ticks * drift);
        uint32_t ph = xa_phase(t, sof, period_ticks);
        xa_hist_add(&h, ph, period_ticks);
        double wait_us = (double)(period_ticks - ph) / XA_TICKS_PER_US;
        sum += wait_us;
        sum2 += wait_us * wait_us;
    }
    phase_run_t out;
    out.chi2_x100 = xa_hist_chi2_x100(&h);
    double m = sum / trials;
    out.wait_sd_us = sqrt(sum2 / trials - m * m);
    return out;
}

static void test_phase(void)
{
    CHECK(xa_phase(1000, 1000, 100000) == 0);
    CHECK(xa_phase(1050, 1000, 100000) == 50);
    CHECK(xa_phase(1000 + 250000, 1000, 100000) == 50000);
    CHECK(xa_phase(990, 1000, 100000) == 99990);           /* before the stamped SOF */
    CHECK(xa_phase(1000 - 100000, 1000, 100000) == 0);
    CHECK(xa_phase(5, 0xFFFFFFF0u, 100000) == 21);          /* across the wrap */
    CHECK(xa_phase(5, 1, 0) == 0);

    xa_hist_t h;
    xa_hist_reset(&h);
    CHECK(xa_hist_chi2_x100(&h) == 0);
    for (uint32_t i = 0; i < 80; i++) {
        xa_hist_add(&h, (i % 8) * 12500 + 3, 100000);
    }
    CHECK(xa_hist_chi2_x100(&h) == 0);
    xa_hist_reset(&h);
    for (uint32_t i = 0; i < 80; i++) {
        xa_hist_add(&h, 99999, 100000);
    }
    CHECK(h.bins[7] == 80);
    CHECK(xa_hist_chi2_x100(&h) == 56000);                  /* (8*6400 - 6400) / 80 = 560 */

    /* full-speed 1 ms frames and high-speed 125 us microframes */
    uint32_t periods[] = {100000, 12500};
    for (int p = 0; p < 2; p++) {
        phase_run_t good = run_phase(true, 1010, periods[p]);
        phase_run_t locked = run_phase(false, 100, periods[p]);
        double ideal_sd = periods[p] / XA_TICKS_PER_US / sqrt(12.0);
        CHECK(good.chi2_x100 <= XA_PHASE_CHI2_LIMIT_X100);
        CHECK(fabs(good.wait_sd_us - ideal_sd) < 0.1 * ideal_sd);
        if (p == 0) {
            /* 1 ms frames: 100 trials at 150 ms walk only ~450 us through the frame; 125 us
             * microframes are crossed several times by the same drift, so no check there */
            CHECK(locked.chi2_x100 > XA_PHASE_CHI2_LIMIT_X100);
            CHECK(locked.wait_sd_us < 0.5 * ideal_sd);
            printf("  phase, 1 ms frame: jitter chi2=%.2f sd=%.1f us (ideal %.1f) | locked 100 trials chi2=%.2f sd=%.1f us\n",
                   good.chi2_x100 / 100.0, good.wait_sd_us, ideal_sd, locked.chi2_x100 / 100.0, locked.wait_sd_us);
        }
    }
}

/* ------------------------------------------------------------------------------------------ */

static void test_ref(void)
{
    const uint32_t W = xa_us_to_ticks(2000);
    uint32_t oc = 1000000, rep = oc + xa_us_to_ticks(900);
    uint32_t caps[] = {oc - 50, oc + 700, oc + 300, rep + 10};
    uint32_t extis[] = {oc + 400};
    xa_ref_t r = xa_pick_ref(oc, rep, W, caps, 4, extis, 1, -1);
    CHECK(r.kind == XA_REF_CAP && r.t == oc + 300);          /* earliest in window, not before oc */

    uint32_t late[] = {oc + W + 1};
    r = xa_pick_ref(oc, oc + W * 2, W, late, 1, extis, 1, -1);
    CHECK(r.kind == XA_REF_EXTI && r.t == oc + 400);          /* beyond the window: fallback */

    uint32_t after_rep[] = {rep + 1};
    r = xa_pick_ref(oc, rep, W, after_rep, 1, NULL, 0, -1);
    CHECK(r.kind == XA_REF_OC && r.t == oc);                  /* after the report: not a cause */

    r = xa_pick_ref(oc, rep, W, NULL, 0, NULL, 0, 1234);
    CHECK(r.kind == XA_REF_OCCAL && r.t == oc + 1234);
    r = xa_pick_ref(oc, rep, W, NULL, 0, NULL, 0, 0);
    CHECK(r.kind == XA_REF_OCCAL && r.t == oc);

    /* across the wrap */
    uint32_t oc2 = 0xFFFFFF00u, rep2 = oc2 + 5000;
    uint32_t caps2[] = {oc2 + 0x200};                         /* = 0x100 after the wrap */
    r = xa_pick_ref(oc2, rep2, W, caps2, 1, NULL, 0, -1);
    CHECK(r.kind == XA_REF_CAP && r.t == 0x100u && xa_tdiff(rep2, r.t) == 5000 - 0x200);

    CHECK(strcmp(xa_ref_name(XA_REF_CAP), "cap") == 0 && strcmp(xa_ref_name(XA_REF_OC), "oc") == 0);
}

static void test_direct(void)
{
    xa_config_t c;
    xa_config_default(&c);
    /* the default can never push the switch line high: open drain, released = Hi-Z */
    CHECK(c.out_mode == XA_OUT_DIRECT);
    xa_pin_plan_t p = xa_pin_plan(c.out_mode);
    CHECK(p.open_drain && !p.pressed_pin_high && p.idle_hiz);
    /* there is no push-pull plan for any mode value */
    for (uint32_t m = 0; m < 4; m++) {
        p = xa_pin_plan(m);
        CHECK(p.open_drain && !p.pressed_pin_high && p.idle_hiz);
    }
    /* a zeroed config (static storage before the task starts) is the direct mode too */
    xa_config_t z;
    memset(&z, 0, sizeof(z));
    CHECK(xa_pin_plan(z.out_mode).open_drain);
    CHECK(XA_OUT_DIRECT == 0);

    /* the 1.2.0 push-pull opto drive is gone: refused, nothing changes */
    CHECK(xa_config_set(&c, "out_mode", "opto") == -2 && c.out_mode == XA_OUT_DIRECT);
    CHECK(strcmp(xa_out_name(c.out_mode), "direct") == 0);
    CHECK(xa_config_set(&c, "out_mode", "1") == -2 && c.out_mode == XA_OUT_DIRECT);
    CHECK(xa_config_set(&c, "out_mode", "") == -2);
    CHECK(xa_config_set(&c, "out_mode", "direct") == 0 && c.out_mode == XA_OUT_DIRECT);
    CHECK(xa_config_set(&c, "nc_d6", "1") == 0 && c.nc_d6 == 1);
    CHECK(xa_config_set(&c, "nc_d6", "2") == -2);
    CHECK(xa_config_set(&c, "nc_lead_us", "19") == -2 && xa_config_set(&c, "nc_lead_us", "1001") == -2);
    CHECK(xa_config_set(&c, "nc_lead_us", "500") == 0 && c.nc_lead_us == 500);
    const char *bad;
    xa_config_t before = c;
    CHECK(xa_config_apply(&c, "nc_d6=0 out_mode=opto", &bad) == -2);       /* all or nothing */
    CHECK(memcmp(&c, &before, sizeof(c)) == 0 && strncmp(bad, "out_mode", 8) == 0);
    CHECK(xa_config_apply(&c, "out_mode=opto confirm=1", &bad) != 0 && c.out_mode == XA_OUT_DIRECT);
    CHECK(xa_config_apply(&c, "out_mode=direct nc_d6=0", &bad) == 0 && c.out_mode == XA_OUT_DIRECT && !c.nc_d6);

    /* host watchdog: 3 s default, 1-60 s, cannot be turned off */
    xa_config_t d;
    xa_config_default(&d);
    CHECK(d.host_timeout_ms == 3000);
    CHECK(xa_config_set(&d, "host_timeout_ms", "0") == -2 && d.host_timeout_ms == 3000);
    CHECK(xa_config_set(&d, "host_timeout_ms", "999") == -2);
    CHECK(xa_config_set(&d, "host_timeout_ms", "60001") == -2);
    CHECK(xa_config_set(&d, "host_timeout_ms", "60000") == 0 && d.host_timeout_ms == 60000);
    CHECK(xa_config_apply(&d, "host_timeout_ms=1000", &bad) == 0 && d.host_timeout_ms == 1000);
    CHECK(!xa_host_lost(1000, 0, 3000));
    CHECK(!xa_host_lost(2999, 0, 3000));
    CHECK(xa_host_lost(3000, 0, 3000));
    CHECK(xa_host_lost(100000, 5000, 3000));
    /* across the 32-bit ms wrap (49.7 days) */
    CHECK(!xa_host_lost(500u, 0xFFFFFFFFu - 1000u, 3000));
    CHECK(xa_host_lost(2500u, 0xFFFFFFFFu - 1000u, 3000));
    /* the page's 1 s STATUS keeps it alive */
    uint32_t last = 0;
    bool lost = false;
    for (uint32_t t = 0; t < 600000; t += 10) {
        if (t % 1000 == 0) last = t;
        lost |= xa_host_lost(t, last, 3000);
    }
    CHECK(!lost);

    /* NC hold: let go before the NO press, taken again after the NO release (incl. the wrap) */
    uint32_t lead = xa_us_to_ticks(200), t = 1000000;
    CHECK(xa_tdiff(t, xa_nc_time(t, true, lead)) == (int32_t)lead);
    CHECK(xa_tdiff(xa_nc_time(t, false, lead), t) == (int32_t)lead);
    CHECK(xa_tdiff(5u, xa_nc_time(5u, true, lead)) == (int32_t)lead);
    /* the press is never scheduled closer than 2 ms and the lead is at most 1 ms: the NC
     * release time is always ahead of "now" when it is written */
    CHECK(xa_us_to_ticks(1000) < xa_us_to_ticks(2000));

    /* self test through an open-drain D5: the release rises through the A0 pull-up */
    xa_selftest_t st;
    memset(&st, 0, sizeof(st));
    st.n = 1;
    xa_stats_reset(&st.rise);
    xa_stats_reset(&st.fall);
    xa_stats_reset(&st.exti);
    xa_stats_add(&st.rise, 5);
    xa_stats_add(&st.fall, 300);                                 /* 3 us */
    CHECK(!xa_selftest_pass(&st, xa_us_to_ticks(2000)));         /* push-pull: too slow */
    st.open_drain = true;
    CHECK(xa_selftest_pass(&st, xa_us_to_ticks(2000)));
    xa_stats_add(&st.rise, 150);                                 /* the pulled-down edge is not */
    CHECK(!xa_selftest_pass(&st, xa_us_to_ticks(2000)));
    xa_stats_reset(&st.rise);
    xa_stats_add(&st.rise, 5);
    xa_stats_add(&st.fall, 501);
    CHECK(!xa_selftest_pass(&st, xa_us_to_ticks(2000)));
    char b[640];
    CHECK(xa_fmt_selftest(b, sizeof(b), &st, xa_us_to_ticks(2000)) > 0);
    CHECK(strncmp(b, "SELFTEST;path=direct;out=od;", 28) == 0);

    /* PROBE: read-only verdicts */
    xa_probe_t pr = {200, 200, 0, true, false};
    CHECK(xa_probe_verdict(&pr) == XA_PROBE_OK);
    CHECK(xa_fmt_probe(b, sizeof(b), &pr) > 0);
    CHECK_STR(b, "PROBE;samples=200;high=200;edges=0;weak=0;verdict=ok\r\n");
    pr.weak = true;                           /* still ok: an MCU pull-up is weak by nature */
    CHECK(xa_probe_verdict(&pr) == XA_PROBE_OK);
    pr.high = 0;
    pr.weak = false;
    CHECK(xa_probe_verdict(&pr) == XA_PROBE_LOW);
    pr.high = 120;                            /* a scanned matrix: the level keeps moving */
    CHECK(xa_probe_verdict(&pr) == XA_PROBE_ACTIVE);
    pr.high = 200;
    pr.edges = 3;                             /* edges with nobody touching it */
    CHECK(xa_probe_verdict(&pr) == XA_PROBE_ACTIVE);
    CHECK(xa_fmt_probe(b, sizeof(b), &pr) > 0 && strstr(b, "verdict=active") != NULL);
    pr.mouse = false;
    CHECK(xa_probe_verdict(&pr) == XA_PROBE_NO_MOUSE);
    CHECK(xa_fmt_probe(b, 10, &pr) == -1);
    CHECK(xa_parse_command("PROBE").kind == XA_CMD_PROBE);
    CHECK(xa_parse_command("PROBE 1").kind == XA_CMD_BAD);
}

static void test_manual(void)
{
    const uint32_t us = XA_TICKS_PER_US;
    const uint32_t Q = xa_us_to_ticks(10000), MAX = xa_us_to_ticks(200000);
    uint32_t ref = 0;

    /* press at T bounces for 1.5 ms; the report comes 1.2 ms after T: the first edge */
    uint32_t T = 50000000;
    uint32_t press[] = {T, T + 40 * us, T + 90 * us, T + 700 * us, T + 1500 * us};
    uint32_t rep = T + 1200 * us;
    CHECK(xa_manual_ref(press, 5, true, T - MAX, rep, Q, MAX, &ref) && ref == T);
    /* edges after the report are not causes; none before it: nothing */
    CHECK(!xa_manual_ref(press, 5, true, T - MAX, T - 1, Q, MAX, &ref));

    /* the release 120 ms later: the press bounce tail after the press report is a different
     * burst, so the release reference is its own first edge */
    uint32_t R = T + 120000 * us;
    uint32_t both[] = {T, T + 40 * us, T + 1500 * us, T + 2600 * us, R, R + 30 * us, R + 400 * us};
    CHECK(xa_manual_ref(both, 7, true, rep, R + 900 * us, Q, MAX, &ref) && ref == R);

    /* only the previous change bounds it: an old burst before it is ignored */
    CHECK(!xa_manual_ref(both, 3, true, rep + 2000 * us, R + 900 * us, Q, MAX, &ref));

    /* too old for the age limit (no edge within 200 ms before the report) */
    uint32_t old[] = {T};
    CHECK(!xa_manual_ref(old, 1, true, T - MAX, T + MAX + 1, Q, MAX, &ref));
    CHECK(xa_manual_ref(old, 1, true, T - MAX, T + MAX, Q, MAX, &ref) && ref == T);

    /* ring lost older edges and the burst reaches the oldest kept one: start unknown */
    CHECK(!xa_manual_ref(press, 5, false, T - MAX, rep, Q, MAX, &ref));
    /* ... but a quiet gap before the burst proves it complete */
    uint32_t gap[] = {T - 50000 * us, T, T + 40 * us};
    CHECK(xa_manual_ref(gap, 3, false, T - MAX, T + 900 * us, Q, MAX, &ref) && ref == T);

    /* a burst that started before the previous change cannot be split: no reference */
    uint32_t straddle[] = {T, T + 500 * us, T + 900 * us};
    CHECK(!xa_manual_ref(straddle, 3, true, T + 100 * us, T + 1000 * us, Q, MAX, &ref));

    /* across the counter wrap */
    uint32_t W0 = 0xFFFFFF00u;
    uint32_t wrap[] = {W0, W0 + 0x80, W0 + 0x200};
    CHECK(xa_manual_ref(wrap, 3, true, W0 - 10, W0 + 0x400, Q, MAX, &ref) && ref == W0);
    CHECK(!xa_manual_ref(NULL, 0, true, 0, 1, Q, MAX, &ref));
}

static void test_stats(void)
{
    xa_stats_t s;
    xa_stats_reset(&s);
    CHECK(xa_stats_mean(&s) == 0 && xa_stats_sd(&s) == 0);
    uint32_t v[] = {200, 400, 400, 400, 500, 500, 700, 900};  /* mean 500, population SD 200 */
    for (int i = 0; i < 8; i++) {
        xa_stats_add(&s, v[i]);
    }
    CHECK(s.n == 8 && s.min == 200 && s.max == 900);
    CHECK(xa_stats_mean(&s) == 500);
    CHECK(xa_stats_sd(&s) == 200);
    /* large values: 100000 samples near 20 ms stay exact enough */
    xa_stats_reset(&s);
    for (int i = 0; i < 100000; i++) {
        xa_stats_add(&s, 2000000u + (uint32_t)(i % 2) * 200u);
    }
    CHECK(xa_stats_mean(&s) == 2000100u);
    CHECK(xa_stats_sd(&s) == 100u);
}

static void test_report_bit(void)
{
    uint8_t rep[] = {0x02, 0x09, 0x00, 0x80};
    CHECK(xa_report_bit(rep, sizeof(rep), 0, false) == 0);    /* byte 0 bit 0 of 0x02 */
    CHECK(xa_report_bit(rep, sizeof(rep), 1, false) == 1);
    CHECK(xa_report_bit(rep, sizeof(rep), 0, true) == 1);     /* after the ID byte: 0x09 */
    CHECK(xa_report_bit(rep, sizeof(rep), 3, true) == 1);
    CHECK(xa_report_bit(rep, sizeof(rep), 1, true) == 0);
    CHECK(xa_report_bit(rep, sizeof(rep), 23, true) == 1);    /* 0x80 */
    CHECK(xa_report_bit(rep, sizeof(rep), 24, true) == -1);
    CHECK(xa_report_bit(rep, sizeof(rep), 31, false) == 1);
    CHECK(xa_report_bit(rep, sizeof(rep), 32, false) == -1);
}

static void test_serial_rule(void)
{
    CHECK(xa_text_repeats_serial("ABC123XYZ", "abc123xyz"));
    CHECK(xa_text_repeats_serial("  Mouse   SN 1234 ", "sn 1234"));
    CHECK(xa_text_repeats_serial("Mouse\x01SN1234", "SN1234"));
    CHECK(xa_text_repeats_serial("Gaming Mouse 0F3A99", "0f3a99"));
    CHECK(!xa_text_repeats_serial("Gaming Mouse", "0F3A99"));
    CHECK(!xa_text_repeats_serial("Mouse ABC", "ABC"));       /* 3 chars: containment ignored */
    CHECK(xa_text_repeats_serial("ABC", " abc "));             /* but equality counts */
    CHECK(!xa_text_repeats_serial("Mouse", ""));
    CHECK(!xa_text_repeats_serial("Mouse", "   \x7f"));       /* empty after normalization */
    CHECK(!xa_text_repeats_serial(NULL, "1234"));
}

static void test_commands(void)
{
    xa_cmd_t c = xa_parse_command("START");
    CHECK(c.kind == XA_CMD_START);
    CHECK(xa_parse_command("START 5").kind == XA_CMD_BAD);
    CHECK(xa_parse_command("STARTX").kind == XA_CMD_NONE);
    CHECK(xa_parse_command("STOP").kind == XA_CMD_STOP);
    c = xa_parse_command("RUN 250");
    CHECK(c.kind == XA_CMD_RUN && c.n == 250);
    CHECK(xa_parse_command("RUN").kind == XA_CMD_BAD);
    CHECK(xa_parse_command("RUN 0").kind == XA_CMD_BAD);
    CHECK(xa_parse_command("RUN 100001").kind == XA_CMD_BAD);
    c = xa_parse_command("SELFTEST");
    CHECK(c.kind == XA_CMD_SELFTEST && c.n == 0);
    c = xa_parse_command("SELFTEST 50");
    CHECK(c.kind == XA_CMD_SELFTEST && c.n == 50);
    c = xa_parse_command("SELFTEST OPTO 20");
    CHECK(c.kind == XA_CMD_SELFTEST_OPTO && c.n == 20);
    CHECK(xa_parse_command("SELFTEST x").kind == XA_CMD_BAD);
    CHECK(xa_parse_command("CAL CLEAR").kind == XA_CMD_CAL_CLEAR);
    CHECK(xa_parse_command("CAL").kind == XA_CMD_BAD);
    c = xa_parse_command("CFG jitter_us=8000");
    CHECK(c.kind == XA_CMD_CFG && strcmp(c.args, "jitter_us=8000") == 0);
    c = xa_parse_command("CFG");
    CHECK(c.kind == XA_CMD_CFG && c.args[0] == '\0');
    CHECK(xa_parse_command("AUTO").kind == XA_CMD_AUTO);
    /* legacy commands pass through */
    CHECK(xa_parse_command("STATUS").kind == XA_CMD_NONE);
    CHECK(xa_parse_command("EDGE BOTH").kind == XA_CMD_NONE);
    CHECK(xa_parse_command("CLEAR").kind == XA_CMD_NONE);
}

/* ------------------------------------------------------------------------------------------ */

static FILE *golden;

static void emit(const char *line)
{
    if (golden) {
        fputs(line, golden);
    }
}

static void test_lines(void)
{
    char b[640];
    xa_poll_t p = {998, 1002, 1000, 128};
    xa_edge_line_t e = {0};
    e.press = true;
    e.trial = 1;
    e.count = 1;
    e.latency_ticks = 123456;      /* 1234.56 us -> 1235 */
    e.avg_ticks = 123456;
    e.sd_ticks = 0;
    e.phase_valid = true;
    e.phase_ticks = 43210;
    e.ref = XA_REF_CAP;
    CHECK(xa_fmt_edge_line(b, sizeof(b), &e, &p) > 0);
    CHECK_STR(b, "press;1;1235;1235;0;998;1002;1000;128;trial=1;lat_us=1234.56;phase_us=432.10;ref=cap\r\n");
    emit(b);

    e.press = false;
    e.latency_ticks = 98765;
    e.avg_ticks = 98765;
    e.phase_valid = false;
    e.ref = XA_REF_OCCAL;
    CHECK(xa_fmt_edge_line(b, sizeof(b), &e, &p) > 0);
    CHECK_STR(b, "release;1;988;988;0;998;1002;1000;128;trial=1;lat_us=987.65;phase_us=na;ref=occal\r\n");
    emit(b);

    e.press = true;
    e.trial = 2;
    e.count = 2;
    e.latency_ticks = 80044;
    e.avg_ticks = 101750;
    e.sd_ticks = 21706;
    e.phase_valid = true;
    e.phase_ticks = 99999;
    e.ref = XA_REF_EXTI;
    CHECK(xa_fmt_edge_line(b, sizeof(b), &e, &p) > 0);
    CHECK_STR(b, "press;2;800;1018;217;998;1002;1000;128;trial=2;lat_us=800.44;phase_us=999.99;ref=exti\r\n");
    emit(b);

    CHECK(xa_fmt_miss_line(b, sizeof(b), 2, false, XA_MISS_TIMEOUT) > 0);
    CHECK_STR(b, "miss;trial=2;edge=release;reason=timeout\r\n");
    emit(b);

    /* too small a buffer is reported, not truncated silently */
    CHECK(xa_fmt_edge_line(b, 20, &e, &p) == -1);

    xa_summary_t s;
    memset(&s, 0, sizeof(s));
    s.trials_done = 2;
    xa_stats_add(&s.press, 123456);
    xa_stats_add(&s.press, 80044);
    xa_stats_add(&s.release, 98765);
    s.miss = 1;
    s.ref_count[XA_REF_CAP] = 1;
    s.ref_count[XA_REF_EXTI] = 1;
    s.ref_count[XA_REF_OCCAL] = 1;
    s.frame_ticks = 100000;
    s.jitter_us = 20000;
    s.poll_interval_us = 1002;
    xa_hist_add(&s.phase, 43210, 100000);
    xa_hist_add(&s.phase, 99999, 100000);
    CHECK(xa_fmt_summary(b, sizeof(b), &s) > 0);
    CHECK_STR(b, "SUMMARY;trials=2;press_n=2;press_avg_us=1017.50;press_sd_us=217.06;press_min_us=800.44;press_max_us=1234.56;"
                 "release_n=1;release_avg_us=987.65;release_sd_us=0.00;release_min_us=987.65;release_max_us=987.65;"
                 "miss=1;ref_cap=1;ref_exti=1;ref_occal=1;ref_oc=0;frame_us=1000.00;phase_n=2;phase_chi2=6.00;phase_ok=na;warn=none\r\n");
    emit(b);
    s.jitter_us = 500;
    CHECK(xa_fmt_summary(b, sizeof(b), &s) > 0);
    CHECK(strstr(b, "warn=jitter_below_poll_interval") != NULL);
    s.jitter_us = 20000;
    s.ref_count[XA_REF_OC] = 3;
    CHECK(xa_fmt_summary(b, sizeof(b), &s) > 0);
    CHECK(strstr(b, "warn=ref_oc_includes_opto_delay") != NULL);

    xa_selftest_t t;
    memset(&t, 0, sizeof(t));
    t.n = 2;
    xa_stats_add(&t.rise, 3);
    xa_stats_add(&t.rise, 3);
    xa_stats_add(&t.fall, 2);
    xa_stats_add(&t.fall, 4);
    CHECK(xa_selftest_pass(&t, xa_us_to_ticks(2000)));
    CHECK(xa_fmt_selftest(b, sizeof(b), &t, xa_us_to_ticks(2000)) > 0);
    CHECK_STR(b, "SELFTEST;path=direct;out=pp;n=2;lost=0;rise_n=2;rise_avg_us=0.03;rise_sd_us=0.00;rise_min_us=0.03;rise_max_us=0.03;"
                 "fall_n=2;fall_avg_us=0.03;fall_sd_us=0.01;fall_min_us=0.02;fall_max_us=0.04;exti_n=0;res_ns=10;result=PASS\r\n");
    emit(b);
    xa_stats_add(&t.fall, 250);          /* 2.5 us on a direct jumper: something is wrong */
    CHECK(!xa_selftest_pass(&t, xa_us_to_ticks(2000)));
    t.opto = true;                       /* through an optocoupler that is fine */
    CHECK(xa_selftest_pass(&t, xa_us_to_ticks(2000)));
    t.lost = 1;
    CHECK(!xa_selftest_pass(&t, xa_us_to_ticks(2000)));
}

int main(int argc, char **argv)
{
    const uint8_t items[] = {0x05, 9, 0x0b, 1, 0, 9, 0};
    CHECK(xa_descriptor_complete(items, sizeof(items)));
    for (size_t n = 3; n < sizeof(items); ++n)
        CHECK(!xa_descriptor_complete(items, n));
    CHECK(!xa_descriptor_complete(items, 1));
    CHECK(!xa_descriptor_complete((uint8_t[]){0xfe, 0, 0}, 3));
    if (argc > 1) {
        golden = fopen(argv[1], "wb");
        if (!golden) {
            perror(argv[1]);
            return 2;
        }
    }
    test_time();
    test_rng();
    test_config_and_delay();
    test_phase();
    test_ref();
    test_direct();
    test_manual();
    test_stats();
    test_report_bit();
    test_serial_rule();
    test_commands();
    test_lines();
    if (golden) {
        fclose(golden);
    }
    printf("xa_core: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
