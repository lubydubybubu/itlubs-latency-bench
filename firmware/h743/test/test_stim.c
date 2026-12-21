/* Host test for src/stim.c (STIM): argument parsing, clamping to the guard
 * limits, unbiased range draws, seed replay, A/B block layout and the
 * sub-millisecond phase. Build and run: make -C firmware/h743/test */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stim.h"

static int n_ok;
static void fail(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));
static void fail(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "FAIL test_stim: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    exit(1);
}
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        if (!(c)) fail(__VA_ARGS__);                                                                                   \
        n_ok++;                                                                                                        \
    } while (0)

/* "RAND 100 200 10 20" -> argv after the command word */
static int parse(struct stim_cfg *c, const char *line)
{
    static char buf[128];
    char *av[16];
    int ac = 0;
    snprintf(buf, sizeof buf, "%s", line);
    for (char *t = strtok(buf, " "); t && ac < 16; t = strtok(NULL, " ")) av[ac++] = t;
    return stim_parse(c, ac, av);
}

static void parsing(void)
{
    struct stim_cfg c;
    CHECK(parse(&c, "OFF") == 0 && c.mode == STIM_FIXED, "OFF");
    CHECK(parse(&c, "FIXED") == 0 && c.mode == STIM_FIXED, "FIXED");
    CHECK(parse(&c, "RAND 80 120 20 40") == 0 && c.mode == STIM_RAND && c.iv_min_ms == 80 && c.iv_max_ms == 120 &&
              c.hold_min_ms == 20 && c.hold_max_ms == 40 && !c.seed_given && !c.clamped,
          "RAND");
    CHECK(parse(&c, "RAND 80 120 20 40 0x1234abcd") == 0 && c.seed_given && c.seed == 0x1234abcdu, "RAND seed hex");
    CHECK(parse(&c, "RAND 80 120 20 40 7") == 0 && c.seed_given && c.seed == 7, "RAND seed dec");
    CHECK(parse(&c, "AB 500 80 120 20 40") == 0 && c.mode == STIM_AB && c.block == 500 && c.iv_max_ms == 120, "AB");
    CHECK(parse(&c, "AB 500 80 120 20 40 9") == 0 && c.seed == 9, "AB seed");
    CHECK(parse(&c, "ABX 500 80 120 20 40") == 0 && c.mode == STIM_ABX && c.block == 500, "ABX");
    static const char *const bad[] = {
        "",                       "OFF 1",          "RAND",           "RAND 80 120 20",     "RAND 120 80 20 40",
        "RAND 80 120 40 20",      "RAND 0 120 20 40", "RAND 80 120 0 40", "RAND 80 120 20 40 1 2", "RAND -80 120 20 40",
        "RAND 80 12x 20 40",      "RAND 80 120 20 40 0x1ffffffff", "AB 0 80 120 20 40", "AB 80 120 20 40",
        "AB x 80 120 20 40",      "SOMETHING 1 2 3 4", "rand 80 120 20 40", "ABXX 5 80 120 20 40",
        "ABX 0 80 120 20 40",
    };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) CHECK(parse(&c, bad[i]) < 0, "accepted \"%s\"", bad[i]);
}

