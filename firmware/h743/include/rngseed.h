/* Seed from the STM32H7 hardware RNG with its error recovery (RM0433, RNG
 * "Error management"). Pure C, no HAL: main.c passes register accessors for
 * RNG->CR/SR/DR, the host test (test/test_rngseed.c) a simulated RNG.
 *
 * A seed or clock error latches SEIS / CEIS in RNG_SR until software clears
 * it, and after a seed error the output pipeline holds stale words. So before
 * every attempt a latched error is cleared and, after a seed error, the
 * pipeline is flushed (12 DR reads) and the RNG restarted (RNGEN 0 -> 1) if
 * the seed error is still flagged; an attempt that times out is followed by a
 * restart before the next one. A fault that has gone away therefore never
 * keeps later runs on the fallback seed. Bounded: RNGSEED_TRIES attempts of at
 * most `timeout` ticks each, then the caller falls back (TIM2 + UID). */
#pragma once
#include <stdint.h>

enum { RNGSEED_CR, RNGSEED_SR, RNGSEED_DR };
#define RNGSEED_CR_RNGEN (1u << 2)
#define RNGSEED_SR_DRDY (1u << 0)
#define RNGSEED_SR_CECS (1u << 1)
#define RNGSEED_SR_SECS (1u << 2)
#define RNGSEED_SR_CEIS (1u << 5)
#define RNGSEED_SR_SEIS (1u << 6)
#define RNGSEED_TRIES 3
#define RNGSEED_FLUSH 12 /* words read out to clear the pipeline after a seed error */

struct rngseed_port {
    uint32_t (*rd)(int reg);
    void (*wr)(int reg, uint32_t v);
    uint64_t (*now)(void);
    uint64_t timeout; /* ticks per attempt (target: 1 ms) */
};

/* 1 and *out = a nonzero hardware word, or 0 (caller falls back). */
int rngseed_hw(const struct rngseed_port *p, uint32_t *out);
