/* Host test for the motion capture stream (src/mcap.c, linked unchanged).
 * Build and run: make -C firmware/h743/test
 *
 * out() is the test's own (ctl.c is not linked): it can refuse writes (CDC
 * busy), decodes every MCD line it accepts with an independent decoder (the
 * page's format: base64, LEB128, zigzag) and keeps the other lines. Checks:
 * packing and base64 vectors; argument/busy/nodut replies; start at the first
 * motion report of one interface; every sample of 1/4/8/16 kHz streams
 * arrives exactly once with its dt, dx, dy, buttons and wheel; refused writes
 * are retried with the same samples; a CDC that stops reading overflows the
 * ring and the drop is counted and flagged; usbh gaps (own and other
 * interface) flagged and counted; clamping; end on time, sample limit, OFF,
 * DUT loss; STOP prints nothing more; every line fits out(). */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ctl.h"
#include "mcap.h"
#include "timebase.h"

static int n;
#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "FAIL %s:%d (case %d): %s\n", __FILE__, __LINE__, n, #cond); \
            exit(1);                                                                   \
        }                                                                              \
    } while (0)

/* ---- decoded stream ---- */
struct dec {
    uint64_t t; /* ticks since sample 0 */
    uint32_t dt;
    int32_t dx, dy, wheel;
    uint32_t buttons;
    uint8_t flags;
};
#define DEC_MAX (MCAP_MAX_SAMPLES + 16)
static struct dec dec[DEC_MAX];
static uint32_t ndec, nmcd, max_line;
static uint64_t dec_t;
static uint32_t dec_btn;

#define MAXL 64
static char lines[MAXL][CTL_LINE_MAX + 1]; /* non-MCD lines */
static int nl, busy;                       /* busy > 0: the next `busy` writes fail; busy < 0: all fail */

static int b64v(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}
static int unb64(const char *s, uint8_t *o)
{
    int k = 0, len = (int)strlen(s);
    CHECK(len % 4 == 0);
    for (int i = 0; i < len; i += 4) {
        int a = b64v(s[i]), b = b64v(s[i + 1]), c = s[i + 2] == '=' ? 0 : b64v(s[i + 2]), d = s[i + 3] == '=' ? 0 : b64v(s[i + 3]);
        CHECK(a >= 0 && b >= 0 && c >= 0 && d >= 0);
        uint32_t v = (uint32_t)(a << 18 | b << 12 | c << 6 | d);
        o[k++] = (uint8_t)(v >> 16);
        if (s[i + 2] != '=') o[k++] = (uint8_t)(v >> 8);
        if (s[i + 3] != '=') o[k++] = (uint8_t)v;
    }
    return k;
}
static uint32_t rd_uv(const uint8_t *b, int *p, int nb)
{
    uint32_t v = 0;
    for (int sh = 0;; sh += 7) {
        CHECK(*p < nb && sh <= 28);
        uint8_t c = b[(*p)++];
        v |= (uint32_t)(c & 0x7f) << sh;
        if (!(c & 0x80)) return v;
    }
}
static int32_t unzz(uint32_t v) { return (int32_t)(v >> 1) ^ -(int32_t)(v & 1); }

static void decode_mcd(const char *s)
{
    unsigned long seq, i, cnt, t;
    int off = 0;
    CHECK(sscanf(s, "MCD;s=%lu;i=%lu;n=%lu;t=%lu;b=%n", &seq, &i, &cnt, &t, &off) == 4 && off > 0);
    CHECK(seq == nmcd); /* line sequence runs on from 0 */
    CHECK(i == ndec); /* lines run on: no sample lost or repeated between the ring and the host */
    CHECK(cnt >= 1);
    uint8_t b[1024];
    int nb = unb64(s + off, b), p = 0;
    CHECK(nb <= (int)MCAP_LINE_BYTES);
    for (unsigned long k = 0; k < cnt; k++) {
        CHECK(ndec < DEC_MAX);
        struct dec *d = &dec[ndec];
        CHECK(p < nb);
        uint8_t f = b[p++];
        CHECK(!(f & ~0x1fu));
        d->flags = f;
        d->dt = rd_uv(b, &p, nb);
        d->dx = d->dy = d->wheel = 0;
        if (f & MCAP_F_XY) {
            d->dx = unzz(rd_uv(b, &p, nb));
            d->dy = unzz(rd_uv(b, &p, nb));
            CHECK(d->dx || d->dy);
        }
        if (k == 0) CHECK(f & MCAP_F_BTN); /* every line restates the buttons */
        if (f & MCAP_F_BTN) {
            CHECK(p < nb);
            dec_btn = b[p++];
        }
        d->buttons = dec_btn;
        if (f & MCAP_F_WHEEL) {
            d->wheel = unzz(rd_uv(b, &p, nb));
            CHECK(d->wheel);
        }
        dec_t = ndec ? dec_t + d->dt : 0;
        d->t = dec_t;
        if (k == 0) CHECK(t == dec_t);
        ndec++;
    }
    CHECK(p == nb); /* whole samples only */
    nmcd++;
}

