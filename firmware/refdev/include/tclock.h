/* Timestamp math for the 16-bit TIM1 extended to 64 bits. Portable. */
#pragma once
#include <stdint.h>
#include "refdev.h"

/* Extended "now" from a consistent read (interrupts off or inside a TIM1/USB
 * ISR, which never nest): ovf = software overflow count, cnt = TIM1->CNT,
 * uif = update flag still pending (the wrap happened, its ISR has not run).
 * Read order: ovf, CNT, then UIF. A pending UIF with a small CNT means the
 * wrap came before the CNT read and is not yet counted; a pending UIF with a
 * large CNT means CNT was read just before the wrap. */
static inline uint64_t tclock_extend(uint32_t ovf, uint16_t cnt, int uif)
{
    if (uif && cnt < 0x8000u) ovf++;
    return ((uint64_t)ovf << 16) | cnt;
}

/* A 16-bit capture taken at most one timer period (455 us) before `now`:
 * the latest 64-bit time <= now whose low 16 bits equal ccr. No overflow
 * race: it only needs the capture to be serviced within one period. */
static inline uint64_t tclock_back(uint64_t now, uint16_t ccr)
{
    return now - (uint16_t)((uint16_t)now - ccr);
}

/* Age of a capture in ticks (0..65535): > 0x8000 (227 us) means the ISR ran
 * late and the result is close to the limit of tclock_back. */
static inline uint16_t tclock_age(uint64_t now, uint16_t ccr) { return (uint16_t)((uint16_t)now - ccr); }

static inline uint32_t tclock_us32(uint64_t t) { return (uint32_t)(t / REF_TICKS_PER_US); }
static inline uint64_t tclock_from_us(uint32_t us) { return (uint64_t)us * REF_TICKS_PER_US; }

/* b - a in ticks, saturated to u32 (0 when b < a) */
static inline uint32_t tclock_span32(uint64_t a, uint64_t b)
{
    if (b <= a) return 0;
    uint64_t d = b - a;
    return d > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)d;
}
