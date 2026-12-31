/* Command dispatch, STOP, the sensor-jig solenoid run and the click/key run. No HAL here: see
 * ctl.h. The host test (test/test_ctl.c) links this file unchanged. */
#include "ctl.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cmdq.h"
#include "match.h"
#include "slide.h"
#include "stim.h"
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
                    "usbh_isr_mean_cyc=%lu;rpt_max_cyc=%lu;rptlog_skipped=%lu;tx_refused=%lu"
                    ";closer_lim=%s;closer_max_ms=%lu;closer_duty_pct=%lu;closer_waits=%lu;hb_ms=%lu;failsafes=%lu;"
                    "failsafe=%s;reset=%s;sol_lim=%s;sol_max_ms=%lu;sol_duty_pct=%lu;sol_waits=%lu",
                    s->fw, s->tb_hz, s->ctl, s->run, s->drops, s->guard_latched, s->guard_crit_cyc, s->dut, s->vid,
                    s->pid, s->speed, s->binterval, s->period_us, s->lost, s->resync, s->hb, s->report_period_us,
                    s->pid_odd, s->q_max, s->isr_max_cyc, s->isr_mean_cyc, s->rpt_max_cyc, s->rptlog_skipped, s->tx_refused,
                    s->closer_lim ? s->closer_lim : "switch", s->closer_max_ms, s->closer_duty_pct, s->closer_waits,
                    s->hb_ms, s->failsafes, s->failsafe ? s->failsafe : "none", s->reset ? s->reset : "other",
                    s->sol_lim ? s->sol_lim : "default", s->sol_max_ms, s->sol_duty_pct, s->sol_waits);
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
    struct slide sl; /* slide-start contact onset (slide.h, board v1.1 J21) */
    uint32_t sl_drops; /* event-queue drops when the window opened: a lost SLIDE edge = ambiguous */
    /* click/key: closer state and phase of the current cycle */
    int closer_on, phase, onset_act;
    uint64_t t_act;
    /* stimulus timing (stim.h): this cycle's plan, previous actuator-on */
    struct stim st;
    struct stim_cycle cyc;
    uint64_t t_on_prev, dt;
    int have_dt, seed_hw;
    /* measured idle gap before this window's actuator edge (0.11.8, RES gap_us): the previous
     * actuator command edge (off, or the press close for a release window) to this one */
    uint64_t t_off_last, idle_gap;
    int have_gap;
    int planned, duty_wait; /* click: this cycle is planned and waits for closer credit */
} run;

/* STIM armed for the next CLICKRUN / SOLRUN (one-shot: used and cleared by
 * that run, cleared by STOP). Default: the legacy fixed pattern. */
static struct stim_cfg stim_armed;

/* Click/key configuration (CLICKCH), kept across runs. */
static struct click_cfg cfg;

/* last DUT state seen (all reports, run or not): the condition at window open */
static struct hid_state dut_last;
static struct slide_line sline; /* SLIDE line between windows (home evidence, slide.h) */

static uint64_t us_to_ticks(uint32_t us) { return (uint64_t)us * (TB_HZ / 1000000u); }

/* ------------------------------------------------------------ closer limiter (ctl.h)
 * credit is on-time in ticks x 100, signed: it refills at duty_pct per
 * elapsed tick and is charged 100 per tick of physical on-time: from the
 * close timestamp to the open timestamp, or to the guard cutoff (cut_at) if
 * that comes first. Nothing saturates it at zero: a closure that stayed on
 * longer than commanded (a late poll) is paid in full, as debt if need be.
 * It holds at most one worst-case maximum closure (cl_cap). A closure of
 * `hold` may start only when credit >= its worst-case physical on-time
 * (cl_worst: hold + guard margin + cutoff slack) x 100, so the credit never
 * goes below zero from an admitted closure and over any window W the
 * physical on-time is <= cl_worst(max) + duty x W. */
enum { CL_SWITCH, CL_HALL, CL_CUSTOM };
static const char *const cl_name[] = {"switch", "hall", "custom"};
static struct {
    uint8_t prof;
    uint32_t max_ms, duty;     /* active limits */
    int64_t credit;            /* as of t; negative = debt */
    uint64_t t;
    int on;                    /* closer closed (pin commanded) */
    uint64_t cut_at;           /* this closure physically ends by then at the latest (guard cutoff + slack) */
    uint32_t trips0;           /* guard trips when it closed (a trip while closed: FAILSAFE, safety_poll) */
    int tripped;               /* a closure ended with a guard trip since it closed */
    uint64_t release_at;       /* manual CLOSE / PULSE: open at this time, 0 = none */
    uint32_t waits;            /* run closures delayed for credit (STATE closer_waits) */
} cl;

/* the closure ctl.c commands: never more than the per-closure maximum */
static uint64_t cl_hold(uint64_t hold)
{
    uint64_t lim = ms_to_ticks(cl.max_ms);
    return hold < lim ? hold : lim;
}

/* worst-case physical on-time of a closure commanded for hold ticks: the
 * guard cutoff armed for it (guard_us) plus the cutoff slack */
static uint64_t cl_worst(uint64_t hold)
{
    return us_to_ticks(guard_us(cl_hold(hold))) + us_to_ticks(CTL_CLOSER_CUT_SLACK_US);
}

static int64_t cl_cap(void) { return (int64_t)cl_worst(ms_to_ticks(cl.max_ms)) * 100; }

static void cl_update(uint64_t now)
{
    if (now <= cl.t) return;
    uint64_t dt = now - cl.t, on = 0;
    if (cl.on && cl.cut_at > cl.t) on = (now < cl.cut_at ? now : cl.cut_at) - cl.t;
    cl.t = now;
    if (dt > ((uint64_t)1 << 40)) dt = (uint64_t)1 << 40; /* ~1.5 h: far beyond any refill, no overflow */
    if (on > dt) on = dt;
    int64_t c = cl.credit + (int64_t)(dt * cl.duty) - (int64_t)(on * 100u);
    cl.credit = c > cl_cap() ? cl_cap() : c;
}

/* credit covers the worst case of a closure of hold ticks now */
static int cl_ok(uint64_t now, uint64_t hold)
{
    cl_update(now);
    return cl.credit >= (int64_t)cl_worst(hold) * 100;
}