int out(const char *fmt, ...)
{
    if (busy < 0) return -1;
    if (busy > 0) {
        busy--;
        return -1;
    }
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    int len = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    CHECK(len >= 0 && len <= CTL_LINE_MAX); /* fits ctl.c out() */
    if ((uint32_t)len > max_line) max_line = (uint32_t)len;
    if (!strncmp(buf, "MCD;", 4)) {
        decode_mcd(buf);
        return 0;
    }
    memcpy(lines[nl % MAXL], buf, (size_t)len + 1); /* len <= CTL_LINE_MAX, checked above */
    nl++;
    return 0;
}

/* usbh side of a composite DUT: interface 0 = an 8 kHz mouse, 1 = a 1 kHz keyboard, 2 = 16 kHz high-bandwidth */
void mcap_port_ifc(uint8_t ifc, uint32_t *period_ns, uint8_t *hb)
{
    static const uint32_t per[] = {125000, 1000000, 62500};
    *period_ns = ifc < 3 ? per[ifc] : 0;
    *hb = ifc == 2 ? 2 : ifc < 3 ? 1 : 0;
}

static const char *last(void) { return nl ? lines[(nl - 1) % MAXL] : ""; }
static int seen(const char *prefix)
{
    for (int i = nl > MAXL ? nl - MAXL : 0; i < nl; i++)
        if (!strncmp(lines[i % MAXL], prefix, strlen(prefix))) return 1;
    return 0;
}
static unsigned long field(const char *line, const char *key)
{
    const char *p = strstr(line, key);
    CHECK(p);
    return strtoul(p + strlen(key), 0, 10);
}
static void reset(void)
{
    mcap_cancel();
    nl = 0;
    busy = 0;
    ndec = nmcd = 0;
    dec_t = 0;
    dec_btn = 0;
}

/* ---- synthetic DUT ---- */
static uint32_t rng = 1;
static uint32_t rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}
struct src {
    uint64_t t;
    int32_t dx, dy, wheel;
    uint32_t buttons;
};
#define SRC_MAX (MCAP_MAX_SAMPLES + 16)
static struct src src[SRC_MAX];

static const uint64_t T0 = 1000000007ull; /* the board clock is well past zero */
#define US(x) ((uint64_t)((x) * (TB_HZ / 1000000u)))

/* one run of reports every period_ns (± jitter ns), moving; returns reports fed */
static uint32_t gen(uint32_t count, uint32_t period_ns, uint32_t jitter_ns)
{
    uint64_t t = T0;
    for (uint32_t i = 0; i < count; i++) {
        int64_t j = jitter_ns ? (int64_t)(rnd() % (2u * jitter_ns + 1u)) - (int64_t)jitter_ns : 0;
        src[i].t = t + (uint64_t)((int64_t)US(0) + j / 5); /* 5 ns ticks */
        src[i].dx = (int32_t)(rnd() % 41u) - 20;
        src[i].dy = (int32_t)(rnd() % 301u) - 150;
        if (i == 0 && !src[i].dx && !src[i].dy) src[i].dx = 1;
        src[i].wheel = rnd() % 50u == 0 ? (int32_t)(rnd() % 3u) - 1 : 0;
        src[i].buttons = (i / 1000u) % 2u ? 1u : 0u;
        t += period_ns / 5u;
    }
    return count;
}
/* feed src[0..count) with `per_pass` reports per main-loop pass */
static void feed(uint32_t count, uint32_t per_pass, uint8_t ifc)
{
    for (uint32_t i = 0; i < count; i++) {
        mcap_report(ifc, 3, src[i].t, src[i].dx, src[i].dy, src[i].wheel, src[i].buttons, 0);
        if ((i + 1) % per_pass == 0) mcap_poll(src[i].t, 1);
    }
}
static void drain(uint64_t now, int passes)
{
    for (int i = 0; i < passes; i++) mcap_poll(now, 1);
}
static void check_exact(uint32_t count)
{
    CHECK(ndec == count);
    for (uint32_t i = 0; i < count; i++) {
        CHECK(dec[i].t == src[i].t - src[0].t);
        CHECK(dec[i].dx == src[i].dx && dec[i].dy == src[i].dy);
        CHECK(dec[i].wheel == src[i].wheel);
        CHECK(dec[i].buttons == (src[i].buttons & 0xffu));
        CHECK(dec[i].flags == ((src[i].dx || src[i].dy ? MCAP_F_XY : 0) | (src[i].wheel ? MCAP_F_WHEEL : 0) |
                               (dec[i].flags & MCAP_F_BTN)));
    }
}

