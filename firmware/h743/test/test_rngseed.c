/* Host test for src/rngseed.c on a simulated STM32H7 RNG: a seed or clock
 * fault falls back within a bounded time; once the fault is gone the next
 * call clears the latched SEIS / CEIS, runs the recovery sequence and gets a
 * hardware word again (it must not stay on the fallback). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rngseed.h"

static int n_ok;
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            fprintf(stderr, "FAIL test_rngseed: ");                                                                    \
            fprintf(stderr, __VA_ARGS__);                                                                              \
            fprintf(stderr, "\n");                                                                                     \
            exit(1);                                                                                                   \
        }                                                                                                              \
        n_ok++;                                                                                                        \
    } while (0)

/* Simulated RNG (RM0433 behaviour as far as the recovery needs it):
 * - seed_fault / clock_fault: the cause (SECS / CECS current status);
 * - SEIS / CEIS latch while the cause is present, cleared only by writing 0;
 * - after a seed error the pipeline is stale: no DRDY until SEIS is clear
 *   and either 12 words were read out or RNGEN was toggled. */
static struct {
    int seed_fault, clock_fault;
    uint32_t cr, latched;
    int stale, flushed;
    uint32_t next;
    uint64_t t;
    int dr_reads, restarts;
} r;

static void update(void)
{
    if (r.seed_fault && (r.cr & RNGSEED_CR_RNGEN)) r.latched |= RNGSEED_SR_SEIS, r.stale = 1, r.flushed = 0;
    if (r.clock_fault) r.latched |= RNGSEED_SR_CEIS;
}
static int ready(void)
{
    return (r.cr & RNGSEED_CR_RNGEN) && !r.seed_fault && !r.clock_fault && !(r.latched & RNGSEED_SR_SEIS) && !r.stale;
}
static uint32_t rd(int reg)
{
    r.t++;
    update();
    if (reg == RNGSEED_CR) return r.cr;
    if (reg == RNGSEED_SR)
        return r.latched | (r.seed_fault ? RNGSEED_SR_SECS : 0) | (r.clock_fault ? RNGSEED_SR_CECS : 0) |
               (ready() ? RNGSEED_SR_DRDY : 0);
    r.dr_reads++;
    if (r.stale && !(r.latched & RNGSEED_SR_SEIS) && !r.seed_fault && ++r.flushed >= RNGSEED_FLUSH) r.stale = 0;
    if (!ready()) return 0;
    r.next = r.next * 1664525u + 1013904223u;
    return r.next | 1u;
}
static void wr(int reg, uint32_t v)
{
    r.t++;
    if (reg == RNGSEED_CR) {
        if (!(r.cr & RNGSEED_CR_RNGEN) && (v & RNGSEED_CR_RNGEN)) {
            r.restarts++;
            if (!(r.latched & RNGSEED_SR_SEIS)) r.stale = 0;
        }
        r.cr = v;
    } else if (reg == RNGSEED_SR) {
        r.latched &= v | ~(RNGSEED_SR_SEIS | RNGSEED_SR_CEIS); /* rc_w0 */
    }
    update();
}
static uint64_t now(void) { return ++r.t; }

static const struct rngseed_port port = {rd, wr, now, 1000};
/* ticks one call may take: every attempt is bounded by the timeout plus the recovery accesses */
#define BOUND ((uint64_t)RNGSEED_TRIES * (port.timeout + 100))

static int call(uint32_t *v, uint64_t *took)
{
    uint64_t t0 = r.t;
    int hw = rngseed_hw(&port, v);
    *took = r.t - t0;
    return hw;
}

int main(void)
{
    uint32_t v;
    uint64_t took;

    /* healthy */
    memset(&r, 0, sizeof r);
    r.next = 7;
    CHECK(call(&v, &took) == 1 && v != 0, "healthy: no word");
    CHECK(r.cr & RNGSEED_CR_RNGEN, "RNGEN not set");

    /* seed fault: bounded fallback, SEIS stays latched while the cause lasts */
    r.seed_fault = 1;
    CHECK(call(&v, &took) == 0, "seed fault gave a word");
    CHECK(took <= BOUND, "seed fault took %llu ticks", (unsigned long long)took);
    CHECK(r.latched & RNGSEED_SR_SEIS, "SEIS not latched");
    CHECK(call(&v, &took) == 0 && took <= BOUND, "persistent seed fault");
    /* fault gone, flag still latched: the next call recovers */
    r.seed_fault = 0;
    CHECK(r.latched & RNGSEED_SR_SEIS, "SEIS cleared by itself");
    int restarts = r.restarts;
    CHECK(call(&v, &took) == 1 && v != 0, "no recovery after the seed fault cleared");
    CHECK(!(r.latched & (RNGSEED_SR_SEIS | RNGSEED_SR_CEIS)), "flags still latched");
    CHECK(r.dr_reads >= RNGSEED_FLUSH, "pipeline not flushed");
    CHECK(call(&v, &took) == 1, "second healthy call");
    (void)restarts;

    /* clock fault, then healthy */
    r.clock_fault = 1;
    CHECK(call(&v, &took) == 0 && took <= BOUND, "clock fault");
    CHECK(r.latched & RNGSEED_SR_CEIS, "CEIS not latched");
    r.clock_fault = 0;
    CHECK(call(&v, &took) == 1 && !(r.latched & RNGSEED_SR_CEIS), "no recovery after the clock fault cleared");

    /* seed fault that clears only with a restart (stale pipeline, flush
     * blocked by a fault lasting through the flush): RNGEN toggled */
    memset(&r, 0, sizeof r);
    r.next = 9;
    r.cr = RNGSEED_CR_RNGEN;
    r.latched = RNGSEED_SR_SEIS;
    r.stale = 1;
    r.flushed = -1000; /* flushing alone cannot clear it */
    CHECK(call(&v, &took) == 1 && r.restarts >= 1, "restart path: hw %d restarts %d", r.stale, r.restarts);

    /* RNG disabled at entry (as after reset): enabled and used */
    memset(&r, 0, sizeof r);
    r.next = 11;
    CHECK(call(&v, &took) == 1, "RNG off at entry");

    printf("test_rngseed: %d checks passed\n", n_ok);
    return 0;
}
