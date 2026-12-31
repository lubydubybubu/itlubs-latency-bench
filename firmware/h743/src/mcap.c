/* Motion capture stream (MCAP): see mcap.h. No HAL here. */
#include "mcap.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ctl.h"
#include "timebase.h"

_Static_assert((MCAP_RING & (MCAP_RING - 1u)) == 0, "MCAP_RING: power of two");
_Static_assert(MCAP_LINE_BYTES % 3u == 0, "MCAP_LINE_BYTES: whole base64 groups");
_Static_assert(54u + MCAP_LINE_BYTES / 3u * 4u <= CTL_LINE_MAX, "MCD line fits out()");
_Static_assert((uint64_t)MCAP_MAX_MS * (TB_HZ / 1000u) < 0xffffffffull, "t= and dt fit 32 bits");

#define MS_TICKS(ms) ((uint64_t)(ms) * (TB_HZ / 1000u))
/* a line goes out early once this many samples wait: at ~6 packed bytes each
 * (8 kHz: dt 3 bytes, small dx/dy) that is more than one line */
#define MCAP_LINE_MIN_SAMPLES 96u

enum { MC_IDLE = 0, MC_ARMED, MC_CAPTURE, MC_ENDING };

static struct {
    int state;
    uint32_t ms;
    uint8_t ifc, ifnum;
    uint8_t start_owed;  /* MCAP;state=capture not printed yet */
    uint8_t gap_pending; /* usbh flagged a loss (any interface) since the last stored sample */
    uint8_t drop_pending;
    const char *why;
    uint64_t t0, end, last_t;
    uint32_t n, drop, lost, clip; /* n = stored samples */
    uint32_t head, tail;          /* ring indices (free-running); tail = global index of the first unsent sample */
    uint32_t sent_t;              /* ticks since sample 0 of the last sample sent */
    uint32_t seq;                 /* MCD lines sent (s= of the next one) */
    uint32_t period_ns;           /* the captured interface's report period and transactions per interval */
    uint8_t hb;
    uint64_t last_send;
} mc;
static struct mcap_sample ring[MCAP_RING];

int mcap_busy(void) { return mc.state != MC_IDLE; }

void mcap_cancel(void) { memset(&mc, 0, sizeof(mc)); }

static void finish(const char *why)
{
    if (mc.state != MC_CAPTURE && mc.state != MC_ARMED) return;
    mc.why = why;
    mc.state = MC_ENDING;
}

void mcap_dut_gone(void)
{
    if (mc.state == MC_ARMED) mcap_cancel(); /* nothing captured: nothing to print */
    else finish("dut");
}

void mcap_command(const char *a1, const char *a2, int dut_ready, int busy)
{
    if (a1 && !strcmp(a1, "OFF") && !a2) {
        if (mc.state == MC_ARMED) mcap_cancel();
        else finish("off");
        out("MCAP;state=%s", mc.state == MC_IDLE ? "idle" : "ending");
        return;
    }
    char *end = 0;
    long ms = a1 ? strtol(a1, &end, 10) : 0;
    if (!a1 || *end || a2 || ms < (long)MCAP_MIN_MS || ms > (long)MCAP_MAX_MS) {
        out("ERR;cmd=MCAP;reason=args");
        return;
    }
    if (busy) {
        out("ERR;cmd=MCAP;reason=busy");
        return;
    }
    if (!dut_ready) {
        out("ERR;cmd=MCAP;reason=nodut");
        return;
    }
    mcap_cancel();
    mc.state = MC_ARMED;
    mc.ms = (uint32_t)ms;
    out("MCAP;state=armed;ms=%lu;max=%lu;tb_hz=%lu", (unsigned long)mc.ms, (unsigned long)MCAP_MAX_SAMPLES,
        (unsigned long)TB_HZ);
}

static int16_t clamp16(int32_t v, int *clipped)
{
    if (v > 32767) return *clipped = 1, 32767;
    if (v < -32768) return *clipped = 1, -32768;
    return (int16_t)v;
}
static int8_t clamp8(int32_t v, int *clipped)
{
    if (v > 127) return *clipped = 1, 127;
    if (v < -128) return *clipped = 1, -128;
    return (int8_t)v;
}

static void store(uint64_t t, int32_t dx, int32_t dy, int32_t wheel, uint32_t buttons)
{
    if (mc.n + mc.drop >= MCAP_MAX_SAMPLES) {
        finish("max");
        return;
    }
    if (mc.head - mc.tail >= MCAP_RING) { /* the CDC fell behind by a whole ring */
        mc.drop++;
        mc.drop_pending = 1;
        return;
    }
    int clipped = 0;
    struct mcap_sample *s = &ring[mc.head & (MCAP_RING - 1u)];
    s->dt = mc.n ? (uint32_t)(t > mc.last_t ? t - mc.last_t : 0) : 0;
    s->dx = clamp16(dx, &clipped);
    s->dy = clamp16(dy, &clipped);
    s->wheel = clamp8(wheel, &clipped);
    s->buttons = (uint8_t)buttons;
    s->flags = (uint8_t)((mc.gap_pending ? MCAP_F_GAP : 0u) | (mc.drop_pending ? MCAP_F_DROP : 0u));
    s->pad = 0;
    if (mc.gap_pending) mc.lost++;
    if (clipped) mc.clip++;
    mc.gap_pending = mc.drop_pending = 0;
    mc.last_t = t;
    mc.head++;
    mc.n++;
    if (mc.n + mc.drop >= MCAP_MAX_SAMPLES) finish("max");
}

