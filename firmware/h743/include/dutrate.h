/* DUTRATE telemetry scheduling (pure C, host-tested in test_dutrate).
 *
 * Once a second every interface that measured report intervals becomes
 * pending. A DUTRATE line is an asynchronous CDC transfer and telemetry never
 * waits for a busy CDC, so one pass usually sends one line and the rest stay
 * pending: later passes send them as the CDC frees, round-robin from the
 * interface after the last one sent. Restarting at interface 0 on every
 * deadline would let interface 0 take the only free slot each second and
 * starve the others. */
#pragma once
#include <stdint.h>

struct dutrate_sched {
    uint32_t pending; /* bit i: interface i owes a DUTRATE line */
    uint8_t next;     /* round-robin start */
};

void dutrate_reset(struct dutrate_sched *s);
/* deadline: mark the interfaces in `have` (bit i = interface i has intervals) pending */
void dutrate_mark(struct dutrate_sched *s, uint32_t have);
/* send pending lines while busy(ctx) is 0; send(ctx, i) writes interface i's
 * line. Interfaces at or above nif are dropped. Returns lines sent. */
int dutrate_service(struct dutrate_sched *s, int nif, int (*busy)(void *ctx), void (*send)(void *ctx, int i),
                    void *ctx);