int main(void)
{
    char cmd_ms[16];

    /* packing vectors */
    n = 1;
    {
        uint8_t o[MCAP_SAMPLE_MAX];
        struct mcap_sample s = {.dt = 25000, .dx = 1, .dy = -1, .buttons = 5, .wheel = -2};
        int k = mcap_pack(&s, 1, o);
        /* flags XY|BTN|WHEEL, dt 25000 = a8 c3 01, dx 1 -> 2, dy -1 -> 1, btn 5, wheel -2 -> 3 */
        const uint8_t want[] = {MCAP_F_XY | MCAP_F_BTN | MCAP_F_WHEEL, 0xa8, 0xc3, 0x01, 0x02, 0x01, 0x05, 0x03};
        CHECK(k == (int)sizeof want && !memcmp(o, want, sizeof want));
        struct mcap_sample z = {.dt = 0, .flags = MCAP_F_GAP | MCAP_F_DROP};
        k = mcap_pack(&z, 0, o);
        CHECK(k == 2 && o[0] == (MCAP_F_GAP | MCAP_F_DROP) && o[1] == 0);
        struct mcap_sample big = {.dt = 0xffffffffu, .dx = -32768, .dy = 32767, .wheel = -128, .buttons = 0xff};
        k = mcap_pack(&big, 1, o);
        CHECK(k == MCAP_SAMPLE_MAX); /* the largest sample */
        char b[16];
        CHECK(mcap_base64((const uint8_t *)"Man", 3, b) == 4 && !strcmp(b, "TWFu"));
        CHECK(mcap_base64((const uint8_t *)"Ma", 2, b) == 4 && !strcmp(b, "TWE="));
        CHECK(mcap_base64((const uint8_t *)"M", 1, b) == 4 && !strcmp(b, "TQ=="));
        CHECK(mcap_base64((const uint8_t *)"", 0, b) == 0 && !b[0]);
    }

    /* arguments, busy, no DUT */
    n = 2;
    reset();
    const char *bad[] = {"99", "20001", "0", "-5", "1000x", "abc"};
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        mcap_command(bad[i], 0, 1, 0);
        CHECK(!strcmp(last(), "ERR;cmd=MCAP;reason=args"));
    }
    mcap_command(0, 0, 1, 0);
    CHECK(!strcmp(last(), "ERR;cmd=MCAP;reason=args"));
    mcap_command("1000", "5", 1, 0);
    CHECK(!strcmp(last(), "ERR;cmd=MCAP;reason=args"));
    mcap_command("1000", 0, 1, 1);
    CHECK(!strcmp(last(), "ERR;cmd=MCAP;reason=busy") && !mcap_busy());
    mcap_command("1000", 0, 0, 0);
    CHECK(!strcmp(last(), "ERR;cmd=MCAP;reason=nodut") && !mcap_busy());
    mcap_command("OFF", 0, 1, 0);
    CHECK(!strcmp(last(), "MCAP;state=idle"));
    mcap_command("1000", 0, 1, 0);
    CHECK(!strcmp(last(), "MCAP;state=armed;ms=1000;max=400000;tb_hz=200000000") && mcap_busy());
    mcap_command("OFF", 0, 1, 0); /* armed, nothing captured: idle, nothing more */
    CHECK(!strcmp(last(), "MCAP;state=idle") && !mcap_busy());
    drain(T0, 5);
    CHECK(ndec == 0 && nl == 13);

    /* start at the first motion report, one interface; exact stream at 1/4/8/16 kHz with jitter */
    static const struct {
        uint32_t period_ns, jitter_ns, ms, per_pass;
    } rates[] = {{1000000, 2000, 2000, 1}, {250000, 1000, 2000, 2}, {125000, 500, 3000, 4}, {62500, 300, 3000, 8}};
    for (unsigned r = 0; r < sizeof rates / sizeof rates[0]; r++) {
        n = 10 + (int)r;
        reset();
        snprintf(cmd_ms, sizeof cmd_ms, "%lu", (unsigned long)rates[r].ms);
        mcap_command(cmd_ms, 0, 1, 0);
        mcap_report(0, 3, T0 - US(500), 0, 0, 0, 1, 0); /* not moving: not the start */
        mcap_report(1, 4, T0 - US(400), 0, 0, 1, 0, 0); /* wheel only: not the start */
        drain(T0 - US(300), 3);
        CHECK(ndec == 0 && !seen("MCAP;state=capture"));
        uint32_t cnt = (uint32_t)((uint64_t)rates[r].ms * 1000000u / rates[r].period_ns) - 2u; /* inside the window */
        gen(cnt, rates[r].period_ns, rates[r].jitter_ns);
        feed(cnt, rates[r].per_pass, 0);
        mcap_report(1, 4, src[cnt - 1].t + 10, 5, 5, 0, 0, 0); /* another interface: ignored */
        CHECK(mcap_busy());
        drain(src[cnt - 1].t, 2000);
        CHECK(mcap_busy()); /* not over yet: the window runs on board time */
        drain(src[0].t + US((uint64_t)rates[r].ms * 1000u), 2000); /* the window starts at the first sample */
        CHECK(!mcap_busy());
        CHECK(seen("MCAP;state=capture;if=3;tb_hz=200000000;period_ns=125000;hb=1"));
        CHECK(field(last(), "lines=") == nmcd); /* the host can count every line, the tail included */
        CHECK(strstr(last(), ";period_ns=125000;hb=1;"));
        CHECK(!strncmp(last(), "MCAP;state=done;", 16));
        CHECK(field(last(), "n=") == cnt && field(last(), "drop=") == 0 && field(last(), "lost=") == 0 &&
              field(last(), "clip=") == 0 && field(last(), ";if=") == 3);
        CHECK(field(last(), "dur_us=") == (unsigned long)((src[cnt - 1].t - src[0].t) / (TB_HZ / 1000000u)));
        CHECK(strstr(last(), ";why=time"));
        check_exact(cnt);
        printf("mcap: %u Hz, %lu samples in %lu lines (%.1f per line), longest line %lu chars\n",
               (unsigned)(1000000000u / rates[r].period_ns), (unsigned long)cnt, (unsigned long)nmcd,
               (double)cnt / nmcd, (unsigned long)max_line);
    }

    /* refused writes: every line is rebuilt from the same samples until the CDC takes it */
    n = 20;
    reset();
    mcap_command("2000", 0, 1, 0);
    gen(8000, 125000, 500);
    for (uint32_t i = 0; i < 8000; i++) {
        mcap_report(0, 3, src[i].t, src[i].dx, src[i].dy, src[i].wheel, src[i].buttons, 0);
        if (i % 3 == 0) {
            busy = (int)(rnd() % 3u); /* 0..2 refusals in a row */
            mcap_poll(src[i].t, 1);
        }
    }
    busy = 0;
    mcap_command("OFF", 0, 1, 0);
    CHECK(!strcmp(last(), "MCAP;state=ending"));
    drain(src[7999].t, 3000);
    CHECK(!mcap_busy() && strstr(last(), ";why=off") && field(last(), "n=") == 8000 && field(last(), "drop=") == 0);
    check_exact(8000);

    /* no write while the CDC is busy (cdc_free = 0) */
    n = 21;
    reset();
    mcap_command("1000", 0, 1, 0);
    mcap_report(0, 3, T0, 1, 0, 0, 0, 0);
    for (int i = 0; i < 50; i++) mcap_poll(T0 + US(20000), 0);
    CHECK(ndec == 0 && !seen("MCAP;state=capture"));
    drain(T0 + US(20000), 3);
    CHECK(seen("MCAP;state=capture") && ndec == 1);
    reset();

    /* a host that stops reading: the ring fills, the rest is dropped and counted, the next stored sample flagged */
    n = 22;
    reset();
    mcap_command("3000", 0, 1, 0);
    uint32_t cnt = gen(40000, 62500, 300); /* 2.5 s at 16 kHz */
    for (uint32_t i = 0; i < cnt; i++) {
        mcap_report(0, 3, src[i].t, src[i].dx, src[i].dy, src[i].wheel, src[i].buttons, 0);
        if (i == MCAP_RING + 5000) busy = 0; /* the host reads again */
        else if (i == 100) busy = -1;        /* ... after it stalled at 100 */
        if (i % 8 == 0) mcap_poll(src[i].t, 1);
    }
    busy = 0;
    mcap_command("OFF", 0, 1, 0);
    drain(src[cnt - 1].t, 5000);
    CHECK(!mcap_busy());
    unsigned long got = field(last(), "n="), drop = field(last(), "drop=");
    CHECK(drop > 0 && got + drop == cnt && ndec == got);
    {
        uint32_t flagged = 0, k = 0;
        for (uint32_t i = 0; i < ndec; i++) {
            if (dec[i].flags & MCAP_F_DROP) {
                flagged++;
                CHECK(i > 0 && dec[i].dt > 2 * (62500 / 5)); /* spans the dropped samples */
            }
            /* every decoded sample is one of the source reports, in order */
            while (k < cnt && src[k].t - src[0].t != dec[i].t) k++;
            CHECK(k < cnt && dec[i].dx == src[k].dx && dec[i].dy == src[k].dy);
        }
        CHECK(flagged == 1);
    }
    printf("mcap: stalled host, %lu kept, %lu dropped and counted\n", got, drop);

    /* usbh gaps: own interface and another one; clamping */
    n = 23;
    reset();
    mcap_command("1000", 0, 1, 0);
    mcap_report(0, 3, T0, 3, 0, 0, 0, 0);
    mcap_report(0, 3, T0 + US(125), 40000, -40000, 300, 2, 1); /* gap on the report itself, clamped */
    mcap_report(0, 3, T0 + US(250), 0, 0, 0, 2, 0);            /* zero-motion report: kept */
    mcap_report(1, 4, T0 + US(300), 0, 0, 0, 0, 1);            /* gap flagged on another interface */
    mcap_report(0, 3, T0 + US(375), 1, 1, 0, 2, 0);
    mcap_report(0, 3, T0 + US(500), 1, 1, 0, 0, 0);
    mcap_command("OFF", 0, 1, 0);
    drain(T0 + US(600), 10);
    CHECK(ndec == 5);
    CHECK(dec[1].flags & MCAP_F_GAP && dec[1].dx == 32767 && dec[1].dy == -32768 && dec[1].wheel == 127 &&
          dec[1].buttons == 2);
    CHECK(!(dec[2].flags & (MCAP_F_GAP | MCAP_F_XY)) && dec[2].dx == 0 && dec[2].dt == US(125));
    CHECK(dec[3].flags & MCAP_F_GAP && dec[3].dt == US(125));
    CHECK(!(dec[4].flags & MCAP_F_GAP) && dec[4].buttons == 0 && (dec[4].flags & MCAP_F_BTN));
    CHECK(field(last(), "lost=") == 2 && field(last(), "clip=") == 1 && field(last(), "dur_us=") == 500);

    /* end on a report past the window */
    n = 24;
    reset();
    mcap_command("100", 0, 1, 0);
    mcap_report(0, 3, T0, 1, 0, 0, 0, 0);
    mcap_report(0, 3, T0 + US(99999), 1, 0, 0, 0, 0);
    mcap_report(0, 3, T0 + US(100000), 1, 0, 0, 0, 0); /* at the end: not taken */
    drain(T0 + US(100000), 10);
    CHECK(!mcap_busy() && ndec == 2 && strstr(last(), ";why=time"));

    /* sample limit */
    n = 25;
    reset();
    mcap_command("20000", 0, 1, 0);
    for (uint32_t i = 0; i < MCAP_MAX_SAMPLES + 10; i++) {
        mcap_report(0, 3, T0 + (uint64_t)i * (TB_HZ / 24000u), 1, -1, 0, 0, 0); /* 24 kHz */
        if (i % 8 == 0) mcap_poll(T0 + (uint64_t)i * (TB_HZ / 24000u), 1);
    }
    drain(T0 + US(19000000), 20000);
    CHECK(!mcap_busy() && strstr(last(), ";why=max") && field(last(), "n=") + field(last(), "drop=") == MCAP_MAX_SAMPLES);
    CHECK(ndec == field(last(), "n="));
    printf("mcap: 24 kHz for %lu samples: %lu lines, %lu dropped\n", (unsigned long)ndec, (unsigned long)nmcd,
           field(last(), "drop="));

    /* DUT gone: ends, buffered samples still go out; armed only: silent */
    n = 26;
    reset();
    mcap_command("5000", 0, 1, 0);
    mcap_dut_gone();
    CHECK(!mcap_busy());
    mcap_command("5000", 0, 1, 0);
    mcap_report(0, 3, T0, 1, 0, 0, 0, 0);
    mcap_report(0, 3, T0 + US(1000), 1, 0, 0, 0, 0);
    mcap_dut_gone();
    mcap_report(0, 3, T0 + US(2000), 1, 0, 0, 0, 0); /* after the end: not taken */
    drain(T0 + US(3000), 10);
    CHECK(!mcap_busy() && ndec == 2 && strstr(last(), ";why=dut"));

    /* STOP: nothing more is printed */
    n = 27;
    reset();
    mcap_command("5000", 0, 1, 0);
    gen(500, 125000, 0);
    for (uint32_t i = 0; i < 500; i++) mcap_report(0, 3, src[i].t, src[i].dx, src[i].dy, 0, 0, 0);
    int before = nl;
    mcap_cancel();
    drain(src[499].t, 50);
    CHECK(!mcap_busy() && nl == before && ndec == 0);

    /* re-arming discards the previous capture */
    n = 28;
    reset();
    mcap_command("5000", 0, 1, 0);
    mcap_report(0, 3, T0, 1, 0, 0, 0, 0);
    mcap_command("1000", 0, 1, 0);
    CHECK(!strncmp(last(), "MCAP;state=armed;ms=1000", 24));
    drain(T0 + US(10), 5);
    CHECK(ndec == 0);
    reset();

    /* composite DUT: the capture follows the interface that moved first and its header and done line carry THAT
     * interface's period / hb, whatever interface comes first elsewhere */
    n = 29;
    static const struct {
        uint8_t ifc;
        const char *want;
    } comp[] = {{1, ";period_ns=1000000;hb=1"}, {0, ";period_ns=125000;hb=1"}, {2, ";period_ns=62500;hb=2"}};
    for (unsigned c = 0; c < 3; c++) {
        reset();
        mcap_command("1000", 0, 1, 0);
        mcap_report((uint8_t)((comp[c].ifc + 1) % 3), 7, T0 - US(10), 0, 0, 0, 0, 0); /* another one, not moving */
        mcap_report(comp[c].ifc, comp[c].ifc, T0, 2, 2, 0, 0, 0);
        mcap_report((uint8_t)((comp[c].ifc + 1) % 3), 7, T0 + US(5), 9, 9, 0, 0, 0); /* moving later: ignored */
        mcap_report(comp[c].ifc, comp[c].ifc, T0 + US(125), 1, 1, 0, 0, 0);
        mcap_command("OFF", 0, 1, 0);
        drain(T0 + US(200), 10);
        char want[64];
        snprintf(want, sizeof want, "MCAP;state=capture;if=%u;tb_hz=200000000%s", comp[c].ifc, comp[c].want);
        CHECK(seen(want));
        CHECK(strstr(last(), comp[c].want) && ndec == 2 && field(last(), "lines=") == 1);
    }

    /* lines= counts only lines the CDC took (refusals are not lines) */
    n = 30;
    reset();
    mcap_command("1000", 0, 1, 0);
    gen(3000, 125000, 0);
    for (uint32_t i = 0; i < 3000; i++) {
        mcap_report(0, 3, src[i].t, src[i].dx, src[i].dy, 0, 0, 0);
        if (i % 50 == 0) {
            busy = 1;
            mcap_poll(src[i].t, 1);
            mcap_poll(src[i].t, 1);
        }
    }
    mcap_command("OFF", 0, 1, 0);
    drain(src[2999].t, 500);
    CHECK(!mcap_busy() && field(last(), "lines=") == nmcd && ndec == 3000);

    printf("test_mcap: all cases passed\n");
    return 0;
}
