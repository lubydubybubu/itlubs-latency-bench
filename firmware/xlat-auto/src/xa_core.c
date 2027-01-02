/*
 * xa_core: hardware-independent logic of the xlat-itlubs-auto firmware variant.
 *
 * Copyright (c) 2027 lubydubybubu
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * No floating-point printf (the board links newlib-nano without _printf_float): every number
 * is printed from integers.
 */
#include "xa_core.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- time ------------------------------------------------------------------------------- */

int xa_fmt_us(char *buf, size_t n, uint32_t ticks)
{
    /* 100 ticks per us: whole part and hundredths are exact */
    return snprintf(buf, n, "%lu.%02lu", (unsigned long)(ticks / XA_TICKS_PER_US),
                    (unsigned long)(ticks % XA_TICKS_PER_US));
}

int xa_fmt_us_signed(char *buf, size_t n, int32_t ticks)
{
    if (ticks >= 0) {
        return xa_fmt_us(buf, n, (uint32_t)ticks);
    }
    if (n < 2) {
        return -1;
    }
    buf[0] = '-';
    int w = xa_fmt_us(buf + 1, n - 1, (uint32_t)(-(int64_t)ticks));
    return w < 0 ? w : w + 1;
}

static uint32_t round_div(uint32_t v, uint32_t d) { return (v + d / 2u) / d; }

/* ---- random ----------------------------------------------------------------------------- */

void xa_rng_seed(xa_rng_t *r, uint32_t seed)
{
    /* one splitmix-style scramble so close seeds give unrelated streams */
    seed += 0x9E3779B9u;
    seed = (seed ^ (seed >> 16)) * 0x85EBCA6Bu;
    seed = (seed ^ (seed >> 13)) * 0xC2B2AE35u;
    seed ^= seed >> 16;
    r->s = seed ? seed : 0x6D2B79F5u;
}

uint32_t xa_rng_next(xa_rng_t *r)
{
    /* xorshift32 (Marsaglia 2003), period 2^32 - 1 */
    uint32_t x = r->s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    r->s = x;
    return x;
}

uint32_t xa_rng_below(xa_rng_t *r, uint32_t bound)
{
    if (bound == 0) {
        return 0;
    }
    /* xorshift32 visits 1..UINT32_MAX, excluding zero. */
    uint32_t threshold = UINT32_MAX % bound;
    uint32_t x;
    do {
        x = xa_rng_next(r);
    } while (x <= threshold);
    return x % bound;
}

/* ---- configuration ---------------------------------------------------------------------- */

void xa_config_default(xa_config_t *c)
{
    c->trials = 1010;
    c->hold_us = 40000;
    c->gap_us = 60000;
    c->jitter_us = 20000;
    c->timeout_us = 200000;
    c->window_us = 2000;
    c->drive_d11 = 1;
    c->sense_a0 = 1;
    c->sense_d12 = 1;
    c->out_mode = XA_OUT_DIRECT;   /* cannot drive the line high: safe on either wiring */
    c->nc_d6 = 0;
    c->nc_lead_us = 200;
    c->host_timeout_ms = 3000;
}

const char *xa_out_name(uint32_t mode)
{
    (void)mode;
    return "direct";
}

xa_pin_plan_t xa_pin_plan(uint32_t mode)
{
    (void)mode;                    /* every mode is open drain: there is no push-pull path */
    xa_pin_plan_t p = {true, false, true};
    return p;
}

bool xa_host_lost(uint32_t now_ms, uint32_t last_rx_ms, uint32_t timeout_ms)
{
    return now_ms - last_rx_ms >= timeout_ms;
}

uint32_t xa_nc_time(uint32_t t_no_edge, bool press, uint32_t lead_ticks)
{
    return press ? t_no_edge - lead_ticks : t_no_edge + lead_ticks;
}

static int parse_u32(const char *s, uint32_t *out)
{
    if (!s || !*s) {
        return -1;
    }
    uint64_t v = 0;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9') {
            return -1;
        }
        v = v * 10u + (uint64_t)(*p - '0');
        if (v > UINT32_MAX) {
            return -1;
        }
    }
    *out = (uint32_t)v;
    return 0;
}

typedef struct {
    const char *key;
    size_t offset;
    uint32_t min, max;
} cfg_field_t;

