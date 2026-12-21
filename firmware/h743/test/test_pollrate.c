/* Host test for the polling-rate capture (src/pollrate.c, linked unchanged).
 * Build and run: make -C firmware/h743/test
 *
 * out() is the test's own (ctl.c is not linked): it records every line and can
 * refuse writes (CDC busy) to check that the dump retries instead of dropping. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pollrate.h"
#include "timebase.h"

static int n;
#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "FAIL %s:%d (case %d): %s\n", __FILE__, __LINE__, n, #cond); \
            exit(1);                                                                   \
        }                                                                              \
    } while (0)

#define MAXL 512
static char lines[MAXL][260];
static int nl, busy; /* busy > 0: the next `busy` writes fail */

int out(const char *fmt, ...)
{
    if (busy > 0) {
        busy--;
        return -1;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(lines[nl % MAXL], sizeof(lines[0]), fmt, ap);
    va_end(ap);
    CHECK(strlen(lines[nl % MAXL]) <= 253); /* fits ctl.c out() */
    nl++;
    return 0;
}

static const char *last(void) { return nl ? lines[(nl - 1) % MAXL] : ""; }
static void reset(void)
{
    pr_cancel();
    nl = 0;
    busy = 0;
}
static void drain(int run_active, int passes)
{
    for (int i = 0; i < passes; i++) pr_poll(run_active);
}

/* parse every PRD line seen since `from` into v[], return the count; checks i= runs on */
static uint32_t collect(int from, uint32_t *v, uint32_t max)
{
    uint32_t k = 0;
    for (int i = from; i < nl; i++) {
        const char *s = lines[i % MAXL];
        if (strncmp(s, "PRD;i=", 6)) continue;
        char *p;
        unsigned long idx = strtoul(s + 6, &p, 10);
        CHECK(idx == k);
        CHECK(!strncmp(p, ";d=", 3));
        p += 3;
        uint32_t c = 0;
        while (*p) {
            CHECK(k < max);
            v[k++] = (uint32_t)strtoul(p, &p, 10);
            c++;
            if (*p == ',') p++;
        }
        CHECK(c >= 1 && c <= PR_PER_LINE);
    }
    return k;
}

static uint32_t v[PR_MAX + 8];

int main(void)
{
    const uint64_t P = TB_HZ / 8000u; /* 125 us in ticks */

    /* --- arguments --- */
    reset();
    pr_command(0, 0, 1);
    CHECK(!strcmp(last(), "ERR;cmd=POLLRATE;reason=args"));
    pr_command("9", 0, 1);
    CHECK(!strcmp(last(), "ERR;cmd=POLLRATE;reason=args"));
    pr_command("4001", 0, 1);
    CHECK(!strcmp(last(), "ERR;cmd=POLLRATE;reason=args"));
    pr_command("12x", 0, 1);
    CHECK(!strcmp(last(), "ERR;cmd=POLLRATE;reason=args"));
    pr_command("100", "5", 1);
    CHECK(!strcmp(last(), "ERR;cmd=POLLRATE;reason=args"));
    pr_command("100", 0, 0);
    CHECK(!strcmp(last(), "ERR;cmd=POLLRATE;reason=nodut"));
    CHECK(!pr_busy());
    pr_command("OFF", 0, 1);
    CHECK(!strcmp(last(), "POLLRATE;state=idle"));
    n++;

    /* --- capture starts at the first motion report, then every report of that interface counts --- */
    reset();
    pr_command("45", 0, 1);
    CHECK(!strcmp(last(), "POLLRATE;state=armed;n=45"));
    CHECK(pr_busy());
    uint64_t t = 1000000;
    pr_report(0, 0, t, 0, 0); /* no motion yet: ignored */
    t += P;
    pr_report(0, 0, t, 1, 0); /* first motion: start, no interval */
    pr_report(1, 2, t + 7, 1, 0); /* other interface: ignored */
    for (int i = 0; i < 45; i++) {
        t += P + (uint64_t)(i % 3); /* 125 us + a few ticks of jitter */
        pr_report(0, 0, t, i % 10 != 9, 0); /* a zero-motion report still counts */
    }
    int mark = nl;
    drain(0, 10);
    uint32_t k = collect(mark, v, PR_MAX);
    CHECK(k == 45);
    for (uint32_t i = 0; i < k; i++) CHECK(v[i] == P + i % 3);
    CHECK(!strcmp(last(), "POLLRATE;state=done;n=45;want=45;skipped=0;if=0;tb_hz=200000000"));
    CHECK(!pr_busy());
    /* reports after the capture are ignored, nothing more is printed */
    mark = nl;
    pr_report(0, 0, t + P, 1, 0);
    drain(0, 3);
    CHECK(nl == mark);
    n++;

    /* --- a lost report: that interval is skipped and counted; the next one counts again --- */
    reset();
    pr_command("10", 0, 1);
    t = 5000;
    pr_report(2, 3, t, 1, 0);
    for (int i = 0; i < 11; i++) {
        t += P;
        pr_report(2, 3, t, 1, i == 4);
    }
    mark = nl;
    drain(0, 5);
    CHECK(collect(mark, v, PR_MAX) == 10);
    CHECK(!strcmp(last(), "POLLRATE;state=done;n=10;want=10;skipped=1;if=3;tb_hz=200000000"));
    n++;

    /* --- composite device: the loss flag lands on another interface's report (usbh's gap is
     * global, it rides on the next queued report); the captured interface's next interval is
     * skipped, not counted as one long interval --- */
    reset();
    pr_command("10", 0, 1);
    t = 7000;
    pr_report(0, 0, t, 1, 0);
    for (int i = 0; i < 4; i++) pr_report(0, 0, t += P, 1, 0);
    pr_report(1, 1, t + 10, 0, 1); /* keyboard interface report carries the loss flag */
    t += 2 * P;                    /* the mouse report in between was the one lost */
    pr_report(0, 0, t, 1, 0);      /* voided: no 250 us interval */
    pr_report(1, 1, t + 10, 0, 0); /* no flag: no effect */
    for (int i = 0; i < 7; i++) pr_report(0, 0, t += P, 1, 0);
    mark = nl;
    drain(0, 5);
    CHECK(collect(mark, v, PR_MAX) == 10);
    for (int i = 0; i < 10; i++) CHECK(v[i] == P);
    CHECK(!strcmp(last(), "POLLRATE;state=done;n=10;want=10;skipped=1;if=0;tb_hz=200000000"));
    n++;

    /* --- the dump waits while a run is active (it never competes with RES lines) --- */
    reset();
    pr_command("10", 0, 1);
    t = 0;
    for (int i = 0; i < 11; i++) pr_report(0, 0, t += P, 1, 0);
    mark = nl;
    drain(1, 20);
    CHECK(nl == mark);
    CHECK(pr_busy());
    drain(0, 3);
    CHECK(collect(mark, v, PR_MAX) == 10);
    n++;

    /* --- CDC busy: the same line is retried, nothing lost or duplicated --- */
    reset();
    pr_command("100", 0, 1);
    t = 0;
    for (int i = 0; i < 101; i++) pr_report(0, 0, t += P * (i % 7 == 0 ? 2 : 1), 1, 0);
    mark = nl;
    for (int i = 0; i < 40; i++) {
        busy = i % 2; /* every other pass the write fails */
        pr_poll(0);
    }
    busy = 0;
    drain(0, 5);
    k = collect(mark, v, PR_MAX);
    CHECK(k == 100);
    CHECK(!strncmp(last(), "POLLRATE;state=done;n=100;", 26));
    n++;

    /* --- OFF mid-capture prints what is in; OFF while armed prints an empty dump --- */
    reset();
    pr_command("200", 0, 1);
    t = 0;
    for (int i = 0; i < 31; i++) pr_report(0, 0, t += P, 1, 0);
    pr_command("OFF", 0, 1);
    CHECK(!strcmp(last(), "POLLRATE;state=dumping"));
    pr_report(0, 0, t += P, 1, 0); /* after OFF: not added */
    mark = nl;
    pr_command("OFF", 0, 1); /* OFF while dumping: dump goes on */
    CHECK(!strcmp(last(), "POLLRATE;state=dumping"));
    drain(0, 5);
    CHECK(collect(mark, v, PR_MAX) == 30);
    CHECK(!strcmp(last(), "POLLRATE;state=done;n=30;want=200;skipped=0;if=0;tb_hz=200000000"));
    reset();
    pr_command("200", 0, 1);
    pr_command("OFF", 0, 1);
    drain(0, 2);
    CHECK(!strcmp(last(), "POLLRATE;state=done;n=0;want=200;skipped=0;if=0;tb_hz=200000000"));
    n++;

    /* --- STOP (pr_cancel) discards a capture or a half-printed dump --- */
    reset();
    pr_command("100", 0, 1);
    t = 0;
    for (int i = 0; i < 101; i++) pr_report(0, 0, t += P, 1, 0);
    pr_poll(0); /* one PRD line out */
    pr_cancel();
    mark = nl;
    drain(0, 10);
    CHECK(nl == mark);
    CHECK(!pr_busy());
    n++;

    /* --- re-arming discards the previous capture --- */
    reset();
    pr_command("10", 0, 1);
    t = 0;
    for (int i = 0; i < 6; i++) pr_report(0, 0, t += P, 1, 0);
    pr_command("10", 0, 1);
    t += 50 * P; /* the gap before re-arming is not an interval */
    for (int i = 0; i < 11; i++) pr_report(0, 0, t += 2 * P, 1, 0);
    mark = nl;
    drain(0, 3);
    CHECK(collect(mark, v, PR_MAX) == 10);
    for (int i = 0; i < 10; i++) CHECK(v[i] == 2 * P);
    n++;

    /* --- full size: 4000 intervals at 8 kHz, idle gaps kept as they are (the page drops them),
     * a huge gap clamps to 32 bits --- */
    reset();
    pr_command("4000", 0, 1);
    t = 0;
    pr_report(0, 0, t, 1, 0);
    for (uint32_t i = 0; i < PR_MAX; i++) {
        t += i == 1000 ? TB_HZ / 4 : i == 3000 ? 30ull * TB_HZ : P;
        pr_report(0, 0, t, 1, 0);
    }
    mark = nl;
    drain(0, PR_MAX / PR_PER_LINE + 2);
    k = collect(mark, v, PR_MAX + 8);
    CHECK(k == PR_MAX);
    CHECK(v[1000] == TB_HZ / 4 && v[3000] == 0xffffffffu && v[3999] == P);
    CHECK(!strncmp(last(), "POLLRATE;state=done;n=4000;want=4000;", 37));
    n++;

    /* --- 4000 intervals of a high-bandwidth (2 x 1024 per microframe, "16 kHz") device: the
     * two reports of a microframe 18.5 us apart (a 1024-byte transaction is about 17.8 us on the
     * bus, plus the re-arm), then 106.5 us to the next microframe: every interval is kept as stamped (the mean is
     * 62.5 us; the page must not read the median as the period), and the dump still fits
     * one PRD line of 20 values within ctl.c's 256-byte line --- */
    reset();
    pr_command("4000", 0, 1);
    t = 0;
    pr_report(0, 0, t, 1, 0);
    const uint32_t a = 3700, uf = TB_HZ / 8000u; /* 18.5 us, 125 us */
    for (uint32_t i = 0; i < PR_MAX; i++) {
        t += i % 2 == 0 ? a : uf - a;
        pr_report(0, 0, t, 1, 0);
    }
    mark = nl;
    drain(0, PR_MAX / PR_PER_LINE + 2);
    k = collect(mark, v, PR_MAX + 8);
    CHECK(k == PR_MAX);
    uint64_t sum = 0;
    for (uint32_t i = 0; i < PR_MAX; i++) {
        CHECK(v[i] == (i % 2 == 0 ? a : uf - a));
        sum += v[i];
    }
    CHECK(sum == (uint64_t)PR_MAX * uf / 2); /* mean 62.5 us */
    CHECK(!strncmp(last(), "POLLRATE;state=done;n=4000;want=4000;skipped=0;", 47));
    n++;

    printf("test_pollrate: %d cases ok\n", n);
    return 0;
}
