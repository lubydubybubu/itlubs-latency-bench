/* Host test for the DUTRATE telemetry scheduling (src/dutrate.c, linked unchanged).
 * Build and run: make -C firmware/h743/test
 *
 * The CDC is modelled like the board's: a sent line is an asynchronous transfer, so the CDC
 * is busy right after a send until the test clears it between main-loop passes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dutrate.h"

static int n;
#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "FAIL %s:%d (case %d): %s\n", __FILE__, __LINE__, n, #cond); \
            exit(1);                                                                   \
        }                                                                              \
    } while (0)

struct cdc {
    int busy;
    int sent[8]; /* lines per interface */
    int order[64], no;
};

static int busy(void *ctx) { return ((struct cdc *)ctx)->busy; }

static void send(void *ctx, int i)
{
    struct cdc *c = ctx;
    CHECK(!c->busy);
    c->sent[i]++;
    if (c->no < 64) c->order[c->no++] = i;
    c->busy = 1; /* asynchronous transfer in flight */
}

int main(void)
{
    struct dutrate_sched s;
    struct cdc c;

    /* 1: two active interfaces, CDC idle at the deadline: interface 0 goes out and the CDC is
     * busy; interface 1 stays pending through busy passes and goes out when the CDC frees */
    n = 1;
    memset(&c, 0, sizeof c);
    dutrate_reset(&s);
    dutrate_mark(&s, 0x3);
    CHECK(dutrate_service(&s, 2, busy, send, &c) == 1);
    CHECK(c.sent[0] == 1 && c.sent[1] == 0);
    for (int p = 0; p < 5; p++) CHECK(dutrate_service(&s, 2, busy, send, &c) == 0); /* still busy */
    CHECK(c.sent[1] == 0 && s.pending == 0x2);
    c.busy = 0; /* transfer done */
    CHECK(dutrate_service(&s, 2, busy, send, &c) == 1);
    CHECK(c.sent[1] == 1 && s.pending == 0);
    c.busy = 0;
    CHECK(dutrate_service(&s, 2, busy, send, &c) == 0); /* nothing owed until the next deadline */

    /* 2: the CDC frees only once per second, just at the deadline (the old loop restarted at
     * interface 0 each time and interface 1 never got a line): both get a line every other
     * second, alternating */
    n = 2;
    memset(&c, 0, sizeof c);
    dutrate_reset(&s);
    for (int sec = 0; sec < 10; sec++) {
        dutrate_mark(&s, 0x3);
        c.busy = 0;
        dutrate_service(&s, 2, busy, send, &c);
        for (int p = 0; p < 100; p++) dutrate_service(&s, 2, busy, send, &c); /* busy rest of the second */
    }
    CHECK(c.sent[0] == 5 && c.sent[1] == 5);
    for (int k = 1; k < c.no; k++) CHECK(c.order[k] != c.order[k - 1]);

    /* 3: busy clears between passes, three interfaces of which one has nothing measured:
     * one line per pass, every active interface served within the second, none twice */
    n = 3;
    memset(&c, 0, sizeof c);
    dutrate_reset(&s);
    for (int sec = 0; sec < 4; sec++) {
        dutrate_mark(&s, 0x5); /* interfaces 0 and 2 */
        for (int p = 0; p < 6; p++) {
            dutrate_service(&s, 3, busy, send, &c);
            c.busy = 0;
        }
        CHECK(s.pending == 0);
    }
    CHECK(c.sent[0] == 4 && c.sent[1] == 0 && c.sent[2] == 4);

    /* 4: three pending interfaces, busy clearing after every pass: one line per pass in
     * round-robin order from the interface after the last one sent */
    n = 4;
    memset(&c, 0, sizeof c);
    dutrate_reset(&s);
    dutrate_mark(&s, 0x1);
    CHECK(dutrate_service(&s, 3, busy, send, &c) == 1); /* 0 sent, next = 1 */
    c.busy = 0;
    dutrate_mark(&s, 0x7);
    for (int k = 0; k < 3; k++) {
        CHECK(dutrate_service(&s, 3, busy, send, &c) == 1);
        c.busy = 0;
    }
    CHECK(c.no == 4 && c.order[1] == 1 && c.order[2] == 2 && c.order[3] == 0);

    /* 5: device change: fewer interfaces drop their pending bits; reset clears everything */
    n = 5;
    memset(&c, 0, sizeof c);
    dutrate_reset(&s);
    dutrate_mark(&s, 0xc);
    c.busy = 0;
    CHECK(dutrate_service(&s, 2, busy, send, &c) == 0 && s.pending == 0);
    dutrate_mark(&s, 0x3);
    dutrate_reset(&s);
    CHECK(dutrate_service(&s, 2, busy, send, &c) == 0);
    CHECK(dutrate_service(&s, 0, busy, send, &c) == 0);

    printf("test_dutrate: all cases pass\n");
    return 0;
}