/* every bound keeps each interval far below 2^31 ticks (21.4 s) */
static const cfg_field_t cfg_fields[] = {
    {"trials",     offsetof(xa_config_t, trials),     1,    100000},
    {"hold_us",    offsetof(xa_config_t, hold_us),    5000, 1000000},
    {"gap_us",     offsetof(xa_config_t, gap_us),     5000, 1000000},
    {"jitter_us",  offsetof(xa_config_t, jitter_us),  0,    1000000},
    {"timeout_us", offsetof(xa_config_t, timeout_us), 5000, 2000000},
    {"window_us",  offsetof(xa_config_t, window_us),  1,    20000},
    {"drive_d11",  offsetof(xa_config_t, drive_d11),  0,    1},
    {"sense_a0",   offsetof(xa_config_t, sense_a0),   0,    1},
    {"sense_d12",  offsetof(xa_config_t, sense_d12),  0,    1},
    {"nc_d6",      offsetof(xa_config_t, nc_d6),      0,    1},
    {"nc_lead_us", offsetof(xa_config_t, nc_lead_us), 20,   1000},
    /* never off: the longest a lost host can leave the board pressing */
    {"host_timeout_ms", offsetof(xa_config_t, host_timeout_ms), 1000, 60000},
};

int xa_config_set(xa_config_t *c, const char *key, const char *value)
{
    if (strcmp(key, "out_mode") == 0) {
        if (strcmp(value, "direct") == 0) {
            c->out_mode = XA_OUT_DIRECT;
        } else {                       /* "opto" (push-pull) was removed in 1.3.0 */
            return -2;
        }
        return 0;
    }
    for (size_t i = 0; i < sizeof(cfg_fields) / sizeof(cfg_fields[0]); i++) {
        if (strcmp(key, cfg_fields[i].key) == 0) {
            uint32_t v;
            if (parse_u32(value, &v) < 0 || v < cfg_fields[i].min || v > cfg_fields[i].max) {
                return -2;
            }
            *(uint32_t *)((char *)c + cfg_fields[i].offset) = v;
            return 0;
        }
    }
    return -1;
}

int xa_config_apply(xa_config_t *c, const char *args, const char **bad_key)
{
    xa_config_t tmp = *c;
    const char *p = args;
    *bad_key = NULL;
    while (*p) {
        while (*p == ' ') {
            p++;
        }
        if (!*p) {
            break;
        }
        const char *start = p;
        char key[16], value[16];
        size_t k = 0, v = 0;
        while (*p && *p != '=' && *p != ' ') {
            if (k + 1 >= sizeof(key)) {
                *bad_key = start;
                return -1;
            }
            key[k++] = *p++;
        }
        key[k] = '\0';
        if (*p != '=') {
            *bad_key = start;
            return -2;
        }
        p++;
        while (*p && *p != ' ') {
            if (v + 1 >= sizeof(value)) {
                *bad_key = start;
                return -2;
            }
            value[v++] = *p++;
        }
        value[v] = '\0';
        int err = xa_config_set(&tmp, key, value);
        if (err) {
            *bad_key = start;
            return err;
        }
    }
    *c = tmp;
    return 0;
}

int xa_fmt_config(char *buf, size_t n, const xa_config_t *c)
{
    return snprintf(buf, n, "trials=%lu;hold_us=%lu;gap_us=%lu;jitter_us=%lu;timeout_us=%lu;window_us=%lu;drive_d11=%lu;sense_a0=%lu;sense_d12=%lu;out_mode=%s;nc_d6=%lu;nc_lead_us=%lu;host_timeout_ms=%lu",
                    (unsigned long)c->trials, (unsigned long)c->hold_us, (unsigned long)c->gap_us,
                    (unsigned long)c->jitter_us, (unsigned long)c->timeout_us,
                    (unsigned long)c->window_us, (unsigned long)c->drive_d11,
                    (unsigned long)c->sense_a0, (unsigned long)c->sense_d12,
                    xa_out_name(c->out_mode), (unsigned long)c->nc_d6,
                    (unsigned long)c->nc_lead_us, (unsigned long)c->host_timeout_ms);
}

uint32_t xa_next_delay_ticks(const xa_config_t *c, xa_rng_t *r, bool press)
{
    uint32_t base = xa_us_to_ticks(press ? c->gap_us : c->hold_us);
    return base + xa_rng_below(r, xa_us_to_ticks(c->jitter_us));
}

