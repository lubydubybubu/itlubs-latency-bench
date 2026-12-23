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

enum { CMDQ_NONE = 0, CMDQ_LINE = 1, CMDQ_STOP = 2, CMDQ_CLOSED = 3 };
enum { CMDQ_WHY_PORT = 1, CMDQ_WHY_USB = 2 }; /* cmdq_port_closed / cmdq_closed_why bits */

uint32_t port_irq_save(void); /* supplied by the target (BASEPRI, irq.h) or the host test */
void port_irq_restore(uint32_t s);

void cmdq_reset(void);
void cmdq_rx_byte(uint8_t c);       /* ISR */
/* The host closed the port: DTR 1 -> 0 (CMDQ_WHY_PORT) or the CDC was
 * de-initialized by a USB reset / unplug / reconfiguration (CMDQ_WHY_USB).
 * Same interrupt context as cmdq_rx_byte, called at the moment it happens
 * (usbd_cdc_if.c), so a close and reopen between two main-loop passes is
 * never missed: every line and the partial line received before the close
 * are cut off right there, and STOPs received before it are absorbed (their
 * session is gone; a fail-safe stop that follows writes STOPPED). Bytes after it (a reopened
 * session) are kept. */
void cmdq_port_closed(uint8_t why); /* ISR */
/* CMDQ_CLOSED (checked first): a close happened since the last one was
 * returned; the queue has been cut at that moment, cmdq_closed_why() gives
 * its reason bits. The caller stops before running anything else.
 * CMDQ_STOP: a STOP arrived since the last STOP was returned; every line
 * received before it has been discarded. CMDQ_LINE: line[] holds the oldest
 * queued line. CMDQ_NONE: nothing to do. Check and pop are one critical section. */
int cmdq_next(char line[CMDQ_LINE_MAX]);
uint8_t cmdq_closed_why(void);     /* reasons of the close CMDQ_CLOSED returned */
uint32_t cmdq_dropped(void);        /* overflow + over-long lines, cumulative */
uint32_t cmdq_rx_bytes(void);       /* bytes received so far (any byte = the host is alive) */
/* Discard every queued line and any partial line (the host went away: a
 * fail-safe stop, ctl.c). A pending STOP is kept. */
void cmdq_flush(void);
