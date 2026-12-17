/* Polling-rate capture (POLLRATE): see pollrate.h. No HAL here. */
#include "pollrate.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ctl.h"
#include "timebase.h"

enum { PR_IDLE = 0, PR_ARMED, PR_CAPTURE, PR_DUMP };

static struct {
    int state;
    uint32_t want, n, skipped, sent; /* sent: values already printed */
    uint8_t ifc, ifnum;
    uint8_t gap_pending; /* a loss was flagged on any interface since the last captured report */
    uint64_t last_t;
} pr;
static uint32_t d[PR_MAX]; /* intervals in timer ticks */

int pr_busy(void) { return pr.state != PR_IDLE; }

void pr_cancel(void) { memset(&pr, 0, sizeof(pr)); }

static void start_dump(void)
{
    pr.state = PR_DUMP;
    pr.sent = 0;
}

void pr_command(const char *a1, const char *a2, int dut_ready)
{
    if (a1 && !strcmp(a1, "OFF") && !a2) {
        if (pr.state == PR_ARMED || pr.state == PR_CAPTURE) start_dump();
        out("POLLRATE;state=%s", pr.state == PR_DUMP ? "dumping" : "idle");
        return;
    }
    char *end = 0;
    long n = a1 ? strtol(a1, &end, 10) : 0;
    if (!a1 || *end || a2 || n < (long)PR_MIN || n > (long)PR_MAX) {
        out("ERR;cmd=POLLRATE;reason=args");
        return;
    }
    if (!dut_ready) {
        out("ERR;cmd=POLLRATE;reason=nodut");
        return;
    }
    memset(&pr, 0, sizeof(pr));
    pr.state = PR_ARMED;
    pr.want = (uint32_t)n;
    out("POLLRATE;state=armed;n=%lu", (unsigned long)pr.want);
}

void pr_report(uint8_t ifc, uint8_t ifnum, uint64_t t, int motion, int gap)
{
    if (pr.state == PR_ARMED) {
        if (!motion) return;
        pr.state = PR_CAPTURE;
        pr.ifc = ifc;
        pr.ifnum = ifnum;
        pr.last_t = t;
        return;
    }
    if (pr.state != PR_CAPTURE) return;
    /* usbh's gap flag is global: it rides on the next queued report, whatever
     * interface that is. A loss flagged on another interface may have been
     * a report of the captured one, so the next captured interval is suspect. */
    if (gap) pr.gap_pending = 1;
    if (ifc != pr.ifc) return;
    if (t > pr.last_t) {
        if (pr.gap_pending) {
            pr.skipped++;
        } else {
            uint64_t dt = t - pr.last_t;
            d[pr.n++] = dt > 0xffffffffu ? 0xffffffffu : (uint32_t)dt;
        }
    }
    pr.gap_pending = 0;
    pr.last_t = t;
    if (pr.n >= pr.want) start_dump();
}

void pr_poll(int run_active)
{
    if (pr.state != PR_DUMP || run_active) return;
    if (pr.sent < pr.n) {
        char line[24 + PR_PER_LINE * 11];
        int k = snprintf(line, sizeof(line), "PRD;i=%lu;d=", (unsigned long)pr.sent);
        uint32_t m = pr.n - pr.sent < PR_PER_LINE ? pr.n - pr.sent : PR_PER_LINE;
        for (uint32_t i = 0; i < m; i++)
            k += snprintf(line + k, sizeof(line) - (size_t)k, i ? ",%lu" : "%lu", (unsigned long)d[pr.sent + i]);
        if (out("%s", line) == 0) pr.sent += m; /* CDC busy: same line next pass */
        return;
    }
    if (out("POLLRATE;state=done;n=%lu;want=%lu;skipped=%lu;if=%u;tb_hz=%lu", (unsigned long)pr.n,
            (unsigned long)pr.want, (unsigned long)pr.skipped, pr.ifnum, (unsigned long)TB_HZ) == 0)
        pr_cancel();
}
