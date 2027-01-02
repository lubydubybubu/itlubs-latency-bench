/*
 * xa_core: hardware-independent logic of the xlat-itlubs-auto firmware variant
 * (automatic click trigger for the XLAT / STM32F746G-DISCO board).
 *
 * Copyright (c) 2027 lubydubybubu
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Nothing here touches a register: the same file builds for the board and for the host tests
 * (firmware/xlat-auto/test). All times are ticks of one free-running 32-bit timer
 * (TIM5 at 100 MHz on the board, 10 ns per tick); differences are taken modulo 2^32, so
 * every interval must stay below 2^31 ticks (21.4 s).
 */
#ifndef XA_CORE_H
#define XA_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define XA_TICK_HZ         100000000u   /* TIM5 clock: APB1 timer clock, prescaler 0 */
#define XA_TICKS_PER_US    (XA_TICK_HZ / 1000000u)
#define XA_FW_NAME         "itlubs-auto"
#define XA_FW_VERSION      "1.3.0"

/* ---- time ------------------------------------------------------------------------------- */

/* a - b in ticks, correct across one counter wrap (|a - b| < 2^31) */
static inline int32_t xa_tdiff(uint32_t a, uint32_t b) { return (int32_t)(a - b); }
static inline uint32_t xa_us_to_ticks(uint32_t us) { return us * XA_TICKS_PER_US; }

/* "<whole>.<2 digits>" microseconds from ticks (10 ns ticks: exact). Returns chars written. */
int xa_fmt_us(char *buf, size_t n, uint32_t ticks);
/* signed variant for calibration values */
int xa_fmt_us_signed(char *buf, size_t n, int32_t ticks);

/* ---- random (jitter) -------------------------------------------------------------------- */

typedef struct { uint32_t s; } xa_rng_t;

/* seed from the hardware RNG; a zero seed is replaced (xorshift needs a non-zero state) */
void xa_rng_seed(xa_rng_t *r, uint32_t seed);
uint32_t xa_rng_next(xa_rng_t *r);
/* uniform in [0, bound) without modulo bias; 0 when bound is 0 */
uint32_t xa_rng_below(xa_rng_t *r, uint32_t bound);

/* ---- configuration ---------------------------------------------------------------------- */

typedef struct {
    uint32_t trials;        /* press+release cycles per START (1..100000) */
    uint32_t hold_us;       /* minimum press duration */
    uint32_t gap_us;        /* minimum release duration before the next press */
    uint32_t jitter_us;     /* uniform [0, jitter) added to hold and to gap, independently */
    uint32_t timeout_us;    /* per edge: no report by then = miss */
    uint32_t window_us;     /* sense edge accepted only this long after the output edge */
    uint32_t drive_d11;     /* 1: also drive the legacy open-drain D11 trigger (mirror) */
    uint32_t sense_a0;      /* 1: use A0 captures as the reference (0 when A0 is not wired) */
    uint32_t sense_d12;     /* 1: use D12 EXTI stamps as the fallback reference */
    uint32_t out_mode;      /* D5 drive: always XA_OUT_DIRECT (open drain); no push-pull mode */
    uint32_t nc_d6;         /* 1: D6 holds a lifted NC contact low while released (SPDT) */
    uint32_t nc_lead_us;    /* D6 lets NC go this long before the press, takes it after release */
    uint32_t host_timeout_ms; /* a run stops when the host sent nothing for this long */
} xa_config_t;

/* D5 output mode. DIRECT: open drain, pressed = pulled low, released = high impedance; the pin
 * can never drive anything high. It is the only mode: an optocoupler is wired low side
 * (3V3 - 330 ohm - LED - D5) so it needs no push-pull output either. "out_mode=opto" (the
 * 1.2.0 push-pull drive) is refused. */
enum { XA_OUT_DIRECT = 0 };
const char *xa_out_name(uint32_t mode);

/* how the D5 pin is set up for a mode: output type and which pin level means "pressed" */
typedef struct {
    bool open_drain;
    bool pressed_pin_high;   /* pin level while pressed (direct: low) */
    bool idle_hiz;           /* released/idle leaves the line undriven */
} xa_pin_plan_t;
xa_pin_plan_t xa_pin_plan(uint32_t mode);

/* D6 (NC hold) change times around a NO edge at t: break before make, like the real switch.
 * press: NC let go at t - lead; release: NC held again at t + lead */
uint32_t xa_nc_time(uint32_t t_no_edge, bool press, uint32_t lead_ticks);

/* host watchdog: true when the host sent nothing for timeout_ms (ms counters, wrap safe). A
 * run (auto or self test) is stopped then, so a board left powered without its PC never keeps
 * pressing. The page sends STATUS every second while connected. */
bool xa_host_lost(uint32_t now_ms, uint32_t last_rx_ms, uint32_t timeout_ms);

void xa_config_default(xa_config_t *c);
/* key=value setter. 0 = ok, -1 = unknown key, -2 = bad or out-of-range value (unchanged) */
int xa_config_set(xa_config_t *c, const char *key, const char *value);

/* delay of the next output edge after the previous one, in ticks:
 * press: gap + U[0, jitter), release: hold + U[0, jitter) */
