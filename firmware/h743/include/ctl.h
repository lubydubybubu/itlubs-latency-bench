/* Command dispatch, STOP handling and the sensor-jig solenoid run.
 * Pure C, no HAL: the same file builds on the target and in the host test
 * (test/test_ctl.c), so the test exercises the real STOP path.
 *
 * The target (main.c) or the test supplies the port functions below. */
#pragma once
#include <stdint.h>

#include "events.h"
#include "hidparse.h"

/* ---- port, supplied by main.c (target) or the host test ---- */
uint32_t port_irq_save(void);      /* mask every IRQ except the guard, return previous state */
void port_irq_restore(uint32_t s);
void port_sol(int on);             /* solenoid gate command SOL_IN (PE13) */
void port_em(int in1, int in2);    /* DRV8871 IN1/IN2 (EM OUT H-bridge) */
void port_marker(int on);          /* MARKER mirror output */
int port_write(const char *s, uint16_t n); /* CONTROL CDC; 0 = sent */
void port_stop_board(void);        /* open the closer (main.c) */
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
#define CTL_MAX_INTERVAL_MS 60000u /* SOLRUN / CLICKRUN interval limit (plans are 32-bit us) */
#define CTL_MIN_OFF_US 1000u   /* every solenoid off gap, whatever the plan says */
uint64_t tb_now(void);
void ev_push(const struct event *e);
int port_dut_ready(void);          /* DUT enumerated and its HID endpoints polled */
/* The closer (CTRL1, J7 "클릭·키 직결") on/off; returns the command timestamp
 * (taken with the pin write in one critical section, like the solenoid gate). */
uint64_t port_closer(int on);
/* 32-bit seed for a randomized run (STIM, stim.h): the STM32H7 hardware RNG;
 * *hw = 0 when it failed and the seed was mixed from TIM2 and the UID. */
uint32_t port_rng_seed(int *hw);

/* ---- click/key channel (CLICKCH): one closer since board v0.9 ---- */
/* How the closer's leads sit on the DUT switch (A = SENSE node = the
 * switch's input/signal terminal, B = the other terminal):
 *   gnd     B = DUT GND, input pulled up: node low while closed (mouse buttons)
 *   vcc     B = DUT VCC, input pulled down: node high while closed
 *   matrix  keyboard matrix, A = the read line (pull-up), B = the scan line
 *           (driven low in turn): node low only while closed AND scanned; the
 *           release cannot be seen on the node, so release onset = command */
enum { CW_GND = 0, CW_VCC = 1, CW_MATRIX = 2 };
struct click_cfg {
    char kind;       /* 'b' button number, 'k' key usage, 0 = not set up */
    uint16_t target;
    uint8_t wiring;  /* CW_* */
    uint8_t act;     /* onset = closer command for both edges */
};

/* ---- core ---- */
/* out(): one text line, at most CTL_LINE_MAX characters before the CR LF
 * (the CDC transmit buffer is 512 bytes, usbd_cdc_if.c); longer is cut. */
#define CTL_LINE_MAX 509
int out(const char *fmt, ...);

/* STATUS reply (main.c fills it; formatted here so the host test sees the
 * whole serialized line). Integers are 32-bit on the board. */
struct ctl_state {
    const char *fw;
    unsigned long tb_hz;
    int ctl, run;
    unsigned long drops, guard_latched, guard_crit_cyc;
    const char *dut;          /* off | idle | enum | configured | error */
    unsigned vid, pid;
    const char *speed;        /* high | full | low | none */
    unsigned binterval;
    unsigned long period_us, lost, resync;
    const char *hb;           /* 0..3 | unsupported */
    const char *report_period_us;
    unsigned long pid_odd, q_max, isr_max_cyc, isr_mean_cyc, rpt_max_cyc, rptlog_skipped;
    unsigned long tx_refused; /* lines not sent: the pass's CDC wait budget was spent (txpace.h) */
};
/* STATE;... into buf (n >= CTL_LINE_MAX + 1); returns its length */
int ctl_format_state(char *buf, unsigned n, const struct ctl_state *s);
uint64_t ms_to_ticks(uint32_t ms);
/* One command step of the main loop: takes STOP or one queued line from the
 * command queue in a single critical section, stops (all actuators off) before
 * acknowledging STOPPED, then runs the line. */
void ctl_commands(void);
void ctl_poll(uint64_t now);           /* run timing: solenoid on/off, results */
void ctl_event(const struct event *e); /* pairing: drive start, MOTION, SENSE edges */

/* One DUT input report captured by the board's USB host (usbh.c), decoded
 * (hidparse.c). t = board timestamp of the IN transfer; state = buttons and
 * keys of the device after this report (all polled interfaces merged). */
struct dut_report {
    uint64_t t;
    uint8_t gap;    /* reports may have been lost right before this one */
    uint8_t motion; /* X or Y non-zero in this report */
    int32_t dx, dy;
    const struct hid_state *state;
};
void ctl_report(const struct dut_report *r);
void ctl_dut_lost(uint64_t t); /* a report was lost (ring overflow, transfer error) */
void ctl_dut_reset(void);      /* device attached/detached: forget its last state */
int ctl_run_active(void);
void ctl_reset(void);                  /* host test only */