/* ms until a closure of hold ticks would be allowed (rounded up) */
static uint32_t cl_wait_ms(uint64_t hold)
{
    int64_t need = (int64_t)cl_worst(hold) * 100, per_ms = (int64_t)(ms_to_ticks(1) * cl.duty);
    return cl.credit >= need ? 0 : (uint32_t)((need - cl.credit + per_ms - 1) / per_ms);
}

static void cl_set_limits(uint8_t prof, uint32_t max_ms, uint32_t duty)
{
    cl_update(tb_now());
    cl.prof = prof, cl.max_ms = max_ms, cl.duty = duty;
    if (cl.credit > cl_cap()) cl.credit = cl_cap();
}

static void cl_reset(void)
{
    memset(&cl, 0, sizeof(cl));
    cl.prof = CL_SWITCH, cl.max_ms = CTL_CLOSER_MAX_MS, cl.duty = CTL_CLOSER_DUTY_PCT;
    cl.t = tb_now();
    cl.credit = cl_cap(); /* boot: a full closure is allowed */
    cl.trips0 = port_guard_trips();
}

/* The only closer write in ctl.c: pin, timestamp, credit. A close arms the
 * guard pulse cutoff (hold + margin, the per-closure maximum at most) first:
 * that is the physical end of the closure whatever the main loop does. */
static uint64_t closer_set(int on, uint64_t hold)
{
    if (on) port_guard_pulse(guard_us(cl_hold(hold)));
    uint64_t t = port_closer(on);
    cl_update(t); /* the time up to t at the old state */
    if (on) {
        uint64_t cut = t + cl_worst(hold);
        if (!cl.on || cut < cl.cut_at) cl.cut_at = cut; /* the cutoff only ever moves earlier */
        if (!cl.on) cl.trips0 = port_guard_trips();
    } else if (cl.on && port_guard_trips() != cl.trips0) {
        cl.tripped = 1; /* the guard ended (or cut into) this closure */
    }
    cl.on = on;
    if (!on) cl.release_at = 0;
    return t;
}

/* ------------------------------------------------------------ solenoid / EM OUT limiter (ctl.h, 0.11.6)
 * The closer limiter's rules for one more output each: credit in ticks x 100,
 * signed, refilled at duty per elapsed tick, charged 100 per tick of physical
 * on-time (from the on timestamp to the off timestamp or the worst-case end
 * cut_at, whichever is first), capped at one worst-case pulse. A drive of
 * `hold` starts only when credit >= its worst-case physical on-time
 * (guard cutoff hold + margin, + cutoff slack), so over any window W the
 * output is on at most dl_worst(max) + duty x W. */
struct dlim {
    uint32_t max_ms, duty;     /* active limits: commanded per-drive maximum, rolling duty % */
    int64_t credit;            /* as of t; negative = debt */
    uint64_t t;
    int on;
    uint64_t cut_at;           /* the current drive physically ends by then at the latest */
    uint32_t trips0;           /* guard trips when it went on */
    uint32_t waits;            /* drives delayed for credit */
    uint8_t custom;            /* SOLLIM <max_ms> <duty_pct> */
};
static struct dlim sl, em;

static uint64_t dl_hold(const struct dlim *l, uint64_t hold)
{
    uint64_t lim = ms_to_ticks(l->max_ms);
    return hold < lim ? hold : lim;
}

static uint64_t dl_worst(const struct dlim *l, uint64_t hold)
{
    return us_to_ticks(guard_us(dl_hold(l, hold))) + us_to_ticks(CTL_CUT_SLACK_US);
}

static int64_t dl_cap(const struct dlim *l) { return (int64_t)dl_worst(l, ms_to_ticks(l->max_ms)) * 100; }

static void dl_update(struct dlim *l, uint64_t now)
{
    if (now <= l->t) return;
    uint64_t dt = now - l->t, on = 0;
    if (l->on && l->cut_at > l->t) on = (now < l->cut_at ? now : l->cut_at) - l->t;
    l->t = now;
    if (dt > ((uint64_t)1 << 40)) dt = (uint64_t)1 << 40; /* ~1.5 h: far beyond any refill, no overflow */
    if (on > dt) on = dt;
    int64_t c = l->credit + (int64_t)(dt * l->duty) - (int64_t)(on * 100u);
    l->credit = c > dl_cap(l) ? dl_cap(l) : c;
}

static int dl_ok(struct dlim *l, uint64_t now, uint64_t hold)
{
    dl_update(l, now);
    return l->credit >= (int64_t)dl_worst(l, hold) * 100;
}

static uint32_t dl_wait_ms(const struct dlim *l, uint64_t hold)
{
    int64_t need = (int64_t)dl_worst(l, hold) * 100, per_ms = (int64_t)(ms_to_ticks(1) * l->duty);
    return l->credit >= need ? 0 : (uint32_t)((need - l->credit + per_ms - 1) / per_ms);
}

/* the output went on at t for a drive of hold ticks (cutoff armed for it) */
static void dl_on(struct dlim *l, uint64_t t, uint64_t hold)
{
    dl_update(l, t);
    uint64_t cut = t + dl_worst(l, hold);
    if (!l->on || cut < l->cut_at) l->cut_at = cut;
    if (!l->on) l->trips0 = port_guard_trips();
    l->on = 1;
}

static void dl_off(struct dlim *l, uint64_t t)
{
    dl_update(l, t);
    l->on = 0;
}

static void dl_set(struct dlim *l, uint32_t max_ms, uint32_t duty)
{
    dl_update(l, tb_now());
    l->max_ms = max_ms, l->duty = duty;
    if (l->credit > dl_cap(l)) l->credit = dl_cap(l);
}

static void dl_reset(struct dlim *l, uint32_t max_ms, uint32_t duty)
{
    memset(l, 0, sizeof(*l));
    l->max_ms = max_ms, l->duty = duty;
    l->t = tb_now();
    l->credit = dl_cap(l); /* boot: one full drive is allowed */
}

