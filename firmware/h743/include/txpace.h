/* Main-loop wait budget for a busy CDC (pure C, host-tested in test_usbh).
 *
 * cdc_write waits while the previous line is still being sent. One wait is
 * harmless, but several lines in one main-loop pass (DUTRATE per interface,
 * EV/ACT/SOL events, RES, PRD, STATE) each waiting 20 ms would keep the loop
 * from draining the DUT report ring for 100+ ms, longer than the ring covers
 * at 24k reports/s (1023 reports = 42 ms). So all writes of one pass share
 * TXPACE_PASS_MS: once it is spent, further writes in that pass do not wait
 * (they fail like a timed-out write; STOPPED and PRD lines are retried by
 * their callers, DUTRATE and RPT are skipped while the CDC is busy). */
#pragma once
#include <stdint.h>

#define TXPACE_PASS_MS 20u

void txpace_pass(void);          /* start of a main-loop pass: full budget */
uint32_t txpace_allow_ms(void);  /* how long the next write may wait */
void txpace_spent_ms(uint32_t ms); /* what it waited */
uint32_t txpace_refused(void);   /* writes that found the budget spent and the CDC busy (STATE tx_refused) */
void txpace_refuse(void);