uint32_t xa_next_delay_ticks(const xa_config_t *c, xa_rng_t *r, bool press);

/* ---- reference edge --------------------------------------------------------------------- */

typedef enum {
    XA_REF_CAP = 0,   /* hardware input capture of the sense line (A0, TIM5_CH1) */
    XA_REF_EXTI,      /* EXTI interrupt on the legacy D12 input (ISR timestamp) */
    XA_REF_OCCAL,     /* output compare edge + calibrated opto delay (SELFTEST OPTO) */
    XA_REF_OC,        /* output compare edge alone (opto delay not removed) */
    XA_REF_COUNT
} xa_ref_kind_t;

const char *xa_ref_name(xa_ref_kind_t k);

typedef struct { uint32_t t; xa_ref_kind_t kind; } xa_ref_t;

/*
 * Pick the reference time of one output edge at t_oc, whose USB report arrived at t_report:
 * the first sense capture with 0 <= cap - t_oc <= window and cap <= t_report; else the first
 * EXTI stamp under the same rule; else t_oc + cal (cal >= 0, OCCAL) or t_oc (cal < 0, OC).
 */
xa_ref_t xa_pick_ref(uint32_t t_oc, uint32_t t_report, uint32_t window_ticks,
                     const uint32_t *caps, unsigned ncaps,
                     const uint32_t *extis, unsigned nextis, int32_t cal_ticks);

/*
 * Manual (hand) presses with the A0 sense line: the reference of a button change reported at
 * t_rep is the first capture of the last burst of sense edges before it. Only captures after
 * t_after (the previous button change) and at most max_ticks before t_rep count; a burst is a
 * run of captures less than quiet_ticks apart (contact bounce). caps are in time order and
 * `complete` says no capture since t_after was dropped; when the burst reaches back to the
 * oldest capture kept and earlier ones were dropped, its start is unknown: false.
 */
bool xa_manual_ref(const uint32_t *caps, unsigned ncaps, bool complete, uint32_t t_after,
                   uint32_t t_rep, uint32_t quiet_ticks, uint32_t max_ticks, uint32_t *ref);

/* ---- statistics ------------------------------------------------------------------------- */

typedef struct {
    uint32_t n;
    double mean, m2;        /* Welford, in ticks */
    uint32_t min, max;
} xa_stats_t;

void xa_stats_reset(xa_stats_t *s);
void xa_stats_add(xa_stats_t *s, uint32_t ticks);
uint32_t xa_stats_mean(const xa_stats_t *s);    /* ticks, rounded */
uint32_t xa_stats_sd(const xa_stats_t *s);      /* population SD (as the page), ticks */

/* ---- USB frame (SOF) phase -------------------------------------------------------------- */

#define XA_PHASE_BINS 8
/* chi-square critical value for 7 degrees of freedom at p = 0.001, x100 */
#define XA_PHASE_CHI2_LIMIT_X100 2432u

/* phase of t inside the frame that starts at t_sof (t may be before t_sof), in [0, period) */
uint32_t xa_phase(uint32_t t, uint32_t t_sof, uint32_t period);

typedef struct { uint32_t bins[XA_PHASE_BINS]; uint32_t n; } xa_hist_t;
void xa_hist_reset(xa_hist_t *h);
void xa_hist_add(xa_hist_t *h, uint32_t phase, uint32_t period);
/* Pearson chi-square against a uniform phase, x100 (0 when empty) */
uint32_t xa_hist_chi2_x100(const xa_hist_t *h);

/* ---- HID report ------------------------------------------------------------------------- */

/* bit `bit_index` of the report payload (after the report ID byte when with_id): 0/1, or -1
 * when the report is too short */
bool xa_descriptor_complete(const uint8_t *data, size_t len);
int xa_report_bit(const uint8_t *report, size_t len, size_t bit_index, bool with_id);

/* DUT string rule (same as the H743 firmware 0.11.11): after dropping control characters,
 * trimming and collapsing spaces, ASCII case-insensitive: the strings are equal, or the serial
 * has 4+ characters and `text` contains it. An empty serial never matches. */
bool xa_text_repeats_serial(const char *text, const char *serial);

/* ---- output lines ----------------------------------------------------------------------- */

typedef struct {               /* the legacy XLAT polling fields, passed through */
    uint32_t hz, avg_us, config_hz, samples;
} xa_poll_t;

typedef struct {
    bool press;
    uint32_t trial;            /* 1-based */
    uint32_t count;            /* samples of this edge so far, this one included */
    uint32_t latency_ticks;
    uint32_t avg_ticks, sd_ticks;
    bool phase_valid;
    uint32_t phase_ticks;
    xa_ref_kind_t ref;
} xa_edge_line_t;

/*
 * Legacy-compatible per-edge line (web/benchmark-legacy parseXlatLine reads fields 0..8):
 *   press;<count>;<lat_us>;<avg_us>;<sd_us>;<poll_hz>;<poll_avg_us>;<poll_cfg_hz>;<poll_n>;
 *   trial=<n>;lat_us=<x.xx>;phase_us=<x.xx|na>;ref=<cap|exti|occal|oc>
 * Integers are rounded microseconds. Returns the length (without NUL), or -1 if it does not fit.
 */
