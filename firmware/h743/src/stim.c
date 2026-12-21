/* Stimulus timing (see stim.h). No HAL. */
#include "stim.h"

#include <stdlib.h>
#include <string.h>

static int parse_u32(const char *s, int base, uint32_t *v)
{
    if (!s || !*s || *s == '-' || *s == '+') return -1;
    char *end;
    unsigned long long x = strtoull(s, &end, base);
    if (*end || x > 0xffffffffull) return -1;
    *v = (uint32_t)x;
    return 0;
}

const char *stim_mode_name(uint8_t mode)
{
    return mode == STIM_RAND ? "rand" : mode == STIM_AB ? "ab" : mode == STIM_ABX ? "abx" : "fixed";
}

void stim_clamp(struct stim_cfg *c)
{
    uint32_t hmin = c->hold_min_ms, hmax = c->hold_max_ms, imin = c->iv_min_ms, imax = c->iv_max_ms, blk = c->block;
    if (c->mode == STIM_FIXED) return;
    /* every endpoint is capped first, then ordered: nothing derived from an
     * uncapped value (iv_min 4295465 would otherwise raise iv_max past the
     * limit and wrap the 32-bit microsecond plan) */
    if (hmin < 1) hmin = 1;
    if (hmin > STIM_HOLD_MAX_MS) hmin = STIM_HOLD_MAX_MS;
    if (hmax > STIM_HOLD_MAX_MS) hmax = STIM_HOLD_MAX_MS;
    if (imin > STIM_IV_MAX_MS) imin = STIM_IV_MAX_MS;
    if (imax > STIM_IV_MAX_MS) imax = STIM_IV_MAX_MS;
    if (hmin > hmax) hmin = hmax;
    if (imin <= hmax) imin = hmax + 1; /* every cycle keeps >= 1 ms off; hmax + 1 <= 499 < STIM_IV_MAX_MS */
    if (imin > imax) imax = imin;
    if ((c->mode == STIM_AB || c->mode == STIM_ABX) && blk > STIM_BLOCK_MAX) blk = STIM_BLOCK_MAX;
    if (hmin != c->hold_min_ms || hmax != c->hold_max_ms || imin != c->iv_min_ms || imax != c->iv_max_ms ||
        blk != c->block)
        c->clamped = 1;
    c->hold_min_ms = hmin, c->hold_max_ms = hmax, c->iv_min_ms = imin, c->iv_max_ms = imax, c->block = blk;
}

int stim_parse(struct stim_cfg *c, int argc, char *const *argv)
{
    memset(c, 0, sizeof(*c));
    if (argc < 1 || !argv[0]) return -1;
    if (!strcmp(argv[0], "OFF") || !strcmp(argv[0], "FIXED")) return argc == 1 ? 0 : -1;
    int i = 1;
    if (!strcmp(argv[0], "RAND")) {
        c->mode = STIM_RAND;
    } else if (!strcmp(argv[0], "AB") || !strcmp(argv[0], "ABX")) {
        c->mode = argv[0][2] ? STIM_ABX : STIM_AB;
        if (argc < 2 || parse_u32(argv[1], 10, &c->block) || c->block < 1) return -1;
        i = 2;
    } else {
        return -1;
    }
    if (argc != i + 4 && argc != i + 5) return -1;
    if (parse_u32(argv[i], 10, &c->iv_min_ms) || parse_u32(argv[i + 1], 10, &c->iv_max_ms) ||
        parse_u32(argv[i + 2], 10, &c->hold_min_ms) || parse_u32(argv[i + 3], 10, &c->hold_max_ms))
        return -1;
    if (c->iv_min_ms < 1 || c->hold_min_ms < 1 || c->iv_min_ms > c->iv_max_ms || c->hold_min_ms > c->hold_max_ms)
        return -1;
    if (argc == i + 5) {
        if (parse_u32(argv[i + 4], 0, &c->seed)) return -1;
        c->seed_given = 1;
    }
    stim_clamp(c);
    return 0;
}

static uint64_t splitmix64(uint64_t x)
{
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

void stim_seed(struct stim *g, uint32_t seed)
{
    g->s = splitmix64(seed);
    if (!g->s) g->s = 0x9e3779b97f4a7c15ull;
}

uint32_t stim_u32(struct stim *g)
{
    uint64_t x = g->s;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    g->s = x;
    return (uint32_t)((x * 0x2545f4914f6cdd1dull) >> 32);
}

uint32_t stim_range(struct stim *g, uint32_t lo, uint32_t hi)
{
    uint64_t span = (uint64_t)hi - lo + 1; /* 1 .. 2^32 */
    uint32_t x = stim_u32(g);
    if (span > 0xffffffffull) return x;
    uint64_t m = (uint64_t)x * span;
    uint32_t l = (uint32_t)m;
    if (l < span) {
        uint32_t t = (uint32_t)((0x100000000ull - span) % span);
        while (l < t) {
            x = stim_u32(g);
            m = (uint64_t)x * span;
            l = (uint32_t)m;
        }
    }
    return lo + (uint32_t)(m >> 32);
}

void stim_start(struct stim *g, const struct stim_cfg *c, uint32_t fixed_iv_ms, uint32_t fixed_hold_ms, uint32_t seed)
{
    memset(g, 0, sizeof(*g));
    g->c = *c;
    g->c.seed = seed;
    /* ctl.c refuses intervals over CTL_MAX_INTERVAL_MS; saturate anyway so
     * the microsecond plan can never wrap */
    if (fixed_iv_ms > CTL_MAX_INTERVAL_MS) fixed_iv_ms = CTL_MAX_INTERVAL_MS;
    if (fixed_hold_ms > CTL_MAX_INTERVAL_MS) fixed_hold_ms = CTL_MAX_INTERVAL_MS;
    g->fixed_iv_us = fixed_iv_ms * 1000u;
    g->fixed_hold_us = fixed_hold_ms * 1000u;
    stim_seed(g, seed);
    if (c->mode != STIM_FIXED) g->phase0_us = stim_range(g, 0, STIM_PHASE_MAX_US);
}

void stim_next(struct stim *g, uint32_t index, struct stim_cycle *o)
{
    memset(o, 0, sizeof(*o));
    int ab = g->c.mode == STIM_AB || g->c.mode == STIM_ABX;
    if (ab && g->c.block) {
        o->blk = (index - 1) / g->c.block;
        /* blocks 2p and 2p+1 form pair p: one A and one B, the order drawn
         * at the pair's first cycle (randomized pairs: STIMULUS.md) */
        if ((index - 1) % g->c.block == 0 && !(o->blk & 1)) g->b_first = (uint8_t)stim_range(g, 0, 1);
        o->rnd = (uint8_t)((o->blk & 1) ^ g->b_first);
    }
    if (g->c.mode == STIM_RAND) o->rnd = 1;
    if (!o->rnd) {
        o->iv_us = g->fixed_iv_us;
        o->hold_us = g->fixed_hold_us;
        /* AB: the A pattern keeps its interval and hold but not its phase
         * against the 1 ms USB frame grid (ABX: exact legacy pattern) */
        if (g->c.mode == STIM_AB) o->phase_us = stim_range(g, 0, STIM_PHASE_MAX_US);
        return;
    }
    o->iv_us = stim_range(g, g->c.iv_min_ms * 1000u, g->c.iv_max_ms * 1000u);
    o->hold_us = stim_range(g, g->c.hold_min_ms * 1000u, g->c.hold_max_ms * 1000u);
    o->phase_us = stim_range(g, 0, STIM_PHASE_MAX_US);
}