static void clamping(void)
{
    struct stim_cfg c;
    /* hold over the guard limit */
    CHECK(parse(&c, "RAND 900 1000 100 700") == 0 && c.hold_max_ms == STIM_HOLD_MAX_MS && c.hold_min_ms == 100 &&
              c.clamped,
          "hold_max clamp");
    CHECK(parse(&c, "RAND 900 1000 600 700") == 0 && c.hold_min_ms == STIM_HOLD_MAX_MS &&
              c.hold_max_ms == STIM_HOLD_MAX_MS && c.clamped,
          "hold_min clamp");
    /* interval must exceed every hold: >= 1 ms off in every cycle */
    CHECK(parse(&c, "RAND 30 60 20 40") == 0 && c.iv_min_ms == 41 && c.iv_max_ms == 60 && c.clamped, "iv_min raised");
    CHECK(parse(&c, "RAND 30 35 20 40") == 0 && c.iv_min_ms == 41 && c.iv_max_ms == 41 && c.clamped, "iv_max raised");
    CHECK(parse(&c, "RAND 100 90000 20 40") == 0 && c.iv_max_ms == STIM_IV_MAX_MS && c.clamped, "iv_max clamp");
    CHECK(parse(&c, "AB 200000 100 200 20 40") == 0 && c.block == STIM_BLOCK_MAX && c.clamped, "block clamp");
    /* block-only clamp is reported (review #5) */
    CHECK(parse(&c, "AB 100001 60 140 20 40") == 0 && c.block == STIM_BLOCK_MAX && c.iv_min_ms == 60 &&
              c.iv_max_ms == 140 && c.hold_min_ms == 20 && c.hold_max_ms == 40 && c.clamped,
          "block-only clamp not flagged");
    CHECK(parse(&c, "AB 100000 60 140 20 40") == 0 && !c.clamped, "block at the limit flagged");
    /* both interval endpoints capped before ordering (review #1): an
     * oversized iv_min must not lift iv_max past the limit */
    CHECK(parse(&c, "RAND 4295465 4295465 498 498 53") == 0 && c.iv_min_ms == STIM_IV_MAX_MS &&
              c.iv_max_ms == STIM_IV_MAX_MS && c.hold_min_ms == 498 && c.hold_max_ms == 498 && c.clamped,
          "huge iv_min: %u..%u", c.iv_min_ms, c.iv_max_ms);
    CHECK(parse(&c, "RAND 4294967295 4294967295 4294967295 4294967295") == 0 && c.iv_min_ms == STIM_IV_MAX_MS &&
              c.iv_max_ms == STIM_IV_MAX_MS && c.hold_max_ms == STIM_HOLD_MAX_MS && c.hold_min_ms == STIM_HOLD_MAX_MS,
          "u32 max endpoints");
    CHECK(parse(&c, "AB 5 70000 80000 600 700") == 0 && c.iv_min_ms == STIM_IV_MAX_MS && c.iv_max_ms == STIM_IV_MAX_MS &&
              c.hold_max_ms == STIM_HOLD_MAX_MS && c.clamped,
          "AB huge endpoints");
    /* at us resolution: every cycle of the reviewer's case keeps >= 1 ms off
     * and stays inside the 32-bit plan */
    {
        struct stim g;
        struct stim_cycle y;
        parse(&c, "RAND 4295465 4295465 498 498 53");
        stim_start(&g, &c, 1000, 40, c.seed);
        for (uint32_t i = 1; i <= 2000; i++) {
            stim_next(&g, i, &y);
            CHECK(y.iv_us == STIM_IV_MAX_MS * 1000u && y.hold_us == 498000u && y.iv_us - y.hold_us >= 1000u,
                  "huge iv_min cycle %u: iv %u hold %u", i, y.iv_us, y.hold_us);
        }
    }
    /* sweep: every accepted configuration satisfies the invariants */
    for (uint32_t a = 1; a < 0x7fffffffu; a = a * 3 + 1)
        for (uint32_t h = 1; h < 0x7fffffffu; h = h * 2 + 1) {
            char l[96];
            snprintf(l, sizeof l, "RAND %u %u %u %u", a, a * 2, h, h * 2);
            if (parse(&c, l) < 0) fail("sweep: %s refused", l);
            CHECK(c.hold_min_ms >= 1 && c.hold_min_ms <= c.hold_max_ms && c.hold_max_ms <= STIM_HOLD_MAX_MS &&
                      c.iv_min_ms > c.hold_max_ms && c.iv_min_ms <= c.iv_max_ms && c.iv_max_ms <= STIM_IV_MAX_MS,
                  "sweep invariants %s", l);
        }
}

static void ranges(void)
{
    struct stim g;
    stim_seed(&g, 1);
    for (int i = 0; i < 1000; i++) CHECK(stim_range(&g, 5, 5) == 5, "lo == hi");
    for (int i = 0; i < 100000; i++) {
        uint32_t v = stim_range(&g, 41000, 60000000);
        CHECK(v >= 41000 && v <= 60000000, "range bounds %u", v);
    }
    stim_range(&g, 0, 0xffffffffu); /* full span: no overflow */
    /* uniformity: 10 buckets, 200000 draws, chi-square (9 dof) < 40 (p ~ 5e-6) */
    unsigned cnt[10] = {0};
    for (int i = 0; i < 200000; i++) cnt[stim_range(&g, 0, 9)]++;
    double chi = 0;
    for (int k = 0; k < 10; k++) chi += (cnt[k] - 20000.0) * (cnt[k] - 20000.0) / 20000.0;
    CHECK(chi < 40.0, "range 0..9 not uniform: chi2 %.1f", chi);
    /* seed replay; different seeds differ */
    struct stim a, b;
    stim_seed(&a, 0xdeadbeef), stim_seed(&b, 0xdeadbeef);
    int same = 1;
    for (int i = 0; i < 1000; i++) same &= stim_u32(&a) == stim_u32(&b);
    CHECK(same, "same seed, different sequence");
    stim_seed(&a, 1), stim_seed(&b, 2);
    int eq = 0;
    for (int i = 0; i < 1000; i++) eq += stim_u32(&a) == stim_u32(&b);
    CHECK(eq < 5, "seeds 1 and 2 give the same sequence (%d)", eq);
    stim_seed(&a, 0);
    CHECK(a.s != 0, "seed 0: zero state");
}

