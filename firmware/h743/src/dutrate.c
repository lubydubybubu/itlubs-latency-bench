/* DUTRATE telemetry scheduling: see dutrate.h. No HAL. */
#include "dutrate.h"

void dutrate_reset(struct dutrate_sched *s) { s->pending = 0, s->next = 0; }

void dutrate_mark(struct dutrate_sched *s, uint32_t have) { s->pending |= have; }

int dutrate_service(struct dutrate_sched *s, int nif, int (*busy)(void *ctx), void (*send)(void *ctx, int i),
                    void *ctx)
{
    if (nif <= 0) {
        s->pending = 0;
        return 0;
    }
    if (nif < 32) s->pending &= (1u << nif) - 1u;
    if (s->next >= nif) s->next = 0;
    int sent = 0;
    while (s->pending && !busy(ctx)) {
        int i = s->next;
        while (!(s->pending & (1u << i))) i = (i + 1) % nif;
        s->pending &= ~(1u << i);
        s->next = (uint8_t)((i + 1) % nif);
        send(ctx, i);
        sent++;
    }
    return sent;
}