#if defined(CTL_TEST_HOOKS) || defined(CTL_TEST_LIMITS)
void ctl_test_limits(uint32_t sol_max_ms, uint32_t sol_duty_pct, uint32_t em_duty_pct)
{
    dl_reset(&sl, sol_max_ms, sol_duty_pct);
    dl_reset(&em, CTL_EM_MAX_MS, em_duty_pct);
    sl.custom = 1;
}
#endif

static void sol_drive(int on)
{
    struct event e = {0};
    e.kind = EV_SOL;
    e.ch = (uint8_t)(run.index > 255 ? 255 : run.index);
    e.level = (uint8_t)on;
    uint32_t s = port_irq_save();
    /* On: timestamped before the pin goes high (the on time is never
     * under-counted). Off: timestamped after the pins went low, so whatever
     * the writes take never counts towards the off gap that follows. */
    if (on) e.t = tb_now();
    /* Hardware cutoff armed before the pin goes high: it forces every
     * actuator off duration + margin later whatever the main loop does. */
    if (on) port_guard_pulse(guard_us(run.duration));
    port_sol(on);
    port_marker(on);
    if (!on) e.t = tb_now();
    port_irq_restore(s);
    if (on) dl_on(&sl, e.t, run.duration); /* charged from before the pin went high */
    else dl_off(&sl, e.t);                  /* to after it went low */
    if (!on) run.t_off_last = e.t;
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
    uint64_t t = tb_now();
    if (sl.on) dl_off(&sl, t);
    if (em.on) dl_off(&em, t);
    if (run.sol_on) {
        struct event e = {0};
        e.kind = EV_SOL;
        e.ch = (uint8_t)(run.index > 255 ? 255 : run.index);
        e.t = t;
        ev_push(&e);
    }
    run.sol_on = 0;
}

/* EM OUT still driven: its run is over once the cutoff time has passed or
 * a guard trip forced every output off since it went on (then it is
 * closed in the duty accounting here). */
static int em_driven(uint64_t now)
{
    if (em.on && (now >= em.cut_at || port_guard_trips() != em.trips0)) dl_off(&em, now);
    return em.on;
}

static uint64_t t_drive(void) { return run.have_sense ? run.t_sense : run.t_cmd; }

/* Plan the next cycle (stim.h) before its actuator goes on: hold, and the
 * off gap that follows it (interval - hold + phase). Done in 64-bit ticks.
 * The solenoid's commanded limits are enforced here whatever the plan says
 * (stim.c and the command checks already keep plans inside them): commanded
 * hold <= the solenoid limit (sl.max_ms, 100 ms by default; 0.11.5 allowed
 * 498 ms), off gap >= CTL_MIN_OFF_US measured from the moment the pin
 * actually went low (sol_drive); the rolling duty is enforced by the credit
 * check before each pulse (ctl_poll).
 * The physical on time is bounded separately by the hardware pulse cutoff
 * (guard_us: hold + 2 ms, at most 500 ms): a poll that comes late can keep
 * the pin high past the commanded hold, never past that cutoff, and a pulse
 * the cutoff ends is a guard trip (ERR;cmd=GUARD, run stopped). */
static void cycle_plan(void)
{
    stim_next(&run.st, run.index, &run.cyc);
    uint64_t hold = us_to_ticks(run.cyc.hold_us);
    uint64_t span = us_to_ticks(run.cyc.iv_us) + us_to_ticks(run.cyc.phase_us);
    if (run.kind == RUN_SENSOR && hold > ms_to_ticks(sl.max_ms)) hold = ms_to_ticks(sl.max_ms); /* solenoid limit */
    if (run.kind == RUN_CLICK && hold > ms_to_ticks(cl.max_ms)) hold = ms_to_ticks(cl.max_ms); /* closer limit */
    run.duration = hold;
    run.gap = span > hold ? span - hold : 0;
    if (run.kind == RUN_SENSOR && run.gap < us_to_ticks(CTL_MIN_OFF_US)) run.gap = us_to_ticks(CTL_MIN_OFF_US);
}

/* measured idle gap before the actuator edge at t: since the previous edge at t_prev (0 = none) */
static void gap_at(uint64_t t, uint64_t t_prev)
{
    run.have_gap = t_prev != 0 && t >= t_prev;
    run.idle_gap = run.have_gap ? t - t_prev : 0;
}

/* After the actuator went on at t: actual on-to-on interval since the last cycle. */
static void cycle_on(uint64_t t)
{
    run.have_dt = run.t_on_prev != 0;
    run.dt = run.have_dt ? t - run.t_on_prev : 0;
    run.t_on_prev = t;
}

/* RES fields shared by both run kinds (appended after the existing ones):
 * stim = how this cycle was timed, blk = A/B block, iv_us / hold_us /
 * phase_us = the plan, dt_us = measured actuator-on to actuator-on since the
 * previous cycle (-1 on the first). */
static const char *res_cycle(char *b, int n)
{
    snprintf(b, (size_t)n, ";stim=%s;blk=%lu;iv_us=%lu;hold_us=%lu;phase_us=%lu;dt_us=%.3f",
             run.cyc.rnd ? "rand" : "fixed", (unsigned long)run.cyc.blk, (unsigned long)run.cyc.iv_us,
             (unsigned long)run.cyc.hold_us, (unsigned long)run.cyc.phase_us, run.have_dt ? tb_us(run.dt) : -1.0);
    return b;
}

/* 0.11.8 gap_us (last field of every RES): the measured idle time before this window's actuator
 * edge, from the firmware's own command timestamps: press / sensor push = previous actuator off to
 * this on (late polls and duty waits included), release = the hold as it happened (close to open).
 * -1 on the first cycle. The page checks continuous-use runs against it (Protocol.CONTINUOUS). */
static double gap_field(void) { return run.have_gap ? tb_us(run.idle_gap) : -1.0; }