/* ---- reference edge --------------------------------------------------------------------- */

const char *xa_ref_name(xa_ref_kind_t k)
{
    switch (k) {
        case XA_REF_CAP:   return "cap";
        case XA_REF_EXTI:  return "exti";
        case XA_REF_OCCAL: return "occal";
        case XA_REF_OC:    return "oc";
        default:           return "?";
    }
}

static bool first_in_window(uint32_t t_oc, uint32_t t_report, uint32_t window,
                            const uint32_t *t, unsigned nt, uint32_t *out)
{
    bool found = false;
    int32_t best = 0;
    for (unsigned i = 0; i < nt; i++) {
        int32_t d = xa_tdiff(t[i], t_oc);
        if (d < 0 || (uint32_t)d > window || xa_tdiff(t_report, t[i]) < 0) {
            continue;
        }
        if (!found || d < best) {
            found = true;
            best = d;
        }
    }
    if (found) {
        *out = t_oc + (uint32_t)best;
    }
    return found;
}

xa_ref_t xa_pick_ref(uint32_t t_oc, uint32_t t_report, uint32_t window_ticks,
                     const uint32_t *caps, unsigned ncaps,
                     const uint32_t *extis, unsigned nextis, int32_t cal_ticks)
{
    xa_ref_t r;
    if (first_in_window(t_oc, t_report, window_ticks, caps, ncaps, &r.t)) {
        r.kind = XA_REF_CAP;
    } else if (first_in_window(t_oc, t_report, window_ticks, extis, nextis, &r.t)) {
        r.kind = XA_REF_EXTI;
    } else if (cal_ticks >= 0) {
        r.t = t_oc + (uint32_t)cal_ticks;
        r.kind = XA_REF_OCCAL;
    } else {
        r.t = t_oc;
        r.kind = XA_REF_OC;
    }
    return r;
}

/* ---- statistics ------------------------------------------------------------------------- */

void xa_stats_reset(xa_stats_t *s)
{
    memset(s, 0, sizeof(*s));
}

void xa_stats_add(xa_stats_t *s, uint32_t ticks)
{
    double x = (double)ticks;
    s->n++;
    double d = x - s->mean;
    s->mean += d / (double)s->n;
    s->m2 += d * (x - s->mean);
    if (s->n == 1 || ticks < s->min) {
        s->min = ticks;
    }
    if (s->n == 1 || ticks > s->max) {
        s->max = ticks;
    }
}

uint32_t xa_stats_mean(const xa_stats_t *s)
{
    return s->n ? (uint32_t)(s->mean + 0.5) : 0;
}

uint32_t xa_stats_sd(const xa_stats_t *s)
{
    if (s->n < 2) {
        return 0;
    }
    double var = s->m2 / (double)s->n;
    return (uint32_t)(sqrt(var > 0 ? var : 0) + 0.5);
}

/* ---- USB frame phase -------------------------------------------------------------------- */

uint32_t xa_phase(uint32_t t, uint32_t t_sof, uint32_t period)
{
    if (period == 0) {
        return 0;
    }
    int32_t d = xa_tdiff(t, t_sof);
    if (d >= 0) {
        return (uint32_t)d % period;
    }
    uint32_t back = (uint32_t)(-(int64_t)d) % period;
    return back ? period - back : 0;
}

void xa_hist_reset(xa_hist_t *h)
{
    memset(h, 0, sizeof(*h));
}

void xa_hist_add(xa_hist_t *h, uint32_t phase, uint32_t period)
{
    if (period == 0) {
        return;
    }
    uint64_t bin = (uint64_t)phase * XA_PHASE_BINS / period;
    if (bin >= XA_PHASE_BINS) {
        bin = XA_PHASE_BINS - 1;
    }
    h->bins[bin]++;
    h->n++;
}

uint32_t xa_hist_chi2_x100(const xa_hist_t *h)
{
    if (h->n == 0) {
        return 0;
    }
    /* chi2 = sum (o - e)^2 / e with e = n / B  ->  B * sum (o - n/B)^2 / n
     *      = (B * sum o^2 - n^2) / n ; exact in 64-bit integers */
    uint64_t sum_sq = 0;
    for (unsigned i = 0; i < XA_PHASE_BINS; i++) {
        sum_sq += (uint64_t)h->bins[i] * h->bins[i];
    }
    uint64_t num = (uint64_t)XA_PHASE_BINS * sum_sq - (uint64_t)h->n * h->n;
    return (uint32_t)((num * 100u + h->n / 2u) / h->n);
}

