/* Independent watchdog sizing (main.c iwdg_start). Pure constants so the host
 * test (test_ctl "safety") checks them without the HAL.
 *
 * IWDG1 counts LSI / prescaler down from the reload; the main loop refreshes
 * it every pass. LSI is 32 kHz nominal, 29.76..33.6 kHz over voltage and
 * temperature (STM32H743 datasheet, LSI characteristics): the timeout is
 * shortest at the fastest LSI. */
#pragma once
#include "rngseed.h"
#include "txpace.h"

#define IWDG_LSI_MAX_HZ 33600u
#define IWDG_LSI_MIN_HZ 29760u
#define IWDG_PR_VALUE 3u   /* /32 */
#define IWDG_DIV 32u
#define IWDG_RELOAD 1000u  /* 12-bit, <= 4095 */
/* ~1 s nominal; 952 ms at the fastest LSI, 1075 ms at the slowest */
#define IWDG_MIN_TIMEOUT_MS (IWDG_RELOAD * IWDG_DIV * 1000u / IWDG_LSI_MAX_HZ)
#define IWDG_MAX_TIMEOUT_MS ((IWDG_RELOAD * IWDG_DIV * 1000u + IWDG_LSI_MIN_HZ - 1u) / IWDG_LSI_MIN_HZ)
/* The longest normal main-loop pass: the CDC write budget (TXPACE_PASS_MS
 * 20 ms) plus a STIM seed (RNGSEED_TRIES x 1 ms) plus the rest (DUT report
 * drain, a POLLRATE line, enumeration step), well under 50 ms even at 24k
 * reports/s (hardware/README 4.3.7). The window keeps 10x that. */
#define IWDG_PASS_BUDGET_MS 50u
_Static_assert(TXPACE_PASS_MS + RNGSEED_TRIES * 1u + 20u <= IWDG_PASS_BUDGET_MS, "pass budget");
_Static_assert(IWDG_RELOAD <= 4095u, "IWDG reload is 12 bits");
_Static_assert(IWDG_MIN_TIMEOUT_MS >= 10u * IWDG_PASS_BUDGET_MS, "IWDG window too short for a slow main-loop pass");