/* RUN / DONE suffix: mode, and for rand/ab the seed and the (clamped) ranges. */
static const char *stim_run_fields(char *b, int n, int full)
{
    const struct stim_cfg *c = &run.st.c;
    if (c->mode == STIM_FIXED) snprintf(b, (size_t)n, ";stim=fixed");
    else if (!full) snprintf(b, (size_t)n, ";stim=%s;seed=0x%08lx", stim_mode_name(c->mode), (unsigned long)c->seed);
    else
        snprintf(b, (size_t)n,
                 ";stim=%s;seed=0x%08lx;seed_src=%s;block=%lu;iv_min_ms=%lu;iv_max_ms=%lu;hold_min_ms=%lu;"
                 "hold_max_ms=%lu;phase_max_us=%u;clamped=%u",
                 stim_mode_name(c->mode), (unsigned long)c->seed, c->seed_given ? "cmd" : run.seed_hw ? "hw" : "tim",
                 (unsigned long)c->block, (unsigned long)c->iv_min_ms, (unsigned long)c->iv_max_ms,
                 (unsigned long)c->hold_min_ms, (unsigned long)c->hold_max_ms, STIM_PHASE_MAX_US, c->clamped);
    return b;
}

static void run_done(void)
{
    char sb[64];
    run.active = 0;
    out("DONE;count=%lu;capture=board-host" "%s", (unsigned long)run.count, stim_run_fields(sb, sizeof sb, 0));
}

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

/* signed microseconds b - a (the slide onset may follow the MOTION edge on a misbehaving jig) */
static double us_diff(uint64_t b, uint64_t a) { return b >= a ? tb_us(b - a) : -tb_us(a - b); }

/* 0.11.8: slide-start fields after the cycle fields. The slide onset (slide.h) is known up to the
 * matched report (every earlier edge was handed in first, loop.c), or up to now on a timeout.
 *   slide=contact|none   slide_us = slide start - drive start (solenoid mechanical delay)
 *   e2e_us = report - slide start: the end-to-end sensor latency (flag 0 only)
 *   wake_us = MOTION - slide start: what the MOTION-based latency leaves out (motion sync wait,
 *             sensor wake / frame), so e2e_us = latency + wake_us */
/* slide=ambiguous (contact data unreliable, slide.h: no home before the command, a transient
 * before the departure, an overcapture or other missed edge, an event-queue drop in the window):
 * the three values are -1, the MOTION-based fields stay as they are */
static const char *res_slide(char *b, int n, const struct lm_result *r, int flag, uint64_t t0)
{
    uint64_t ts = 0;
    int st = slide_onset(&run.sl, flag == 0 ? r->t_report : tb_now(), &ts);
    if (ev_drops() != run.sl_drops) st = SLIDE_AMBIGUOUS; /* an edge may be among the dropped events */
    int have = st == SLIDE_CONTACT;
    double slide = have ? us_diff(ts, t0) : -1.0;
    double e2e = have && flag == 0 ? us_diff(r->t_report, ts) : -1.0;
    double wake = have && r->have_onset ? us_diff(r->t_onset, ts) : -1.0;
    snprintf(b, (size_t)n, ";slide=%s;slide_us=%.3f;e2e_us=%.3f;wake_us=%.3f",
             have ? "contact" : st == SLIDE_AMBIGUOUS ? "ambiguous" : "none", slide, e2e, wake);
    return b;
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
    char cb[112], sb[104];
    /* the existing format literal, then the cycle fields (web tests grep the former), then the
     * slide-start fields (0.11.8) */
    out("RES;%lu,%ld,%d;motion_us=%.3f;total_us=%.3f;drive=%s;drive_us=%.3f" "%s%s;gap_us=%.3f", (unsigned long)run.index,
        (long)(latency + 0.5), flag, motion, total, run.have_sense ? "sense" : "cmd", drive, res_cycle(cb, sizeof cb),
        res_slide(sb, sizeof sb, &r, flag, t0), gap_field());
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
    char cb[112];
    out("RES;%lu,%ld,%d;edge=%s;onset=%s;onset_us=%.3f;total_us=%.3f;target=%c%u" "%s;gap_us=%.3f", (unsigned long)run.index,
        (long)(latency + 0.5), flag, run.phase == PH_PRESS ? "press" : "release", run.onset_act ? "act" : "sense",
        onset, total, cfg.kind, cfg.target, res_cycle(cb, sizeof cb), gap_field());
}

static void window_open(uint64_t t, int stateful, int cond_now)
{
    run.waiting = 1;
    run.no_dut = !port_dut_ready();
    lm_open(&run.m, t, stateful, cond_now);
}

/* Take the armed STIM (one-shot) into the run: seed, schedule, first start. */
static void stim_take(uint32_t interval_ms, uint32_t duration_ms)
{
    struct stim_cfg c = stim_armed;
    memset(&stim_armed, 0, sizeof(stim_armed));
    uint32_t seed = c.seed;
    int hw = 0;
    if (c.mode != STIM_FIXED && !c.seed_given) seed = port_rng_seed(&hw);
    stim_start(&run.st, &c, interval_ms, duration_ms, seed);
    run.seed_hw = hw;
    run.next_on = tb_now() + ms_to_ticks(10) + us_to_ticks(run.st.phase0_us);
}

static void run_start(uint32_t interval_ms, uint32_t duration_ms, uint32_t count)
{
    actuators_off(); /* a run restarted mid-pulse must not leave the solenoid on */
    if (cl.on) closer_set(0, 0);
    memset(&run, 0, sizeof(run));
    run.kind = RUN_SENSOR;
    run.interval = ms_to_ticks(interval_ms);
    run.duration = ms_to_ticks(duration_ms);
    run.gap = run.interval - run.duration;
    run.count = count;
    stim_take(interval_ms, duration_ms);
    run.active = 1;
    char sb[200];
    out("RUN;mode=mouse-move-latch;actuator=solenoid;interval_ms=%lu;duration_ms=%lu;count=%lu;capture=board-host%s",
        (unsigned long)interval_ms, (unsigned long)duration_ms, (unsigned long)count, stim_run_fields(sb, sizeof sb, 1));
}

static const char *const wiring_name[] = {"gnd", "vcc", "matrix"};