int xa_fmt_edge_line(char *buf, size_t n, const xa_edge_line_t *e, const xa_poll_t *p);

typedef enum { XA_MISS_TIMEOUT = 0, XA_MISS_EARLY, XA_MISS_STUCK } xa_miss_t;
/* miss;trial=<n>;edge=<press|release>;reason=<timeout|early|stuck> */
int xa_fmt_miss_line(char *buf, size_t n, uint32_t trial, bool press, xa_miss_t why);

typedef struct {
    uint32_t trials_done;
    xa_stats_t press, release;
    uint32_t miss;
    uint32_t ref_count[XA_REF_COUNT];
    xa_hist_t phase;
    uint32_t frame_ticks;      /* measured SOF period, 0 = unknown */
    uint32_t jitter_us;
    uint32_t poll_interval_us; /* measured report interval, 0 = unknown */
} xa_summary_t;

/* SUMMARY;trials=;press_n=;press_avg_us=;press_sd_us=;press_min_us=;press_max_us=;release_...;
 * miss=;ref_cap=;ref_exti=;ref_occal=;ref_oc=;frame_us=;phase_n=;phase_chi2=;phase_ok=;warn= */
int xa_fmt_summary(char *buf, size_t n, const xa_summary_t *s);

/* ---- commands --------------------------------------------------------------------------- */

typedef enum {
    XA_CMD_NONE = 0,    /* not an auto command: hand the line to the legacy parser */
    XA_CMD_START,       /* START: run cfg.trials */
    XA_CMD_RUN,         /* RUN <n> */
    XA_CMD_STOP,
    XA_CMD_SELFTEST,    /* SELFTEST [n] : D5 -> A0 jumper (direct) */
    XA_CMD_SELFTEST_OPTO, /* SELFTEST OPTO [n] : through the optocoupler; stores the calibration */
    XA_CMD_CAL_CLEAR,
    XA_CMD_CFG,         /* CFG k=v [k=v ...] ; CFG alone prints it */
    XA_CMD_AUTO,        /* AUTO : print the AUTO state line */
    XA_CMD_PROBE,       /* PROBE : read-only look at the A0 sense line (no output is driven) */
    XA_CMD_BAD          /* an auto command with bad arguments: ERR line */
} xa_cmd_kind_t;

typedef struct {
    xa_cmd_kind_t kind;
    uint32_t n;         /* RUN / SELFTEST count (0 = default) */
    const char *args;   /* CFG: the text after "CFG " (points into the line) */
} xa_cmd_t;

xa_cmd_t xa_parse_command(const char *line);

/* apply "k=v k=v" to a copy; on the first error nothing is applied. 0 ok, else the
 * xa_config_set error; *bad_key points at the offending pair */
int xa_config_apply(xa_config_t *c, const char *args, const char **bad_key);
int xa_fmt_config(char *buf, size_t n, const xa_config_t *c);

/* ---- self test -------------------------------------------------------------------------- */

typedef struct {
    bool opto;
    bool open_drain;           /* D5 was open drain: the release rises through pull-ups only */
    uint32_t n;                /* edges per direction requested */
    xa_stats_t rise, fall;     /* output edge -> captured edge, ticks */
    uint32_t lost;             /* edges with no capture in the window */
    uint32_t exti_n;           /* D12 EXTI seen (optional second jumper) */
    xa_stats_t exti;           /* output edge -> EXTI stamp */
} xa_selftest_t;

/* direct loopback passes when nothing was lost and every delay is <= 1 us (the release edge of
 * an open-drain D5 rises through the A0 pull-up: <= 5 us); the opto loopback passes when
 * nothing was lost and every delay is <= window */
bool xa_selftest_pass(const xa_selftest_t *t, uint32_t window_ticks);

/* ---- probe (is the switch line fit for direct drive?) ----------------------------------- */

typedef struct {
    uint32_t samples;        /* A0 level samples taken, outputs released */
    uint32_t high;           /* of them high */
    uint32_t edges;          /* A0 captures during the probe */
    bool mouse;              /* a HID mouse is enumerated */
    bool weak;               /* reserved for compatibility, passive PROBE leaves false */
} xa_probe_t;

typedef enum {
    XA_PROBE_OK = 0,         /* steady high, no edges: a pulled-up switch line */
    XA_PROBE_LOW,            /* steady low: pressed, the COM/GND side, or an active-high line */
    XA_PROBE_ACTIVE,         /* edges or a mixed level while untouched: scanned matrix or noise */
    XA_PROBE_NO_MOUSE        /* nothing enumerated: the line may be unpowered */
} xa_probe_verdict_t;

xa_probe_verdict_t xa_probe_verdict(const xa_probe_t *p);
/* PROBE;samples=;high=;edges=;weak=0|1;verdict=ok|low|active|no_mouse */
int xa_fmt_probe(char *buf, size_t n, const xa_probe_t *p);
int xa_fmt_selftest(char *buf, size_t n, const xa_selftest_t *t, uint32_t window_ticks);

#endif /* XA_CORE_H */
