#include "cheat.h"

#include <string.h>

#include "refdev.h"

void ref_cheat_init(struct ref_cheat *c, uint32_t tol_us, uint8_t k)
{
    memset(c, 0, sizeof *c);
    if (k < 2) k = 2;
    if (k > REF_CHEAT_KMAX) k = REF_CHEAT_KMAX;
    c->tol_us = tol_us;
    c->k = k;
}

int ref_cheat_press(struct ref_cheat *c, uint64_t t)
{
    if (c->have_last && t > c->last_press) {
        uint64_t d = (t - c->last_press) / REF_TICKS_PER_US;
        if (d > REF_CHEAT_RESET_US) {
            c->n = 0;
        } else {
            memmove(c->iv + 1, c->iv, (REF_CHEAT_KMAX - 1) * sizeof c->iv[0]);
            c->iv[0] = (uint32_t)d;
            if (c->n < REF_CHEAT_KMAX) c->n++;
        }
    } else {
        c->n = 0;
    }
    c->last_press = t;
    c->have_last = 1;
    c->periodic = 0;
    if (c->n >= c->k) {
        uint32_t lo = c->iv[0], hi = c->iv[0];
        for (uint8_t i = 1; i < c->k; i++) {
            if (c->iv[i] < lo) lo = c->iv[i];
            if (c->iv[i] > hi) hi = c->iv[i];
        }
        c->periodic = hi - lo <= c->tol_us;
    }
    return c->periodic;
}