static void click_start(uint32_t interval_ms, uint32_t hold_ms, uint32_t count)
{
    actuators_off();
    if (cl.on) closer_set(0, 0);
    memset(&run, 0, sizeof(run));
    run.kind = RUN_CLICK;
    run.interval = ms_to_ticks(interval_ms);
    run.duration = ms_to_ticks(hold_ms);
    run.gap = run.interval - run.duration;
    run.count = count;
    stim_take(interval_ms, hold_ms);
    run.active = 1;
    char sb[200];
    out("RUN;mode=%s;actuator=closer;interval_ms=%lu;duration_ms=%lu;count=%lu;target=%c%u;wiring=%s;onset=%s;"
        "capture=board-host%s",
        cfg.kind == 'k' ? "key" : "click", (unsigned long)interval_ms, (unsigned long)hold_ms, (unsigned long)count,
        cfg.kind, cfg.target, wiring_name[cfg.wiring], cfg.act ? "act" : "sense", stim_run_fields(sb, sizeof sb, 1));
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
        uint64_t t_close = run.t_act;
        run.t_act = closer_set(0, 0);
        gap_at(run.t_act, t_close); /* the hold as it happened: no report while held */
        run.t_off_last = run.t_act;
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
    if (!run.planned) {
        if (now < run.next_on) return;
        if (run.waiting) click_result(); /* release window timed out */
        if (run.index >= run.count) {
            run_done();
            return;
        }
        if (run.index > 0 && now < run.off_done + run.gap) return;
        run.index++;
        cycle_plan(); /* this cycle's hold and the gap after it (planned once) */
        run.planned = 1;
    }
    /* rolling duty limit: wait until the closer credit covers this hold
     * (the command checks keep the mean duty inside it, so this only
     * stretches an off gap after a run of long random holds) */
    if (!cl_ok(now, run.duration)) {
        if (!run.duty_wait) cl.waits++;
        run.duty_wait = 1;
        return;
    }
    run.planned = run.duty_wait = 0;
    run.t_act = closer_set(1, run.duration);
    gap_at(run.t_act, run.index > 1 ? run.t_off_last : 0);
    cycle_on(run.t_act);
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
static void safety_poll(uint64_t now);

void ctl_poll(uint64_t now)
{
    if (run.sol_on && now >= run.off_at) sol_drive(0);
    if (cl.on && cl.release_at && now >= cl.release_at) closer_set(0, 0); /* manual CLOSE / PULSE ends */
    safety_poll(now);
    if (run.kind == RUN_CLICK) {
        click_poll(now);
        return;
    }
    if (!run.active || run.sol_on) return;
    if (!run.planned) {
        if (now < run.next_on) return;
        if (run.waiting) sensor_result(); /* window timed out: flag 1, 2, 3 or 4 */
        if (run.index >= run.count) {
            run_done();
            return;
        }
        if (run.index > 0 && now < run.off_done + run.gap) return;
        run.index++;
        run.have_sense = 0;
        cycle_plan(); /* run.duration (guard cutoff, off edge) and the gap after it */
        run.planned = 1;
    }
    /* solenoid rolling duty (0.11.6): wait until the credit covers this
     * pulse's worst case (the SOLRUN checks keep the mean inside the limit,
     * so this only stretches an off gap: late polls, long random holds) */
    if (!dl_ok(&sl, now, run.duration)) {
        if (!run.duty_wait) sl.waits++;
        run.duty_wait = 1;
        return;
    }
    run.planned = run.duty_wait = 0;
    sol_drive(1);
    gap_at(run.t_cmd, run.index > 1 ? run.t_off_last : 0);
    cycle_on(run.t_cmd);
    window_open(run.t_cmd, 0, 0);
    /* the slide cannot move before the gate command; home = closed for SLIDE_HOME_US before it */
    slide_open(&run.sl, run.t_cmd, TB_HZ / 1000000u, &sline);
    run.sl_drops = ev_drops();
    /* schedule from the nominal start (legacy: + interval); fixed cycles
     * have iv = interval, phase = 0 */
    run.next_on += us_to_ticks(run.cyc.iv_us) + us_to_ticks(run.cyc.phase_us);
}

static void matched(void)
{
    if (!lm_done(&run.m)) return;
    if (run.kind == RUN_CLICK) click_result();
    else sensor_result();
}

void ctl_event(const struct event *e)
{
    if (e->kind == EV_SLIDE) slide_line_edge(&sline, e->t, e->level, e->ch); /* run or not: home evidence */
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
    } else if (e->kind == EV_SLIDE) {
        slide_edge(&run.sl, e->t, e->level, e->ch);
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
    run.closer_on = 0;
    run.planned = run.duty_wait = 0;
    memset(&stim_armed, 0, sizeof(stim_armed)); /* STOP also disarms STIM */
    actuators_off();
    closer_set(0, 0); /* unconditionally, whatever cl.on says */
    port_stop_board();
    stop_ack_pending = 1;
}

/* ------------------------------------------------------------ fail-safe stops (0.11.5)
 * A stop the board makes by itself: everything a STOP does (all outputs off,
 * closer open, run ended, STIM disarmed), then ERR;cmd=FAILSAFE;reason=<why>
 * followed by STOPPED (both retried until sent, nothing else is executed in
 * between). Reasons:
 *   heartbeat  no byte from the host for hb_ms while something was active
 *   usb        the CONTROL CDC left the configured state (unplug, suspend, reset)
 *   port       the host dropped DTR (port closed)
 *   dut        the DUT was configured during the run and went away
 *   guard      the hardware guard forced the outputs off during a run or closure */
static struct {
    uint32_t hb_ms, rx_seen, guard_seen, count;
    uint64_t hb_t;
    int up, dtr, report, dut_seen;
    const char *last;
} fs;

static int active(void) { return run.active || cl.on; }

static void failsafe(const char *why, int flush)
{
    if (flush) cmdq_flush(); /* the host is gone: nothing it queued may run */
    ctl_stop();
    fs.last = why;
    fs.count++;
    fs.report = 1;
}

static void safety_poll(uint64_t now)
{
    uint32_t rx = cmdq_rx_bytes(), g = port_guard_trips();
    if (rx != fs.rx_seen) fs.rx_seen = rx, fs.hb_t = now;
    if (!active()) fs.hb_t = now; /* the timeout counts from when something became active */
    /* A trip while anything is active, or one that ended a closure which
     * has been released since (a manual CLOSE / PULSE whose release came due
     * after the cutoff, OPEN, STOP: cl.on is already 0 here, closer_set
     * recorded it), stops with FAILSAFE guard. */
    if (g != fs.guard_seen) {
        fs.guard_seen = g;
        if (active() || cl.tripped) {
            cl.tripped = 0;
            failsafe("guard", 0);
            return;
        }
    }
    cl.tripped = 0; /* already reported (the stop that opened it saw the trip) */
    int dut = port_dut_ready();
    if (run.active && dut) fs.dut_seen = 1;
    if (run.active && fs.dut_seen && !dut) {
        failsafe("dut", 0);
        return;
    }
    if (!run.active) fs.dut_seen = 0;
    if (active() && now - fs.hb_t > ms_to_ticks(fs.hb_ms ? fs.hb_ms : CTL_HB_MS)) failsafe("heartbeat", 0);
}

/* The host went away (1 = usb, 2 = port). flush: discard the queue here
 * (a level drop); a latched close (cmdq_port_closed) already cut the queue
 * at the moment it happened, so lines of a reopened session are kept. */
static void link_lost(int drop, int flush)
{
    if (active()) {
        failsafe(drop == 1 ? "usb" : "port", flush);
    } else {
        if (flush) cmdq_flush();
        actuators_off(); /* e.g. EMOUT left on: off now, not at the 500 ms guard */
    }
}

void ctl_link(int up, int dtr)
{
    int drop = (fs.up && !up) ? 1 : (fs.dtr && !dtr) ? 2 : 0;
    fs.up = up, fs.dtr = dtr;
    if (drop) link_lost(drop, 1);
}

void ctl_safety(struct ctl_safety *s)
{
    s->closer_lim = cl_name[cl.prof];
    s->closer_max_ms = cl.max_ms;
    s->closer_duty_pct = cl.duty;
    s->closer_waits = cl.waits;
    s->hb_ms = fs.hb_ms;
    s->failsafes = fs.count;
    s->failsafe = fs.last ? fs.last : "none";
    s->sol_lim = sl.custom ? "custom" : "default";
    s->sol_max_ms = sl.max_ms;
    s->sol_duty_pct = sl.duty;
    s->sol_waits = sl.waits;
}

/* Timing arguments: plain decimal digits only (no sign, no space, no
 * suffix), at most `max`. atol() took "100abc", "-0", overflowed on
 * 20-digit input (undefined) and wrapped through long on 32-bit targets. */
static int arg_u32(const char *a, uint32_t max, uint32_t *v)
{
    if (!a || !*a) return -1;
    uint64_t x = 0;
    for (const char *p = a; *p; p++) {
        if (*p < '0' || *p > '9' || p - a >= 10) return -1;
        x = x * 10u + (uint64_t)(*p - '0');
    }
    if (x > max) return -1;
    *v = (uint32_t)x;
    return 0;
}

/* Closer (or solenoid) limits a run (fixed, or the STIM armed for it) must fit:
 * 0 ok, else the ERR reason. Per-closure: every hold <= max_ms. Duty: the
 * fixed pattern hold/interval, a random range its mean (hold_min + hold_max)
 * / (iv_min + iv_max) (uniform draws), AB/ABX both. */
static const char *run_limits(uint32_t iv, uint32_t du, uint32_t max_ms, uint32_t duty)
{
    const struct stim_cfg *c = &stim_armed;
    int fixed = c->mode == STIM_FIXED, a = c->mode == STIM_AB || c->mode == STIM_ABX;
    if ((fixed || a) && du > max_ms) return "hold";
    if (!fixed && c->hold_max_ms > max_ms) return "hold";
    if ((fixed || a) && (uint64_t)du * 100u > (uint64_t)duty * iv) return "duty";
    if (!fixed && ((uint64_t)c->hold_min_ms + c->hold_max_ms) * 100u > (uint64_t)duty * ((uint64_t)c->iv_min_ms + c->iv_max_ms))
        return "duty";
    return 0;
}

static const char *click_limits(uint32_t iv, uint32_t du) { return run_limits(iv, du, cl.max_ms, cl.duty); }

static void closerlim_reply(void)
{
    out("CLOSERLIM;profile=%s;max_ms=%lu;duty_pct=%lu", cl_name[cl.prof], (unsigned long)cl.max_ms, (unsigned long)cl.duty);
}

static void sollim_reply(void)
{
    out("SOLLIM;profile=%s;max_ms=%lu;duty_pct=%lu", sl.custom ? "custom" : "default", (unsigned long)sl.max_ms,
        (unsigned long)sl.duty);
}

/* CLOSE | OPEN | PULSE <ms>: the closer by hand. CLOSE = PULSE <max_ms>
 * (it opens itself at the per-closure maximum). Refused during a run (STOP
 * is the way to end one), while the guard latch is set, over the maximum
 * (reason=hold_ms) or without duty credit (reason=duty;wait_ms=). */
static void closer_cmd(const char *cmd, const char *a1, const char *a2)
{
    uint32_t ms = cl.max_ms;
    int pulse = cmd[0] == 'P', open = cmd[0] == 'O';
    if (a2 || (!pulse && a1) || (pulse && !a1)) {
        out("ERR;cmd=%s;reason=args", cmd);
        return;
    }
    if (pulse && (arg_u32(a1, 0xffffffffu, &ms) || ms == 0 || ms > cl.max_ms)) {
        out("ERR;cmd=PULSE;reason=hold_ms;max_ms=%lu", (unsigned long)cl.max_ms);
        return;
    }
    if (run.active) {
        out("ERR;cmd=%s;reason=busy", cmd);
        return;
    }
    if (open) {
        closer_set(0, 0);
        return;
    }
    if (port_guard_latched()) {
        out("ERR;cmd=%s;reason=guard", cmd);
        return;
    }
    uint64_t hold = ms_to_ticks(ms);
    if (cl.on) closer_set(0, 0); /* a new closure never extends the current one */
    if (!cl_ok(tb_now(), hold)) {
        out("ERR;cmd=%s;reason=duty;wait_ms=%lu", cmd, (unsigned long)cl_wait_ms(hold));
        return;
    }
    uint64_t t = closer_set(1, hold);
    cl.release_at = t + hold;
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

static void stim_reply(const struct stim_cfg *c)
{
    if (c->mode == STIM_FIXED) {
        out("STIM;mode=fixed");
        return;
    }
    char sd[16];
    if (c->seed_given) snprintf(sd, sizeof sd, "0x%08lx", (unsigned long)c->seed);
    else snprintf(sd, sizeof sd, "hw");
    out("STIM;mode=%s;block=%lu;iv_min_ms=%lu;iv_max_ms=%lu;hold_min_ms=%lu;hold_max_ms=%lu;phase_max_us=%u;seed=%s;"
        "clamped=%u",
        stim_mode_name(c->mode), (unsigned long)c->block, (unsigned long)c->iv_min_ms, (unsigned long)c->iv_max_ms,
        (unsigned long)c->hold_min_ms, (unsigned long)c->hold_max_ms, STIM_PHASE_MAX_US, sd, c->clamped);
}

/* AB runs the A blocks with the run's own interval/hold: they must meet the
 * same limits as the random ranges (hold <= 498 ms under the guard). */
static int stim_base_ok(long du)
{
    return (stim_armed.mode != STIM_AB && stim_armed.mode != STIM_ABX) || du <= (long)STIM_HOLD_MAX_MS;
}

#define CMD_ARGS 9
static void command(char *s)
{
    char *av[CMD_ARGS + 1] = {0};
    int ac = 0;
    char *cmd = strtok(s, " ");
    for (char *t; ac < CMD_ARGS + 1 && (t = strtok(NULL, " ")); ac++) av[ac] = t;
    char *a1 = av[0], *a2 = av[1], *a3 = av[2], *a4 = av[3];
    if (!cmd) return;
    /* EMRUN: alias kept for older web pages; the jig is driven by the solenoid */
    uint32_t iv = 0, du = 0, n = 0;
    int targs = !arg_u32(a1, CTL_MAX_INTERVAL_MS, &iv) && !arg_u32(a2, CTL_MAX_INTERVAL_MS, &du) &&
                !arg_u32(a3, 100000u, &n) && iv && du && n && du < iv && !a4;
    if (!strcmp(cmd, "SOLRUN") || !strcmp(cmd, "EMRUN")) {
        const char *lim = targs ? run_limits(iv, du, sl.max_ms, sl.duty) : 0;
        if (!targs || du > CTL_MAX_ON_MS - CTL_GUARD_MARGIN_MS)
            out("ERR;cmd=%s;reason=args", cmd);
        else if (!stim_base_ok((long)du) || lim) /* solenoid limit (0.11.6): hold = per pulse, duty = mean */
            out("ERR;cmd=%s;reason=%s;max_ms=%lu;duty_pct=%lu", cmd, lim ? lim : "hold", (unsigned long)sl.max_ms,
                (unsigned long)sl.duty);
        else if (port_guard_latched())
            out("ERR;cmd=%s;reason=guard", cmd);
        else if (em_driven(tb_now())) /* EM OUT and SOL share TIM1: EMOUT OFF first */
            out("ERR;cmd=%s;reason=em_on", cmd);
        else if (port_capture_busy()) /* MCAP streams on the same CDC: never during a run */
            out("ERR;cmd=%s;reason=busy", cmd);
        else
            run_start(iv, du, n); /* still turns every actuator off first */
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
        const char *lim = targs ? click_limits(iv, du) : 0;
        if (!targs)
            out("ERR;cmd=CLICKRUN;reason=args");
        else if (!cfg.kind)
            out("ERR;cmd=CLICKRUN;reason=unconfigured");
        else if (!stim_base_ok((long)du) || (lim && !strcmp(lim, "hold")))
            out("ERR;cmd=CLICKRUN;reason=hold");
        else if (lim)
            out("ERR;cmd=CLICKRUN;reason=duty;duty_pct=%lu;max_ms=%lu", (unsigned long)cl.duty, (unsigned long)cl.max_ms);
        else if (port_guard_latched())
            out("ERR;cmd=CLICKRUN;reason=guard");
        else if (port_capture_busy()) /* MCAP streams on the same CDC: never during a run */
            out("ERR;cmd=CLICKRUN;reason=busy");
        else
            click_start(iv, du, n);
    } else if (!strcmp(cmd, "STIM")) {
        /* STIM [OFF | FIXED | RAND <iv_min> <iv_max> <hold_min> <hold_max> [seed]
         *       | AB|ABX <block> <iv_min> <iv_max> <hold_min> <hold_max> [seed]]
         * arms the stimulus timing of the next CLICKRUN / SOLRUN (stim.h);
         * no argument: print what is armed */
        struct stim_cfg c;
        if (!a1) stim_reply(&stim_armed);
        else if (stim_parse(&c, ac, av) < 0) out("ERR;cmd=STIM;reason=args");
        else if (run.active) out("ERR;cmd=STIM;reason=busy");
        else {
            stim_armed = c;
            stim_reply(&c);
        }
    } else if (!strcmp(cmd, "EMOUT")) { /* EM OUT H-bridge, manual (use on the jig unknown) */
        int in1 = a1 && !strcmp(a1, "FWD"), in2 = a1 && !strcmp(a1, "REV");
        if (a2 || (!in1 && !in2 && !(a1 && !strcmp(a1, "OFF")))) { /* exactly one token: nothing arms on junk */
            out("ERR;cmd=EMOUT;reason=args");
            return;
        }
        if ((in1 || in2) && port_guard_latched()) {
            out("ERR;cmd=EMOUT;reason=guard");
            return;
        }
        /* 0.11.6: no EM drive during a whole sensor run (initial delay and
         * off gaps included): SOL_IN and EM IN1/IN2 share TIM1, and a SOL
         * pulse must start a TIM1 run of its own (guard.c). OFF always works. */
        if ((in1 || in2) && run.active && run.kind == RUN_SENSOR) {
            out("ERR;cmd=EMOUT;reason=busy");
            return;
        }
        /* EM OUT duty (0.11.6): a drive whose 500 ms run is over (cutoff
         * time passed, or a guard trip since it went on) is finished; a new
         * one needs credit for a whole run. A repeat while the run lasts only
         * joins it (guard.c): nothing new to charge. */
        uint64_t hold = ms_to_ticks(CTL_EM_MAX_MS), now = tb_now();
        em_driven(now);
        if ((in1 || in2) && !em.on && !dl_ok(&em, now, hold)) {
            out("ERR;cmd=EMOUT;reason=duty;wait_ms=%lu;duty_pct=%lu", (unsigned long)dl_wait_ms(&em, hold),
                (unsigned long)em.duty);
            return;
        }
        /* no commanded width: the hardware cutoff is the max-on limit */
        uint32_t s = port_irq_save();
        uint64_t t = tb_now(); /* before the pins go high */
        if (in1 || in2) port_guard_pulse(guard_us(hold));
        port_em(in1, in2);
        if (!in1 && !in2) t = tb_now(); /* after they went low */
        port_irq_restore(s);
        if (in1 || in2) dl_on(&em, t, hold);
        else if (em.on) dl_off(&em, t);
        out("EMOUT;state=%s", a1);
    } else if (!strcmp(cmd, "CLOSE") || !strcmp(cmd, "OPEN") || !strcmp(cmd, "PULSE")) {
        closer_cmd(cmd, a1, a2);
    } else if (!strcmp(cmd, "CLOSERLIM")) {
        /* CLOSERLIM [SWITCH | HALL | <max_ms> <duty_pct>]: closer limits (ctl.h) */
        uint32_t mx = 0, dt = 0;
        int sw = a1 && !strcmp(a1, "SWITCH") && !a2, hall = a1 && !strcmp(a1, "HALL") && !a2;
        int custom = a1 && a2 && !a3 && !arg_u32(a1, CTL_CLOSER_MAX_MS, &mx) && !arg_u32(a2, CTL_CLOSER_DUTY_PCT, &dt) &&
                     mx && dt;
        if (!a1) closerlim_reply();
        else if (!sw && !hall && !custom) out("ERR;cmd=CLOSERLIM;reason=args;max_ms=%u;duty_pct=%u", CTL_CLOSER_MAX_MS, CTL_CLOSER_DUTY_PCT);
        else if (run.active || cl.on) out("ERR;cmd=CLOSERLIM;reason=busy");
        else {
            if (sw) cl_set_limits(CL_SWITCH, CTL_CLOSER_MAX_MS, CTL_CLOSER_DUTY_PCT);
            else if (hall) cl_set_limits(CL_HALL, CTL_HALL_MAX_MS, CTL_HALL_DUTY_PCT);
            else cl_set_limits(CL_CUSTOM, mx, dt);
            closerlim_reply();
        }
    } else if (!strcmp(cmd, "SOLLIM")) {
        /* SOLLIM [DEFAULT | <max_ms> <duty_pct>]: solenoid limits (ctl.h), tighter than the default only */
        uint32_t mx = 0, dt = 0;
        int def = a1 && !strcmp(a1, "DEFAULT") && !a2;
        int custom = a1 && a2 && !a3 && !arg_u32(a1, CTL_SOL_MAX_MS, &mx) && !arg_u32(a2, CTL_SOL_DUTY_PCT, &dt) && mx && dt;
        if (!a1) sollim_reply();
        else if (!def && !custom) out("ERR;cmd=SOLLIM;reason=args;max_ms=%u;duty_pct=%u", CTL_SOL_MAX_MS, CTL_SOL_DUTY_PCT);
        else if (run.active || sl.on) out("ERR;cmd=SOLLIM;reason=busy");
        else {
            dl_set(&sl, def ? CTL_SOL_MAX_MS : mx, def ? CTL_SOL_DUTY_PCT : dt);
            sl.custom = (uint8_t)!def;
            sollim_reply();
        }
    } else if (!strcmp(cmd, "HEARTBEAT")) {
        /* HEARTBEAT [<ms>]: host silence that stops an active run (2000..60000) */
        uint32_t v = 0;
        if (a1 && (a2 || arg_u32(a1, CTL_HB_MAX_MS, &v) || v < CTL_HB_MIN_MS)) out("ERR;cmd=HEARTBEAT;reason=args");
        else {
            if (a1) fs.hb_ms = v;
            out("HEARTBEAT;ms=%lu", (unsigned long)fs.hb_ms);
        }
    } else if (!strcmp(cmd, "STOP")) { /* never queued (cmdq), kept for completeness */
        ctl_stop();
    } else {
        port_command(cmd, a1, a2, a3);
    }
}

static int send_ack(void)
{
    /* a fail-safe stop reports its reason first, then its STOPPED */
    if (fs.report && out("ERR;cmd=FAILSAFE;reason=%s", fs.last) == 0) fs.report = 0;
    if (!fs.report && stop_ack_pending && out("STOPPED") == 0) stop_ack_pending = 0;
    return !stop_ack_pending && !fs.report;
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
        } else if (k == CMDQ_CLOSED) {
            /* the port closed (DTR fell, USB reset) since the last pass, even
             * if it is open again now: the queue was cut at that moment
             * (cmdq.h), whatever runs is stopped before any later line */
            link_lost(cmdq_closed_why() & CMDQ_WHY_USB ? 1 : 2, 0);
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

void ctl_slide_line(int level, uint64_t t) { slide_line_init(&sline, level, t); }

void ctl_reset(void)
{
    memset(&fs, 0, sizeof(fs));
    fs.hb_ms = CTL_HB_MS;
    fs.guard_seen = port_guard_trips();
    fs.rx_seen = cmdq_rx_bytes();
    fs.hb_t = tb_now();
    cl_reset();
    dl_reset(&sl, CTL_SOL_MAX_MS, CTL_SOL_DUTY_PCT);
    dl_reset(&em, CTL_EM_MAX_MS, CTL_EM_DUTY_PCT);
    memset(&run, 0, sizeof(run));
    memset(&cfg, 0, sizeof(cfg));
    memset(&stim_armed, 0, sizeof(stim_armed));
    memset(&dut_last, 0, sizeof(dut_last));
    memset(&sline, 0, sizeof(sline)); /* unknown until ctl_slide_line or the first edge */
    stop_ack_pending = 0;
    rx_dropped_reported = 0;
}
