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
void port_stop_board(void);        /* STOP side effects outside ctl.c (POLLRATE discard, main.c) */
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
/* Guard state for ctl.c (guard.c on the target): trips so far (pulse + max_on,
 * a new trip during a run or a manual drive is a FAILSAFE stop), and the latch
 * (nonzero: every drive is refused; ctl.c refuses the commands up front). */
uint32_t port_guard_trips(void);
uint32_t port_guard_latched(void);
uint64_t tb_now(void);
void ev_push(const struct event *e);
int port_dut_ready(void);          /* DUT enumerated and its HID endpoints polled */
int port_capture_busy(void);       /* MCAP capture or stream active (0.11.7): SOLRUN / CLICKRUN refused (busy) */
/* The closer (CTRL1, J7 "클릭·키 직결") on/off; returns the command timestamp
 * (taken with the pin write in one critical section, like the solenoid gate).
 * The pin is written by guard.c (ISR-guarded like MARKER since 0.11.5: the
 * pulse cutoff armed by port_guard_pulse and the 500 ms max-on open it). */
uint64_t port_closer(int on);

/* ---- closer limits (0.11.5, ctl.c) ----
 * Every path that closes the closer (CLOSE, PULSE, CLICKRUN fixed/RAND/AB/ABX)
 * goes through one limiter. Two kinds of limit:
 *   commanded  the closure ctl.c asks for: hold <= max_ms (the closer opens
 *              itself at that time; commands asking for more are refused);
 *   physical   how long the pin can actually stay closed: until the guard
 *              pulse cutoff (TIM6, armed before the pin goes on) at
 *              hold + CTL_GUARD_MARGIN_MS, i.e. at most max_ms + 2 ms
 *              (+ CTL_CLOSER_CUT_SLACK_US: the 10 us timer tick and ISR entry),
 *              whatever the main loop does. A closure the cutoff ends is a
 *              guard trip and a FAILSAFE stop.
 * Rolling duty: an on-time credit (signed) refills at duty x elapsed time and
 * is charged the actual physical on-time of each closure (from its close
 * timestamp to its open timestamp or the cutoff, whichever is first). It is
 * never forgiven: a late open leaves the credit lower (or in debt). A closure
 * starts only when the credit covers its worst-case physical on-time
 * (hold + margin + slack), and the credit holds at most one worst-case
 * maximum closure. So over any window W the closer is physically closed at
 * most (max_ms + 2 ms + slack) + duty x W, late polls included.
 * Profiles (CLOSERLIM):
 *   SWITCH (boot default): 498 ms, 50 %  mechanical switch / matrix nodes
 *                                        (physical <= 500 ms, the guard max-on)
 *   HALL:                   20 ms, 10 %  a push-pull (hall sensor) output forced
 *                                        through R76 18 ohm (hardware/README 4.4.7);
 *                                        physical <= 22 ms (TIM6)
 *   custom <max_ms> <duty_pct>: only tighter than SWITCH (max <= 498, duty <= 50).
 * There is no override above SWITCH: the 500 ms guard bounds it anyway. The
 * limits are time limits only: they never make a current through the
 * TMUX1101 or R76 acceptable (4.4.7 qualifies the current before energizing). */
#define CTL_CLOSER_MAX_MS (CTL_MAX_ON_MS - CTL_GUARD_MARGIN_MS) /* 498 */
#define CTL_CLOSER_DUTY_PCT 50u
#define CTL_HALL_MAX_MS 20u
#define CTL_HALL_DUTY_PCT 10u
#define CTL_CLOSER_CUT_SLACK_US 20u /* cutoff timer rounding (10 us tick) + ISR entry, budgeted per closure */

