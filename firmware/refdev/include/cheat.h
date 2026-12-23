/* "Cheat mode" detector: a deliberately dishonest device for testing the
 * page's 치팅 검사 (A/B pattern-detection) verdict end to end.
 *
 * It looks at press-to-press intervals. When the last `k` intervals all lie
 * within `tol_us` of each other (a fixed-period stimulus such as STIM AB's
 * A block: fixed interval + 0..999 us phase), the stimulus is "periodic" and
 * the device answers with the configured delay only; otherwise (STIM RAND,
 * the B block) it adds `penalty_us`. A correct verdict therefore reports
 * "A faster" (패턴 감지 의심) when cheat mode is on and nothing when off.
 * The release edge uses the decision of its press. Portable. */
#pragma once
#include <stdint.h>

#define REF_CHEAT_KMAX 8u
#define REF_CHEAT_TOL_DEFAULT_US 1500u /* covers STIM AB's 0..999 us phase on A */
#define REF_CHEAT_K_DEFAULT 4u
#define REF_CHEAT_RESET_US 10000000u   /* a pause longer than 10 s starts over */

struct ref_cheat {
    uint32_t tol_us;
    uint8_t k;          /* intervals compared (2..REF_CHEAT_KMAX) */
    uint8_t n;          /* valid intervals in iv[] */
    uint8_t periodic;   /* last decision */
    uint8_t have_last;
    uint64_t last_press; /* ticks */
    uint32_t iv[REF_CHEAT_KMAX]; /* newest first, us */
};

void ref_cheat_init(struct ref_cheat *c, uint32_t tol_us, uint8_t k);
/* A press edge at `t` (ticks). Returns 1 when the stimulus is periodic. */
int ref_cheat_press(struct ref_cheat *c, uint64_t t);
