/* Host test for the onset -> report matcher (src/match.c, linked unchanged).
 * Build and run: make -C firmware/h743/test
 *
 * Times are arbitrary ticks. Each case opens a window, feeds onsets,
 * reports (cond, gap) and losses in the order the main loop could see them,
 * closes the window and checks the flag and the paired times. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "match.h"

static int n;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "FAIL %s:%d (case %d): %s\n", __FILE__, __LINE__, n, #cond); \
            exit(1);                                                                   \
        }                                                                              \
    } while (0)

static struct lm m;
static struct lm_result r;

static void close_expect(int flag, uint64_t onset, uint64_t report)
{
    lm_close(&m, &r);
    CHECK(r.flag == flag);
    if (onset) CHECK(r.have_onset && r.t_onset == onset);
    if (report) CHECK(r.have_report && r.t_report == report);
    n++;
}

int main(void)
{
    /* --- onset/report pairing (sensor: cond = motion in this report) --- */
    /* plain: onset, then the first motion report */
    lm_open(&m, 1000, 0, 0);
    lm_onset(&m, 1100);
    CHECK(!lm_report(&m, 1150, 0, 0)); /* no motion in it */
    CHECK(lm_report(&m, 1300, 1, 0));
    CHECK(lm_done(&m));
    CHECK(!lm_report(&m, 1400, 1, 0)); /* later reports do not move the match */
    close_expect(LM_OK, 1100, 1300);

    /* a motion report before the onset (in time) never pairs with it */
    lm_open(&m, 1000, 0, 0);
    lm_report(&m, 1050, 1, 0);
    lm_onset(&m, 1100);
    CHECK(!lm_done(&m));
    lm_report(&m, 1100, 1, 0); /* same tick as the onset: not after it */
    CHECK(!lm_done(&m));
    lm_report(&m, 1250, 1, 0);
    close_expect(LM_OK, 1100, 1250);

    /* separate queues: reports later than the onset handed in before it;
     * the earliest one after the onset wins */
    lm_open(&m, 1000, 0, 0);
    lm_report(&m, 1050, 1, 0);
    lm_report(&m, 1180, 0, 0);
    lm_report(&m, 1200, 1, 0);
    lm_report(&m, 1300, 1, 0);
    lm_onset(&m, 1150);
    CHECK(lm_done(&m));
    close_expect(LM_OK, 1150, 1200);

    /* the first onset counts, a second edge is ignored */
    lm_open(&m, 1000, 0, 0);
    lm_onset(&m, 1100);
    lm_onset(&m, 1200);
    lm_report(&m, 1250, 1, 0);
    close_expect(LM_OK, 1100, 1250);

    /* an edge before the window opened is not an onset */
    lm_open(&m, 1000, 0, 0);
    lm_onset(&m, 900);
    lm_report(&m, 1250, 1, 0);
    close_expect(LM_NO_ONSET, 0, 0);

    /* --- timeouts: the window closes without a pairing --- */
    lm_open(&m, 1000, 0, 0); /* nothing at all */
    close_expect(LM_NO_ONSET, 0, 0);
    lm_open(&m, 1000, 0, 0); /* reports but no onset */
    lm_report(&m, 1100, 1, 0);
    close_expect(LM_NO_ONSET, 0, 0);
    lm_open(&m, 1000, 0, 0); /* onset but no matching report */
    lm_onset(&m, 1100);
    lm_report(&m, 1200, 0, 0);
    close_expect(LM_NO_REPORT, 1100, 0);
    CHECK(!r.have_report);

    /* a closed window ignores everything */
    lm_report(&m, 1300, 1, 0);
    lm_onset(&m, 1300);
    CHECK(!lm_done(&m));
    n++;

    /* --- press / release (stateful: cond = target down / up after the report) --- */
    /* press: target up at open, motion-only reports do not count, the
     * first report with the button down does */
    lm_open(&m, 5000, 1, 0);
    lm_onset(&m, 5020);
    lm_report(&m, 5100, 0, 0);
    CHECK(lm_report(&m, 5600, 1, 0));
    close_expect(LM_OK, 5020, 5600);
    /* release of the same button */
    lm_open(&m, 9000, 1, 0); /* cond = up; it was down at open */
    lm_onset(&m, 9010);
    CHECK(lm_report(&m, 9400, 1, 0));
    close_expect(LM_OK, 9010, 9400);

    /* stale: the target was already down before the press onset (stuck
     * button, previous release never reported) */
    lm_open(&m, 5000, 1, 1);
    lm_onset(&m, 5020);
    lm_report(&m, 5600, 1, 0);
    close_expect(LM_STALE, 5020, 5600);
    /* stale via a report between open and onset */
    lm_open(&m, 5000, 1, 0);
    lm_report(&m, 5010, 1, 0);
    lm_onset(&m, 5020);
    lm_report(&m, 5600, 1, 0);
    close_expect(LM_STALE, 5020, 0);
    /* not stale: down at open, but a report before the onset says up */
    lm_open(&m, 5000, 1, 1);
    lm_report(&m, 5010, 0, 0);
    lm_onset(&m, 5020);
    lm_report(&m, 5600, 1, 0);
    close_expect(LM_OK, 5020, 5600);
    /* a pre-onset report handed in after the onset still decides staleness */
    lm_open(&m, 5000, 1, 0);
    lm_onset(&m, 5020);
    lm_report(&m, 5015, 1, 0);
    lm_report(&m, 5600, 1, 0);
    close_expect(LM_STALE, 5020, 0);
    /* stale and no report: still stale (the condition held all along) */
    lm_open(&m, 5000, 1, 1);
    lm_onset(&m, 5020);
    close_expect(LM_STALE, 5020, 0);
    /* sensor mode is not stateful: motion before the onset is not stale */
    lm_open(&m, 5000, 0, 1);
    lm_report(&m, 5010, 1, 0);
    lm_onset(&m, 5020);
    lm_report(&m, 5600, 1, 0);
    close_expect(LM_OK, 5020, 5600);

    /* --- missed reports --- */
    /* the matching report follows a gap after the onset: the real first
     * report may have been lost */
    lm_open(&m, 1000, 0, 0);
    lm_onset(&m, 1100);
    lm_report(&m, 1300, 1, 1);
    close_expect(LM_LOST, 1100, 1300);
    /* a gap on a report before the onset does not matter */
    lm_open(&m, 1000, 0, 0);
    lm_report(&m, 1050, 0, 1);
    lm_onset(&m, 1100);
    lm_report(&m, 1300, 1, 0);
    close_expect(LM_OK, 1100, 1300);
    /* a gap on a non-matching report between onset and match */
    lm_open(&m, 1000, 0, 0);
    lm_onset(&m, 1100);
    lm_report(&m, 1200, 0, 1);
    lm_report(&m, 1300, 1, 0);
    close_expect(LM_LOST, 1100, 1300);
    /* a gap on a report after the match does not matter */
    lm_open(&m, 1000, 0, 0);
    lm_onset(&m, 1100);
    lm_report(&m, 1300, 1, 0);
    lm_report(&m, 1400, 1, 1);
    close_expect(LM_OK, 1100, 1300);
    /* a loss known after the onset with no match: lost, not "no report" */
    lm_open(&m, 1000, 0, 0);
    lm_onset(&m, 1100);
    lm_lost(&m, 1500);
    close_expect(LM_LOST, 1100, 0);
    /* a loss known before the onset: the window is still a plain timeout */
    lm_open(&m, 1000, 0, 0);
    lm_lost(&m, 1050);
    lm_onset(&m, 1100);
    close_expect(LM_NO_REPORT, 1100, 0);
    /* a loss known after the match */
    lm_open(&m, 1000, 0, 0);
    lm_onset(&m, 1100);
    lm_report(&m, 1300, 1, 0);
    lm_lost(&m, 1301);
    close_expect(LM_OK, 1100, 1300);
    /* a gapped report handed in before the onset but later in time */
    lm_open(&m, 1000, 0, 0);
    lm_report(&m, 1300, 1, 1);
    lm_onset(&m, 1100);
    close_expect(LM_LOST, 1100, 1300);
    /* more losses than the matcher keeps: treated as lost */
    lm_open(&m, 1000, 0, 0);
    for (int i = 0; i < LM_LOSS + 1; i++) lm_lost(&m, 1010 + i);
    lm_onset(&m, 1100);
    lm_report(&m, 1300, 1, 0);
    close_expect(LM_LOST, 1100, 1300);

    /* --- many reports before the onset: the newest LM_PEND are kept --- */
    lm_open(&m, 1000, 0, 0);
    for (int i = 0; i < 3 * LM_PEND; i++) lm_report(&m, 2000 + 10u * (unsigned)i, (i % 7) == 6, 0);
    lm_onset(&m, 2000 + 10u * (3 * LM_PEND - 10)); /* inside the kept range */
    CHECK(lm_done(&m));
    {
        /* first i > 3*LM_PEND-10 with i % 7 == 6 */
        int i = 3 * LM_PEND - 9;
        while (i % 7 != 6) i++;
        close_expect(LM_OK, 0, 2000 + 10u * (unsigned)i);
    }

    printf("test_match: %d cases passed\n", n);
    return 0;
}
