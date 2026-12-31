#pragma once
#include <stdint.h>

/* One clock for every timestamp: TIM2, 32-bit, 200 MHz (5 ns), extended to
 * 64 bits by counting overflows. */
#define TB_HZ 200000000u
void tb_init(void);
uint64_t tb_now(void);
int tb_slide_level(void); /* SLIDE level tracked from the capture sequence (1 = contact open) */
uint64_t tb_extend(uint32_t captured);  /* call from ISRs with a captured CNT/CCR value */
static inline double tb_us(uint64_t t) { return (double)t * 1e6 / (double)TB_HZ; }
