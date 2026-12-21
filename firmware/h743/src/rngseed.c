/* Hardware RNG seed with error recovery (rngseed.h). No HAL. */
#include "rngseed.h"

#define ERRS (RNGSEED_SR_SEIS | RNGSEED_SR_CEIS)

/* SR's SEIS / CEIS are rc_w0: writing 0 clears, writing 1 leaves them. */
static void clear_flags(const struct rngseed_port *p, uint32_t bits) { p->wr(RNGSEED_SR, ~bits); }

static void restart(const struct rngseed_port *p)
{
    uint32_t cr = p->rd(RNGSEED_CR);
    p->wr(RNGSEED_CR, cr & ~RNGSEED_CR_RNGEN);
    p->wr(RNGSEED_CR, cr | RNGSEED_CR_RNGEN);
}

/* Clear what is latched and run the recovery sequence for it. */
static void recover(const struct rngseed_port *p, uint32_t sr)
{
    if (sr & RNGSEED_SR_CEIS) clear_flags(p, RNGSEED_SR_CEIS); /* clock error: recovers once the clock is back */
    if (sr & RNGSEED_SR_SEIS) {
        clear_flags(p, RNGSEED_SR_SEIS);
        for (int i = 0; i < RNGSEED_FLUSH; i++) (void)p->rd(RNGSEED_DR); /* stale pipeline */
        if (p->rd(RNGSEED_SR) & (RNGSEED_SR_SEIS | RNGSEED_SR_SECS)) {
            clear_flags(p, RNGSEED_SR_SEIS);
            restart(p);
        }
    }
}

int rngseed_hw(const struct rngseed_port *p, uint32_t *out)
{
    *out = 0;
    p->wr(RNGSEED_CR, p->rd(RNGSEED_CR) | RNGSEED_CR_RNGEN);
    for (int k = 0; k < RNGSEED_TRIES; k++) {
        uint32_t sr = p->rd(RNGSEED_SR);
        if (sr & ERRS) recover(p, sr);
        if (k > 0) restart(p); /* the last attempt gave nothing: restart the RNG as well */
        uint64_t t0 = p->now();
        while (p->now() - t0 < p->timeout) {
            sr = p->rd(RNGSEED_SR);
            if (sr & (ERRS | RNGSEED_SR_SECS | RNGSEED_SR_CECS)) break; /* this attempt failed */
            if (sr & RNGSEED_SR_DRDY) {
                uint32_t v = p->rd(RNGSEED_DR);
                /* a word read while a seed error came up is not trusted */
                if (v && !(p->rd(RNGSEED_SR) & ERRS)) {
                    *out = v;
                    return 1;
                }
                break;
            }
        }
    }
    return 0;
}
