/* Stimulus timing for CLICKRUN / SOLRUN: the legacy fixed pattern, a
 * randomized one, or A/B blocks of both (STIM command, ctl.c). Pure C, no
 * HAL: the host test (test/test_stim.c, test_ctl.c) links this file unchanged.
 *
 * Why. A fixed interval and hold is exactly the repetitive pattern a device
 * could recognize as "a benchmark" and answer with a faster mode, and with a
 * whole-millisecond interval the onset can phase-lock to the DUT's USB
 * polling, so latency is no longer U(0, T) over one poll period and the page's
 * 실 폴링레이트 estimate 1e6 / (sqrt(12) * sigma) is wrong. Randomized cycles
 * draw interval, hold and a sub-millisecond phase per cycle.
 *
 * Reproducible. The seed comes from the STM32H7 hardware RNG (main.c
 * port_rng_seed; fallback: TIM2 + UID mixed) or from the STIM line, and is
 * echoed in RUN and DONE. Every draw comes from xorshift64* seeded with
 * splitmix64(seed), in a fixed order: run start draws one phase (all modes
 * but FIXED); in AB/ABX the first cycle of every block pair first draws the
 * pair's order (0..1); then each randomized cycle draws interval, hold, phase
 * (in that order), an AB "A" cycle draws its phase only, FIXED and ABX "A"
 * cycles draw nothing. The same seed and STIM line replay the same schedule.
 *
 * A/B (pattern-detection check, firmware/h743/STIMULUS.md). Blocks of
 * `block` cycles; blocks 2p and 2p+1 are pair p, one A and one B in a random
 * order drawn per pair (b_first), so the page can test A against B over
 * independent randomized pairs. A = the run's own interval and hold; B = RAND. AB gives A a random 0..999 us phase per cycle
 * (the millisecond pattern stays, the lock to the USB frame grid goes, so A
 * and B latency spreads are comparable); ABX keeps A exactly the legacy
 * pattern (phase 0).
 *
 * Safe. Ranges are clamped to the limits the fixed forms enforce: hold
 * 1..STIM_HOLD_MAX_MS (500 ms actuator guard - 2 ms margin; the solenoid and
 * MARKER, which mirrors the closer, are guarded outputs), interval
 * <= STIM_IV_MAX_MS and interval_min > hold_max, so every cycle keeps an off
 * gap of at least 1 ms (the duty the fixed SOLRUN form allows at most). */
#pragma once
#include <stdint.h>

#include "ctl.h"

enum { STIM_FIXED = 0, STIM_RAND = 1, STIM_AB = 2, STIM_ABX = 3 };

#define STIM_HOLD_MAX_MS (CTL_MAX_ON_MS - CTL_GUARD_MARGIN_MS) /* 498 */
#define STIM_IV_MAX_MS CTL_MAX_INTERVAL_MS /* 60000: every plan fits 32-bit us */
#define STIM_PHASE_MAX_US 999u /* phase offset U(0..999) us, so onsets never sit on a 1 ms grid */
#define STIM_BLOCK_MAX 100000u

struct stim_cfg {
    uint8_t mode;       /* STIM_* */
    uint8_t clamped;    /* a range was moved inside the limits */
    uint8_t seed_given; /* seed from the STIM line, else port_rng_seed() at run start */
    uint32_t block;     /* AB/ABX: cycles per block; blocks 2p, 2p+1 = one A and one B, random order */
    uint32_t iv_min_ms, iv_max_ms, hold_min_ms, hold_max_ms;
    uint32_t seed;
};

/* One cycle's plan. iv_us + phase_us = actuator-on to the next actuator-on;
 * hold_us = commanded on time. */
struct stim_cycle {
    uint8_t rnd;  /* 0 fixed interval/hold (A), 1 randomized (B) */
    uint32_t blk; /* block index (AB), 0 otherwise */
    uint32_t iv_us, hold_us, phase_us;
};

struct stim {
    struct stim_cfg c;
    uint64_t s;                       /* xorshift64* state, never 0 */
    uint32_t fixed_iv_us, fixed_hold_us;
    uint32_t phase0_us;               /* random delay before the first cycle (RAND, AB) */
    uint8_t b_first;                  /* AB/ABX: the current block pair runs B, then A */
};

/* STIM argument list after the command word -> c. 0 ok, -1 bad arguments.
 *   OFF | FIXED
 *   RAND <iv_min_ms> <iv_max_ms> <hold_min_ms> <hold_max_ms> [seed]
 *   AB | ABX <block> <iv_min_ms> <iv_max_ms> <hold_min_ms> <hold_max_ms> [seed]
 * Numbers are decimal (seed also 0x hex, 32 bits); min <= max is required,
 * values outside the limits (block included) are clamped (stim_clamp) and
 * c->clamped set. */
int stim_parse(struct stim_cfg *c, int argc, char *const *argv);
void stim_clamp(struct stim_cfg *c);
const char *stim_mode_name(uint8_t mode);

void stim_seed(struct stim *g, uint32_t seed);
uint32_t stim_u32(struct stim *g);
/* uniform on [lo, hi] (inclusive), unbiased (Lemire); lo == hi still draws once */
uint32_t stim_range(struct stim *g, uint32_t lo, uint32_t hi);

/* Start a run: fixed interval/hold from CLICKRUN/SOLRUN, c already clamped. */
void stim_start(struct stim *g, const struct stim_cfg *c, uint32_t fixed_iv_ms, uint32_t fixed_hold_ms, uint32_t seed);
/* Plan of cycle `index` (1-based, called once per cycle in order). */
void stim_next(struct stim *g, uint32_t index, struct stim_cycle *out);