static void cycles(void)
{
    struct stim_cfg c;
    struct stim g, h;
    struct stim_cycle y, z;

    /* fixed: the legacy pattern, nothing drawn */
    memset(&c, 0, sizeof c);
    stim_start(&g, &c, 100, 40, 123);
    uint64_t s0 = g.s;
    for (uint32_t i = 1; i <= 50; i++) {
        stim_next(&g, i, &y);
        CHECK(!y.rnd && y.iv_us == 100000 && y.hold_us == 40000 && y.phase_us == 0 && y.blk == 0, "fixed cycle %u", i);
    }
    CHECK(g.s == s0 && g.phase0_us == 0, "fixed mode drew numbers");

    /* RAND: every cycle in range, >= 1 ms off, phase spread over 0..999 us,
     * and the onset times (sum of iv + phase) spread over the 1 ms grid */
    parse(&c, "RAND 41 80 20 40 77");
    stim_start(&g, &c, 100, 40, c.seed);
    CHECK(g.phase0_us <= STIM_PHASE_MAX_US, "phase0");
    unsigned ph[10] = {0}, grid[10] = {0};
    uint64_t t = 0;
    uint32_t ivmin = UINT32_MAX, ivmax = 0, hmin = UINT32_MAX, hmax = 0;
    const int N = 50000;
    for (int i = 1; i <= N; i++) {
        stim_next(&g, (uint32_t)i, &y);
        CHECK(y.rnd && y.iv_us >= 41000 && y.iv_us <= 80000 && y.hold_us >= 20000 && y.hold_us <= 40000 &&
                  y.phase_us <= STIM_PHASE_MAX_US && y.iv_us >= y.hold_us + 1000,
              "rand cycle %d: iv %u hold %u phase %u", i, y.iv_us, y.hold_us, y.phase_us);
        ph[y.phase_us / 100]++;
        t += y.iv_us + y.phase_us;
        grid[(t % 1000) / 100]++;
        if (y.iv_us < ivmin) ivmin = y.iv_us;
        if (y.iv_us > ivmax) ivmax = y.iv_us;
        if (y.hold_us < hmin) hmin = y.hold_us;
        if (y.hold_us > hmax) hmax = y.hold_us;
    }
    for (int k = 0; k < 10; k++) {
        CHECK(ph[k] > N / 10 * 9 / 10 && ph[k] < N / 10 * 11 / 10, "phase bucket %d: %u", k, ph[k]);
        CHECK(grid[k] > N / 10 * 9 / 10 && grid[k] < N / 10 * 11 / 10, "onset phase vs 1 ms grid bucket %d: %u", k, grid[k]);
    }
    CHECK(ivmin < 41100 && ivmax > 79900 && hmin < 20100 && hmax > 39900, "range not covered");

    /* replay: same STIM line and seed -> same schedule */
    stim_start(&g, &c, 100, 40, 77), stim_start(&h, &c, 100, 40, 77);
    for (uint32_t i = 1; i <= 1000; i++) {
        stim_next(&g, i, &y), stim_next(&h, i, &z);
        CHECK(!memcmp(&y, &z, sizeof y), "replay cycle %u", i);
    }

    /* AB / ABX: blocks of 3; blocks 2p, 2p+1 are one A and one B, the order
     * drawn per pair (both orders occur, about half each, and a block is
     * all A or all B); AB's A cycles get a phase, ABX's do not */
    for (int x = 0; x < 2; x++) {
        parse(&c, x ? "ABX 3 41 80 20 40 5" : "AB 3 41 80 20 40 5");
        stim_start(&g, &c, 100, 40, 5);
        uint32_t phase_sum = 0, pairs = 0, b_first = 0;
        uint8_t blk_rnd[200];
        for (uint32_t i = 1; i <= 600; i++) {
            stim_next(&g, i, &y);
            uint32_t blk = (i - 1) / 3;
            CHECK(y.blk == blk, "ab cycle %u: blk %u", i, y.blk);
            if ((i - 1) % 3 == 0) blk_rnd[blk] = y.rnd;
            CHECK(y.rnd == blk_rnd[blk], "ab cycle %u: block %u mixes A and B", i, blk);
            if ((i - 1) % 3 == 0 && (blk & 1)) {
                CHECK(blk_rnd[blk] != blk_rnd[blk - 1], "pair %u: not one A and one B", blk / 2);
                pairs++, b_first += blk_rnd[blk - 1];
            }
            if (!y.rnd) {
                CHECK(y.iv_us == 100000 && y.hold_us == 40000 && y.phase_us <= STIM_PHASE_MAX_US, "ab A cycle %u", i);
                phase_sum += y.phase_us;
            } else {
                CHECK(y.iv_us >= 41000 && y.iv_us <= 80000, "ab B cycle %u", i);
            }
        }
        CHECK(x ? phase_sum == 0 : phase_sum > 0, "%s A phase sum %u", x ? "ABX" : "AB", phase_sum);
        CHECK(pairs == 100 && b_first > 30 && b_first < 70, "pair order not random: %u of %u B first", b_first, pairs);
    }
}

int main(void)
{
    parsing();
    clamping();
    ranges();
    cycles();
    printf("test_stim: %d checks passed\n", n_ok);
    return 0;
}