/* ---- solenoid and EM OUT limits (0.11.6, ctl.c) ----
 * The same limiter as the closer (commanded per-pulse maximum, physical
 * on-time bounded by the guard cutoff armed before the pin goes on, signed
 * rolling credit charged the physical on-time, never forgiven, holding at
 * most one worst-case pulse), applied to:
 *   solenoid (SOLRUN / EMRUN, SOL_IN): default 100 ms per pulse, 20 % duty.
 *     TSN0101B 12 V / 1.2 A (about 10 ohm, 14.4 W while on); no duty rating
 *     on the part. 20 %: <= 2.9 W mean in the coil, F3 RMS <= 1.18 A x
 *     sqrt(0.2) = 0.53 A against its 1.23 A hold at 40 C. 100 ms: <= 1.5 J
 *     per pulse (physical <= 102 ms); the 2 mm stroke takes a few ms.
 *     Over any window W the coil is on <= 102.02 ms + 0.2 W (21 % over 10 s).
 *     To be confirmed by the thermal test (hardware/sensor-jig/README.md 6.4).
 *     SOLLIM <max_ms> <duty_pct> sets tighter values only; SOLLIM DEFAULT.
 *     SOLRUN is refused up front (reason=hold|duty) when its plan (or the
 *     armed STIM's mean) exceeds the limit; ctl_poll waits for credit before
 *     every pulse anyway (STATE sol_waits).
 *   EM OUT (EMOUT FWD/REV): the guard bounds one drive to 500 ms, but a host
 *     repeating EMOUT after each cutoff could hold the bridge on ~100 %. A new
 *     drive (EM off, or its 500 ms run over) needs credit for a whole 500 ms
 *     run at 20 % duty (fixed): ERR;cmd=EMOUT;reason=duty;wait_ms=<n>. */
#define CTL_SOL_MAX_MS 100u
#define CTL_SOL_DUTY_PCT 20u
#define CTL_EM_MAX_MS (CTL_MAX_ON_MS - CTL_GUARD_MARGIN_MS) /* commanded 498: cutoff 500 ms */
#define CTL_EM_DUTY_PCT 20u
#define CTL_CUT_SLACK_US CTL_CLOSER_CUT_SLACK_US
#if defined(CTL_TEST_HOOKS) || defined(CTL_TEST_LIMITS)
/* host tests only: limits without the "tighter only" rule (tests of the
 * hardware guard need pulses the production limits refuse) */
void ctl_test_limits(uint32_t sol_max_ms, uint32_t sol_duty_pct, uint32_t em_duty_pct);
#endif
/* Host heartbeat: while a run, a closure or EM OUT is active and no line
 * (any command, STATUS included) arrives for this long, ctl.c stops with
 * ERR;cmd=FAILSAFE;reason=heartbeat. HEARTBEAT <ms> sets it (2000..60000);
 * both pages send STATUS every 1-2 s. */
#define CTL_HB_MS 10000u
#define CTL_HB_MIN_MS 2000u
#define CTL_HB_MAX_MS 60000u
/* Host link, every main-loop pass (main.c): usb_up = CONTROL CDC configured
 * (not suspended, not reset), dtr = the host's DTR (port open). A drop of
 * either (up 1 -> 0, dtr 1 -> 0) while anything is active stops with
 * ERR;cmd=FAILSAFE;reason=usb|port. */
void ctl_link(int usb_up, int dtr);
/* STATE fields of the safety state (appended to STATE by main.c) */
struct ctl_safety {
    const char *closer_lim;    /* switch | hall | custom */
    unsigned long closer_max_ms, closer_duty_pct, closer_waits;
    unsigned long hb_ms, failsafes;
    const char *failsafe;      /* last FAILSAFE reason, none */
    const char *sol_lim;       /* default | custom (0.11.6) */
    unsigned long sol_max_ms, sol_duty_pct, sol_waits;
};
void ctl_safety(struct ctl_safety *s);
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
 * (the CDC transmit buffer is 768 bytes since 0.11.5, usbd_cdc_if.c); longer is cut. */
#define CTL_LINE_MAX 765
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
    /* 0.11.5: closer limits, heartbeat, fail-safe stops, reset cause */
    const char *closer_lim;
    unsigned long closer_max_ms, closer_duty_pct, closer_waits, hb_ms, failsafes;
    const char *failsafe;
    const char *reset;        /* por | pin | bor | sw | iwdg | wwdg | lpwr | other */
    /* 0.11.6: solenoid limits */
    const char *sol_lim;
    unsigned long sol_max_ms, sol_duty_pct, sol_waits;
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
/* boot (main.c, after ctl_reset): the SLIDE level from timebase at t, so the first stroke can prove home */
void ctl_slide_line(int level, uint64_t t);
void ctl_reset(void);                  /* boot (main.c, after guard_init) and host test: limits, fail-safe state */