/* ---- HID report ------------------------------------------------------------------------- */

/* LUFA reads each short item payload before checking remaining bytes. */
bool xa_descriptor_complete(const uint8_t *data, size_t len)
{
    if (!data || !len) return false;
    while (len) {
        uint8_t tag = *data++;
        size_t n = tag & 3u;
        if (n == 3) n = 4;
        if (tag == 0xfe || n > --len) return false;
        data += n;
        len -= n;
    }
    return true;
}

int xa_report_bit(const uint8_t *report, size_t len, size_t bit_index, bool with_id)
{
    size_t byte = bit_index / 8u + (with_id ? 1u : 0u);
    if (byte >= len) {
        return -1;
    }
    return (report[byte] >> (bit_index % 8u)) & 1;
}

/* normalize into out (NUL-terminated): drop C0/C1 controls and DEL, trim, collapse spaces,
 * ASCII lower case */
static size_t norm(const char *s, char *out, size_t cap)
{
    size_t n = 0;
    bool space = false;
    for (const unsigned char *p = (const unsigned char *)s; *p && n + 1 < cap; p++) {
        unsigned char ch = *p;
        if (ch < 0x20 || (ch >= 0x7F && ch <= 0x9F)) {
            continue;
        }
        if (ch == ' ') {
            space = n > 0;
            continue;
        }
        if (space && n + 2 < cap) {
            out[n++] = ' ';
        }
        space = false;
        out[n++] = (char)((ch >= 'A' && ch <= 'Z') ? ch + 32 : ch);
    }
    out[n] = '\0';
    return n;
}

bool xa_text_repeats_serial(const char *text, const char *serial)
{
    char t[128], s[128];
    if (!text || !serial) {
        return false;
    }
    size_t tn = norm(text, t, sizeof(t));
    size_t sn = norm(serial, s, sizeof(s));
    if (sn == 0) {
        return false;
    }
    if (tn == sn && memcmp(t, s, sn) == 0) {
        return true;
    }
    return sn >= 4 && strstr(t, s) != NULL;
}

/* ---- output lines ----------------------------------------------------------------------- */

int xa_fmt_edge_line(char *buf, size_t n, const xa_edge_line_t *e, const xa_poll_t *p)
{
    char lat[16], phase[16];
    xa_fmt_us(lat, sizeof(lat), e->latency_ticks);
    if (e->phase_valid) {
        xa_fmt_us(phase, sizeof(phase), e->phase_ticks);
    } else {
        strcpy(phase, "na");
    }
    int w = snprintf(buf, n, "%s;%lu;%lu;%lu;%lu;%lu;%lu;%lu;%lu;trial=%lu;lat_us=%s;phase_us=%s;ref=%s\r\n",
                     e->press ? "press" : "release",
                     (unsigned long)e->count,
                     (unsigned long)round_div(e->latency_ticks, XA_TICKS_PER_US),
                     (unsigned long)round_div(e->avg_ticks, XA_TICKS_PER_US),
                     (unsigned long)round_div(e->sd_ticks, XA_TICKS_PER_US),
                     (unsigned long)p->hz, (unsigned long)p->avg_us,
                     (unsigned long)p->config_hz, (unsigned long)p->samples,
                     (unsigned long)e->trial, lat, phase, xa_ref_name(e->ref));
    return (w < 0 || (size_t)w >= n) ? -1 : w;
}

int xa_fmt_miss_line(char *buf, size_t n, uint32_t trial, bool press, xa_miss_t why)
{
    static const char *const reasons[] = {"timeout", "early", "stuck"};
    int w = snprintf(buf, n, "miss;trial=%lu;edge=%s;reason=%s\r\n", (unsigned long)trial,
                     press ? "press" : "release", reasons[why]);
    return (w < 0 || (size_t)w >= n) ? -1 : w;
}