void mcap_report(uint8_t ifc, uint8_t ifnum, uint64_t t, int32_t dx, int32_t dy, int32_t wheel, uint32_t buttons,
                 int gap)
{
    if (mc.state == MC_ARMED) {
        if (!dx && !dy) return;
        mc.state = MC_CAPTURE;
        mc.ifc = ifc;
        mc.ifnum = ifnum;
        mcap_port_ifc(ifc, &mc.period_ns, &mc.hb);
        mc.t0 = t;
        mc.end = t + MS_TICKS(mc.ms);
        mc.start_owed = 1;
        store(t, dx, dy, wheel, buttons);
        return;
    }
    if (mc.state != MC_CAPTURE) return;
    /* usbh's gap flag rides on the next queued report of any interface: a loss
     * seen on another one may have been a report of the captured interface */
    if (gap) mc.gap_pending = 1;
    if (ifc != mc.ifc) return;
    if (t >= mc.end) {
        finish("time");
        return;
    }
    store(t, dx, dy, wheel, buttons);
}

/* ---- packing ---- */
static int uvarint(uint32_t v, uint8_t *o)
{
    int k = 0;
    while (v >= 0x80u) {
        o[k++] = (uint8_t)(v | 0x80u);
        v >>= 7;
    }
    o[k++] = (uint8_t)v;
    return k;
}
static uint32_t zigzag(int32_t v) { return ((uint32_t)v << 1) ^ (uint32_t)(v >> 31); }

int mcap_pack(const struct mcap_sample *s, int with_btn, uint8_t *o)
{
    uint8_t f = (uint8_t)(s->flags & (MCAP_F_GAP | MCAP_F_DROP));
    if (with_btn) f |= MCAP_F_BTN;
    if (s->wheel) f |= MCAP_F_WHEEL;
    if (s->dx || s->dy) f |= MCAP_F_XY;
    int k = 0;
    o[k++] = f;
    k += uvarint(s->dt, o + k);
    if (f & MCAP_F_XY) {
        k += uvarint(zigzag(s->dx), o + k);
        k += uvarint(zigzag(s->dy), o + k);
    }
    if (f & MCAP_F_BTN) o[k++] = s->buttons;
    if (f & MCAP_F_WHEEL) k += uvarint(zigzag(s->wheel), o + k);
    return k;
}

int mcap_base64(const uint8_t *in, int n, char *o)
{
    static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int k = 0;
    for (int i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < n) v |= (uint32_t)in[i + 1] << 8;
        if (i + 2 < n) v |= in[i + 2];
        o[k++] = b64[(v >> 18) & 63u];
        o[k++] = b64[(v >> 12) & 63u];
        o[k++] = i + 1 < n ? b64[(v >> 6) & 63u] : '=';
        o[k++] = i + 2 < n ? b64[v & 63u] : '=';
    }
    o[k] = 0;
    return k;
}

/* one MCD line from the unsent samples; returns 0 when the CDC took it */
static int send_line(void)
{
    uint8_t bytes[MCAP_LINE_BYTES];
    char line[CTL_LINE_MAX + 1];
    int nb = 0;
    uint32_t avail = mc.head - mc.tail, m = 0, t = mc.sent_t, t_first = 0;
    uint8_t prev_btn = 0;
    for (; m < avail; m++) {
        const struct mcap_sample *s = &ring[(mc.tail + m) & (MCAP_RING - 1u)];
        uint8_t tmp[MCAP_SAMPLE_MAX];
        int k = mcap_pack(s, m == 0 || s->buttons != prev_btn, tmp);
        if (nb + k > (int)MCAP_LINE_BYTES) break;
        memcpy(bytes + nb, tmp, (size_t)k);
        nb += k;
        t += s->dt;
        if (m == 0) t_first = t;
        prev_btn = s->buttons;
    }
    int h = snprintf(line, sizeof line, "MCD;s=%lu;i=%lu;n=%lu;t=%lu;b=", (unsigned long)mc.seq, (unsigned long)mc.tail, (unsigned long)m,
                     (unsigned long)t_first);
    mcap_base64(bytes, nb, line + h);
    if (out("%s", line)) return -1; /* CDC busy: the same samples next pass */
    mc.tail += m;
    mc.sent_t = t;
    mc.seq++;
    return 0;
}

void mcap_poll(uint64_t now, int cdc_free)
{
    if (mc.state == MC_CAPTURE && now >= mc.end) finish("time");
    if (mc.state != MC_CAPTURE && mc.state != MC_ENDING) return;
    if (!cdc_free) return;
    if (mc.start_owed) {
        if (out("MCAP;state=capture;if=%u;tb_hz=%lu;period_ns=%lu;hb=%u", mc.ifnum, (unsigned long)TB_HZ,
                (unsigned long)mc.period_ns, mc.hb) == 0)
            mc.start_owed = 0;
        return;
    }
    uint32_t avail = mc.head - mc.tail;
    if (avail) {
        if (mc.state == MC_CAPTURE && avail < MCAP_LINE_MIN_SAMPLES && now - mc.last_send < MS_TICKS(MCAP_FLUSH_MS))
            return;
        if (send_line() == 0) mc.last_send = now;
        return;
    }
    if (mc.state != MC_ENDING) return;
    unsigned long dur_us = (unsigned long)((uint64_t)mc.sent_t * 1000000u / TB_HZ);
    if (out("MCAP;state=done;n=%lu;lines=%lu;drop=%lu;lost=%lu;clip=%lu;if=%u;tb_hz=%lu;period_ns=%lu;hb=%u;dur_us=%lu;"
            "why=%s",
            (unsigned long)mc.n, (unsigned long)mc.seq, (unsigned long)mc.drop, (unsigned long)mc.lost,
            (unsigned long)mc.clip, mc.ifnum, (unsigned long)TB_HZ, (unsigned long)mc.period_ns, mc.hb, dur_us,
            mc.why ? mc.why : "off") == 0)
        mcap_cancel();
}
