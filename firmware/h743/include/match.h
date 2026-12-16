/* Onset -> report pairing for one measurement window. Pure C, no HAL: the
 * host test (test/test_match.c) links this file unchanged.
 *
 * A window opens at the stimulus command (solenoid gate on, closer on or
 * off) and closes at the end of that phase of the cycle (the timeout).
 * Inside it:
 *   onset   the first stimulus edge seen by the board timer (MOTION falling,
 *           SENSE edge of the closer channel), or the command itself when
 *           the run uses onset=act;
 *   report  every DUT input report, with `cond` = this report satisfies the
 *           window (sensor: X/Y motion in this report; press: target down in
 *           the state after this report; release: target up) and `gap` = a
 *           report may have been lost right before this one.
 * The result is the first report after the onset with cond set.
 *
 * Reports may be handed in before the onset that precedes them in time
 * (separate queues): they are kept and checked when the onset arrives.
 *
 * Flags (CSV column 3; latency column is a placeholder 0 when non-zero):
 *   0 ok, 1 no onset edge in the window, 2 onset but no matching report
 *   before the window closed, 3 no DUT configured (set by ctl.c, not here),
 *   4 a report may have been lost between onset and the match (or before the
 *   window closed without a match), 5 the condition already held before the
 *   onset (state modes: target already down at press / up at release). */
#pragma once
#include <stdint.h>

#define LM_PEND 32
#define LM_LOSS 8

enum { LM_OK = 0, LM_NO_ONSET = 1, LM_NO_REPORT = 2, LM_NO_DUT = 3, LM_LOST = 4, LM_STALE = 5 };

struct lm_result {
    int flag;
    int have_onset, have_report;
    uint64_t t_open, t_onset, t_report;
};

struct lm {
    uint8_t open, stateful, cond_open;
    uint8_t have_onset, matched, stale;
    uint8_t npend, nloss, loss_overflow;
    uint64_t t_open, t_onset, t_report;
    uint64_t t_pre; /* latest report at or before the onset (have_pre) */
    uint8_t have_pre;
    struct {
        uint64_t t;
        uint8_t cond;
    } pend[LM_PEND];
    uint64_t loss[LM_LOSS]; /* times at which a loss became known (upper bounds) */
};

/* stateful: cond describes the accumulated state (press/release), so a cond
 * already true before the onset makes the result stale. cond_now: the
 * condition as of the last report before the window opened. */
void lm_open(struct lm *m, uint64_t t_open, int stateful, int cond_now);
void lm_onset(struct lm *m, uint64_t t);                   /* first one counts */
int lm_report(struct lm *m, uint64_t t, int cond, int gap); /* 1 = this report is the match */
void lm_lost(struct lm *m, uint64_t t);                     /* loss known at t, report unknown */
int lm_done(const struct lm *m);                            /* matched: the result can be emitted now */
void lm_close(struct lm *m, struct lm_result *r);