static int fmt_edge_stats(char *buf, size_t n, const char *name, const xa_stats_t *s)
{
    char avg[16], sd[16], mn[16], mx[16];
    xa_fmt_us(avg, sizeof(avg), xa_stats_mean(s));
    xa_fmt_us(sd, sizeof(sd), xa_stats_sd(s));
    xa_fmt_us(mn, sizeof(mn), s->n ? s->min : 0);
    xa_fmt_us(mx, sizeof(mx), s->n ? s->max : 0);
    return snprintf(buf, n, "%s_n=%lu;%s_avg_us=%s;%s_sd_us=%s;%s_min_us=%s;%s_max_us=%s;",
                    name, (unsigned long)s->n, name, avg, name, sd, name, mn, name, mx);
}

int xa_fmt_summary(char *buf, size_t n, const xa_summary_t *s)
{
    char press[160], release[160], frame[16];
    fmt_edge_stats(press, sizeof(press), "press", &s->press);
    fmt_edge_stats(release, sizeof(release), "release", &s->release);
    xa_fmt_us(frame, sizeof(frame), s->frame_ticks);
    uint32_t chi2 = xa_hist_chi2_x100(&s->phase);
    /* at least 8 samples per bin before the uniformity verdict means anything */
    const char *ok = s->phase.n < 8u * XA_PHASE_BINS ? "na" : (chi2 <= XA_PHASE_CHI2_LIMIT_X100 ? "1" : "0");
    const char *warn = "none";
    if (s->poll_interval_us && s->jitter_us < s->poll_interval_us) {
        warn = "jitter_below_poll_interval";
    } else if (s->ref_count[XA_REF_OC] > 0) {
        warn = "ref_oc_includes_opto_delay";
    }
    int w = snprintf(buf, n,
                     "SUMMARY;trials=%lu;%s%smiss=%lu;ref_cap=%lu;ref_exti=%lu;ref_occal=%lu;ref_oc=%lu;"
                     "frame_us=%s;phase_n=%lu;phase_chi2=%lu.%02lu;phase_ok=%s;warn=%s\r\n",
                     (unsigned long)s->trials_done, press, release, (unsigned long)s->miss,
                     (unsigned long)s->ref_count[XA_REF_CAP], (unsigned long)s->ref_count[XA_REF_EXTI],
                     (unsigned long)s->ref_count[XA_REF_OCCAL], (unsigned long)s->ref_count[XA_REF_OC],
                     frame, (unsigned long)s->phase.n, (unsigned long)(chi2 / 100u),
                     (unsigned long)(chi2 % 100u), ok, warn);
    return (w < 0 || (size_t)w >= n) ? -1 : w;
}

/* ---- commands --------------------------------------------------------------------------- */

static bool word(const char *line, const char *w, const char **rest)
{
    size_t n = strlen(w);
    if (strncmp(line, w, n) != 0 || (line[n] != '\0' && line[n] != ' ')) {
        return false;
    }
    const char *p = line + n;
    while (*p == ' ') {
        p++;
    }
    *rest = p;
    return true;
}

xa_cmd_t xa_parse_command(const char *line)
{
    xa_cmd_t c = {XA_CMD_NONE, 0, NULL};
    const char *rest;
    uint32_t v;
    if (word(line, "START", &rest)) {
        c.kind = *rest ? XA_CMD_BAD : XA_CMD_START;
    } else if (word(line, "STOP", &rest)) {
        c.kind = *rest ? XA_CMD_BAD : XA_CMD_STOP;
    } else if (word(line, "RUN", &rest)) {
        if (parse_u32(rest, &v) == 0 && v >= 1 && v <= 100000) {
            c.kind = XA_CMD_RUN;
            c.n = v;
        } else {
            c.kind = XA_CMD_BAD;
        }
    } else if (word(line, "SELFTEST", &rest)) {
        c.kind = XA_CMD_SELFTEST;
        const char *r2;
        if (word(rest, "OPTO", &r2)) {
            c.kind = XA_CMD_SELFTEST_OPTO;
            rest = r2;
        }
        if (*rest) {
            if (parse_u32(rest, &v) == 0 && v >= 1 && v <= 10000) {
                c.n = v;
            } else {
                c.kind = XA_CMD_BAD;
            }
        }
    } else if (word(line, "CAL", &rest)) {
        c.kind = strcmp(rest, "CLEAR") == 0 ? XA_CMD_CAL_CLEAR : XA_CMD_BAD;
    } else if (word(line, "CFG", &rest)) {
        c.kind = XA_CMD_CFG;
        c.args = rest;
    } else if (word(line, "AUTO", &rest)) {
        c.kind = *rest ? XA_CMD_BAD : XA_CMD_AUTO;
    } else if (word(line, "PROBE", &rest)) {
        c.kind = *rest ? XA_CMD_BAD : XA_CMD_PROBE;
    }
    return c;
}

