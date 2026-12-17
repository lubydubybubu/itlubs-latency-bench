/* Polling-rate capture (POLLRATE, FW 0.11.1): timestamps N consecutive DUT
 * reports with the board clock (TIM2, the same stamp the latency matcher
 * uses) and prints the report intervals, so the page can compute the
 * measured polling rate (median, jitter, off-nominal share).
 *
 * Pure C, no HAL: the host test (test/test_pollrate.c) links it unchanged.
 *
 *   POLLRATE <n>   arm: n = 10..PR_MAX intervals. Capture starts at the first
 *                  report with X/Y motion and follows that interface only;
 *                  every later report of it (moving or not) adds one interval.
 *                  An interval with a possibly lost report in front of it is
 *                  skipped and counted: usbh flags a loss on the next queued
 *                  report of any interface, so a gap seen on another interface
 *                  also voids the next interval of the captured one. Re-arming discards the
 *                  previous capture. -> POLLRATE;state=armed;n=<n>
 *                  ERR;cmd=POLLRATE;reason=args | nodut
 *   POLLRATE OFF   end the capture early: whatever was collected is printed.
 *                  -> POLLRATE;state=dumping (a dump follows) | state=idle (nothing armed)
 * When n intervals are in, or after OFF, the dump is printed one line per
 * main-loop pass, never while a run (SOLRUN/CLICKRUN) is active, each line
 * retried until the CDC takes it (nothing is silently dropped):
 *   PRD;i=<index of the first value>;d=<ticks>,<ticks>,...   (PR_PER_LINE values, ticks of tb_hz)
 *   POLLRATE;state=done;n=<intervals>;want=<n>;skipped=<n>;if=<interface number>;tb_hz=<hz>
 * STOP cancels a capture or a dump (nothing more is printed). Idle gaps (the
 * mouse stopped: the device NAKs, no report) stay in the data; the page
 * leaves them out. */
#pragma once
#include <stdint.h>

#define PR_MAX 4000u
#define PR_MIN 10u
#define PR_PER_LINE 20u

void pr_command(const char *a1, const char *a2, int dut_ready); /* POLLRATE <n|OFF> */
/* one decoded DUT report: ifc = index into usbh_info.ifc, ifnum = its interface number */
void pr_report(uint8_t ifc, uint8_t ifnum, uint64_t t, int motion, int gap);
void pr_poll(int run_active); /* main loop: prints at most one dump line */
void pr_cancel(void);         /* STOP, DUT detached */
int pr_busy(void);            /* armed, capturing or dumping */
