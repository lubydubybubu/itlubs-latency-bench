/* Command dispatch, STOP handling and the sensor-jig solenoid run.
 * Pure C, no HAL: the same file builds on the target and in the host test
 * (test/test_ctl.c), so the test exercises the real STOP path.
 *
 * The target (main.c) or the test supplies the port functions below. */
#pragma once
#include <stdint.h>

#include "events.h"

/* ---- port, supplied by main.c (target) or the host test ---- */
uint32_t port_irq_save(void);      /* mask every IRQ except the guard, return previous state */
void port_irq_restore(uint32_t s);
void port_sol(int on);             /* solenoid gate command SOL_IN (PE13) */
void port_em(int in1, int in2);    /* DRV8871 IN1/IN2 (EM OUT H-bridge) */
void port_marker(int on);          /* MARKER mirror output */
int port_write(const char *s, uint16_t n); /* CONTROL CDC; 0 = sent */
void port_stop_board(void);        /* release closers and HID (main.c) */
void port_command(char *cmd, char *a1, char *a2, char *a3); /* every other command */
/* Hardware safety (guard.c on the target): arms the cutoff for the drive
 * that follows: the TIM1 run a SOL/EM drive starts ends `us` microseconds
 * later in hardware, and an ISR timer forces every output off then. While
 * any output is on, a call can only bring the cutoff earlier, never later.
 * Independently, nothing stays on longer than CTL_MAX_ON_MS after it went on
 * while all were off. An expired cutoff latches: drives are refused until the
 * trip is reported and every pin reads low. */
void port_guard_pulse(uint32_t us);
#define CTL_GUARD_MARGIN_MS 2u /* cutoff = commanded pulse width + this */
#define CTL_MAX_ON_MS 500u     /* absolute limit for any continuous on period */
uint64_t tb_now(void);
void ev_push(const struct event *e);

/* ---- core ---- */
int out(const char *fmt, ...);
uint64_t ms_to_ticks(uint32_t ms);
/* One command step of the main loop: takes STOP or one queued line from the
 * command queue in a single critical section, stops (all actuators off) before
 * acknowledging STOPPED, then runs the line. */
void ctl_commands(void);
void ctl_poll(uint64_t now);           /* run timing: solenoid on/off, results */
void ctl_event(const struct event *e); /* pairing: drive start, MOTION, report */
int ctl_run_active(void);
void ctl_reset(void);                  /* host test only */