/* ---- self test -------------------------------------------------------------------------- */

bool xa_selftest_pass(const xa_selftest_t *t, uint32_t window_ticks)
{
    uint32_t limit = t->opto ? window_ticks : XA_TICKS_PER_US;
    uint32_t fall_limit = (!t->opto && t->open_drain) ? 5u * XA_TICKS_PER_US : limit;
    if (t->lost || t->rise.n == 0 || t->fall.n == 0) {
        return false;
    }
    return t->rise.max <= limit && t->fall.max <= fall_limit;
}

int xa_fmt_selftest(char *buf, size_t n, const xa_selftest_t *t, uint32_t window_ticks)
{
    char rise[160], fall[160], exti[160];
    fmt_edge_stats(rise, sizeof(rise), "rise", &t->rise);
    fmt_edge_stats(fall, sizeof(fall), "fall", &t->fall);
    if (t->exti_n) {
        fmt_edge_stats(exti, sizeof(exti), "exti", &t->exti);
    } else {
        strcpy(exti, "exti_n=0;");
    }
    int w = snprintf(buf, n, "SELFTEST;path=%s;out=%s;n=%lu;lost=%lu;%s%s%sres_ns=10;result=%s\r\n",
                     t->opto ? "opto" : "direct", t->open_drain ? "od" : "pp",
                     (unsigned long)t->n, (unsigned long)t->lost,
                     rise, fall, exti, xa_selftest_pass(t, window_ticks) ? "PASS" : "FAIL");
    return (w < 0 || (size_t)w >= n) ? -1 : w;
}

/* ---- manual presses --------------------------------------------------------------------- */

bool xa_manual_ref(const uint32_t *caps, unsigned ncaps, bool complete, uint32_t t_after,
                   uint32_t t_rep, uint32_t quiet_ticks, uint32_t max_ticks, uint32_t *ref)
{
    /* a capture counts when after t_after, not after t_rep, and at most max_ticks before it */
    int last = -1, first_ok = -1;
    for (unsigned i = 0; i < ncaps; i++) {
        int32_t age = xa_tdiff(t_rep, caps[i]);
        if (xa_tdiff(caps[i], t_after) > 0 && age >= 0 && (uint32_t)age <= max_ticks) {
            if (first_ok < 0) {
                first_ok = (int)i;
            }
            last = (int)i;
        }
    }
    if (last < 0) {
        return false;
    }
    int i = last;
    while (i > first_ok && (uint32_t)xa_tdiff(caps[i], caps[i - 1]) < quiet_ticks) {
        i--;
    }
    if (i == 0 && !complete) {
        return false;          /* earlier edges of this burst may have been dropped */
    }
    if (i == first_ok && i > 0 && (uint32_t)xa_tdiff(caps[i], caps[i - 1]) < quiet_ticks) {
        /* the burst continues before the window (t_after or max_ticks): its start is older
         * than this button change may use */
        return false;
    }
    *ref = caps[i];
    return true;
}

/* ---- probe ------------------------------------------------------------------------------ */

xa_probe_verdict_t xa_probe_verdict(const xa_probe_t *p)
{
    if (!p->mouse) {
        return XA_PROBE_NO_MOUSE;
    }
    if (p->samples == 0 || p->edges > 0 || (p->high != 0 && p->high != p->samples)) {
        return XA_PROBE_ACTIVE;
    }
    return p->high == p->samples ? XA_PROBE_OK : XA_PROBE_LOW;
}

int xa_fmt_probe(char *buf, size_t n, const xa_probe_t *p)
{
    static const char *const names[] = {"ok", "low", "active", "no_mouse"};
    int w = snprintf(buf, n, "PROBE;samples=%lu;high=%lu;edges=%lu;weak=%d;verdict=%s\r\n",
                     (unsigned long)p->samples, (unsigned long)p->high, (unsigned long)p->edges,
                     p->weak ? 1 : 0, names[xa_probe_verdict(p)]);
    return (w < 0 || (size_t)w >= n) ? -1 : w;
}
