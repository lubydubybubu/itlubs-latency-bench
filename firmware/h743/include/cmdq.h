/* Command-line queue between the USB CDC receive ISR and the main loop.
 * Pure C, no HAL: the same file builds on the target and in the host test
 * (test/test_cmdq.c).
 *
 * Producer: cmdq_rx_byte(), USB interrupt context.
 * Consumer: the main loop, which each pass calls cmdq_next() once.
 *
 * STOP never waits in the queue. The ISR records where the queue head was
 * when STOP arrived (stop_mark) and bumps stop_seq. cmdq_next() checks for a
 * STOP and pops a line inside ONE critical section (port_irq_save), so no
 * line and STOP can arrive between the check and the pop. A pending STOP is
 * returned first and moves the tail up to the mark, so every line received
 * before the STOP is discarded before the caller stops the hardware and
 * acknowledges STOPPED. Lines received after the STOP run normally. */
#pragma once
#include <stdint.h>

#define CMDQ_LINE_MAX 64
#define CMDQ_DEPTH 4 /* power of two, < 128 */

enum { CMDQ_NONE = 0, CMDQ_LINE = 1, CMDQ_STOP = 2 };

uint32_t port_irq_save(void); /* supplied by the target (BASEPRI, irq.h) or the host test */
void port_irq_restore(uint32_t s);

void cmdq_reset(void);
void cmdq_rx_byte(uint8_t c);       /* ISR */
/* CMDQ_STOP: a STOP arrived since the last STOP was returned; every line
 * received before it has been discarded. CMDQ_LINE: line[] holds the oldest
 * queued line. CMDQ_NONE: nothing to do. Check and pop are one critical section. */
int cmdq_next(char line[CMDQ_LINE_MAX]);
uint32_t cmdq_dropped(void);        /* overflow + over-long lines, cumulative */
