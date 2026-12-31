/* Reference HID device firmware (CH32V305RBT6, U27 on the v1.0 board).
 * What it does and how to validate it: firmware/refdev/README.md. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "ch32v305.h"
#include "clock.h"
#include "cmd.h"
#include "enumcheck.h"
#include "led.h"
#include "refdev.h"
#include "tclock.h"

struct ref_engine g_eng;
struct ref_setuplog g_log;
struct ref_desc_set g_desc;
struct ref_usbctl g_ctl;
char g_serial[17];

static uint8_t mode = REF_MODE_DEFAULT;
static uint8_t vbus, vbus_raw, log_edges = 1;
static uint32_t vbus_since;
static int16_t switch_to = -1;   /* pending mode change */
static uint32_t switch_at;
static char line[96];

#define VBUS_DEBOUNCE_MS 20u
#define RECONNECT_MS 100u        /* D+ pull-up off this long on a mode change: the H743 sees a detach */
#define EDGE_LINE_TIMEOUT_TICKS (200000ull * REF_TICKS_PER_US)

static void out(const char *s) { uart_puts(s); }

static uint8_t out_wait; /* long listings: wait for queue space instead of dropping */

static void outf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void outf(const char *fmt, ...)
{
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (out_wait) uart_puts_wait(b);
    else uart_puts(b);
}

/* ticks as microseconds with three decimals; "-" when not yet */
static const char *us3(uint32_t ticks, char *b)
{
    if (ticks == 0xFFFFFFFFu) return "-";
    uint64_t ns = (uint64_t)ticks * 1000u / REF_TICKS_PER_US;
    snprintf(b, 16, "%lu.%03lu", (unsigned long)(ns / 1000u), (unsigned long)(ns % 1000u));
    return b;
}

static void print_status(void)
{
    static struct ref_engine e; /* 2 KB: not on the 2 KB stack */
    irq_off();
    e = g_eng;
    irq_on();
    outf("REF;fw=%s;mode=%s;exp=%u;speed=%s;vbus=%u;configured=%u;tx=%s;motion=%u;delay_us=%lu;cheat_us=%lu;"
         "cheat_tol_us=%lu;cheat_k=%u\r\n",
         REFDEV_FW_VERSION, ref_mode_name(mode), ref_mode_is_experimental(mode), usbd_configured() ? (usbd_hs() ? "hs" : "fs") : "-",
         vbus, usbd_configured(), e.cfg.stream ? "stream" : "event", e.cfg.motion, (unsigned long)e.cfg.delay_us,
         (unsigned long)e.cfg.cheat_penalty_us, (unsigned long)e.cheat.tol_us, e.cheat.k);
    outf("REFSTAT;edges=%lu;edge_seq=%u;level=%s;glitches=%lu;late=%lu;overflow=%lu;seq0=%u;seq1=%u;edge_rep0=%lu;"
         "edge_rep1=%lu;replaced0=%lu;replaced1=%lu;kick_busy=%lu;lost0=%lu;lost1=%lu;resets=%lu;suspends=%lu;leds=%u;"
         "uart_drop=%lu;uart_ovr=%lu;arm_slack_max_ticks=%lu;arm_held=%lu;rebuilt0=%lu;rebuilt1=%lu;idle_rep0=%lu;"
         "idle_rep1=%lu\r\n",
         (unsigned long)e.edges, e.edge_seq, e.level_pressed ? "press" : "release", (unsigned long)e.glitches,
         (unsigned long)e.late, (unsigned long)e.pend_overflow, e.ep[0].seq, e.ep[1].seq,
         (unsigned long)e.ep[0].edge_reports, (unsigned long)e.ep[1].edge_reports, (unsigned long)e.ep[0].replaced,
         (unsigned long)e.ep[1].replaced, (unsigned long)g_kick_busy, (unsigned long)e.ep[0].ev_lost,
         (unsigned long)e.ep[1].ev_lost, (unsigned long)g_usb_resets, (unsigned long)g_usb_suspends, g_ctl.leds,
         (unsigned long)g_uart_dropped, (unsigned long)g_uart_rx_overrun, (unsigned long)g_arm_slack_max,
         (unsigned long)g_arm_held, (unsigned long)e.ep[0].rebuilt, (unsigned long)e.ep[1].rebuilt,
         (unsigned long)e.ep[0].idle_reports, (unsigned long)e.ep[1].idle_reports);
}

static const char *kind_name(uint8_t k)
{
    switch (k) {
    case REF_LOG_SETUP: return "setup";
    case REF_LOG_RESET: return "reset";
    case REF_LOG_CONNECT: return "connect";
    case REF_LOG_SUSPEND: return "suspend";
    default: return "?";
    }
}

static const char *speed_name(uint8_t s)
{
    return s == REF_SPEED_HS ? "hs" : s == REF_SPEED_FS ? "fs" : s == REF_SPEED_LS ? "ls" : "-";
}

/* the log is copied entry by entry with interrupts off (an ISR may append) */
static void print_enumlog(void)
{
    uint16_t n = g_log.n;
    out_wait = 1;
    outf("ENUMLOG;n=%u;dropped=%u\r\n", n, g_log.dropped);
    uint32_t prev = 0;
    for (uint16_t i = 0; i < n; i++) {
        struct ref_setup_ent e;
        irq_off();
        e = g_log.e[i];
        irq_on();
        char req[72] = "";
        if (e.kind == REF_LOG_SETUP) ref_setup_describe(e.pkt, req, sizeof req);
        outf("ENUM;i=%u;t_us=%lu;dt_us=%lu;kind=%s;speed=%s;pkt=%02x %02x %02x %02x %02x %02x %02x %02x;req=%s\r\n", i,
             (unsigned long)e.t_us, (unsigned long)(i ? e.t_us - prev : 0), kind_name(e.kind), speed_name(e.speed),
             e.pkt[0], e.pkt[1], e.pkt[2], e.pkt[3], e.pkt[4], e.pkt[5], e.pkt[6], e.pkt[7], req);
        prev = e.t_us;
    }
    outf("ENUMLOG;end\r\n");
    out_wait = 0;
}

static void print_enumcheck(void)
{
    static struct ref_setuplog copy;
    irq_off();
    copy = g_log;
    irq_on();
    struct ref_enumcheck r;
    ref_enumcheck_run(&copy, &g_desc, &r);
    outf("ENUMCHECK;profile=%s;complete=%u;ee=%u;matched=%u;expected=%u;first_diff=%d;resets=%u;resets_mid=%u;"
         "resets_ok=%u;speed=%s;gap_min_us=%lu;gap_max_us=%lu\r\n",
         ref_enum_profile_name(r.profile), r.complete, r.ee, r.matched, r.expected, r.first_diff, r.resets, r.resets_mid,
         r.resets_ok, speed_name(r.speed), (unsigned long)r.gap_min_us, (unsigned long)r.gap_max_us);
    if (r.first_diff >= 0)
        outf("ENUMDIFF;i=%d;got=%02x %02x %02x %02x %02x %02x %02x %02x;want=%02x %02x %02x %02x %02x %02x %02x %02x\r\n",
             r.first_diff, r.got[0], r.got[1], r.got[2], r.got[3], r.got[4], r.got[5], r.got[6], r.got[7], r.want[0],
             r.want[1], r.want[2], r.want[3], r.want[4], r.want[5], r.want[6], r.want[7]);
}

static void apply_cfg(void (*f)(struct ref_cfg *, uint32_t, uint32_t, uint32_t), uint32_t a, uint32_t b, uint32_t c)
{
    irq_off();
    struct ref_cfg cfg = g_eng.cfg;
    f(&cfg, a, b, c);
    ref_set_cfg(&g_eng, &cfg);
    usbd_kick_all(); /* TX STREAM from event mode: idle (NAKing) endpoints start streaming now */
    irq_on();
}
static void f_delay(struct ref_cfg *g, uint32_t a, uint32_t b, uint32_t c) { (void)b, (void)c, g->delay_us = a; }
static void f_cheat(struct ref_cfg *g, uint32_t a, uint32_t b, uint32_t c)
{
    g->cheat_penalty_us = a;
    if (b) g->cheat_tol_us = b;
    if (c) g->cheat_k = (uint8_t)c;
}
static void f_tx(struct ref_cfg *g, uint32_t a, uint32_t b, uint32_t c) { (void)b, (void)c, g->stream = (uint8_t)a; }
static void f_motion(struct ref_cfg *g, uint32_t a, uint32_t b, uint32_t c) { (void)b, (void)c, g->motion = (uint8_t)a; }

static void request_mode(uint8_t m)
{
    switch_to = m;
    switch_at = ms_now() + RECONNECT_MS;
    usbd_connect(0);
}

static void handle(const char *l)
{
    struct ref_cmd c;
    ref_cmd_parse(l, &c);
    switch (c.kind) {
    case REF_CMD_NONE: return;
    case REF_CMD_ERR: outf("ERR;cmd=%s;reason=%s\r\n", c.word, c.reason); return;
    case REF_CMD_HELP:
        out("HELP;STATUS|MODE [fs1k|hs8k|hs2x|hs3x]|DELAY [us]|CHEAT OFF|CHEAT [penalty_us [tol_us [k]]]|TX STREAM|EVENT|"
            "MOTION n|LOG ON|OFF|ENUMLOG [CLEAR]|ENUMCHECK\r\n");
        return;
    case REF_CMD_STATUS: print_status(); return;
    case REF_CMD_MODE_SET:
        request_mode(c.mode);
        outf("MODE;mode=%s;exp=%u;reconnect=1\r\n", ref_mode_name(c.mode), ref_mode_is_experimental(c.mode));
        return;
    case REF_CMD_MODE_GET: outf("MODE;mode=%s;exp=%u\r\n", ref_mode_name(mode), ref_mode_is_experimental(mode)); return;
    case REF_CMD_DELAY_SET: apply_cfg(f_delay, c.a, 0, 0); /* fall through */
    case REF_CMD_DELAY_GET: outf("DELAY;us=%lu\r\n", (unsigned long)g_eng.cfg.delay_us); return;
    case REF_CMD_CHEAT_SET: apply_cfg(f_cheat, c.a, c.b, c.c); /* fall through */
    case REF_CMD_CHEAT_GET:
        outf("CHEAT;penalty_us=%lu;tol_us=%lu;k=%u;periodic=%u\r\n", (unsigned long)g_eng.cfg.cheat_penalty_us,
             (unsigned long)g_eng.cheat.tol_us, g_eng.cheat.k, g_eng.cheat.periodic);
        return;
    case REF_CMD_TX:
        apply_cfg(f_tx, c.a, 0, 0);
        outf("TX;mode=%s\r\n", c.a ? "stream" : "event");
        return;
    case REF_CMD_MOTION:
        apply_cfg(f_motion, c.a, 0, 0);
        outf("MOTION;n=%lu\r\n", (unsigned long)c.a);
        return;
    case REF_CMD_LOG:
        log_edges = (uint8_t)c.a;
        outf("LOG;edges=%u\r\n", log_edges);
        return;
    case REF_CMD_ENUMLOG: print_enumlog(); return;
    case REF_CMD_ENUMLOG_CLEAR:
        irq_off();
        ref_setuplog_clear(&g_log);
        irq_on();
        out("ENUMLOG;cleared=1\r\n");
        return;
    case REF_CMD_ENUMCHECK: print_enumcheck(); return;
    default: return;
    }
}

static void console(void)
{
    static uint8_t n, too_long;
    int ch;
    while ((ch = uart_getc()) >= 0) {
        if (ch == '\r' || ch == '\n') {
            line[n] = 0;
            if (too_long) out("ERR;cmd=?;reason=long\r\n");
            else if (n) handle(line);
            n = 0, too_long = 0;
        } else if (n < sizeof line - 1) {
            line[n++] = (char)ch;
        } else {
            too_long = 1;
        }
    }
}

static void edge_lines(void)
{
    struct ref_edgerec r;
    for (;;) {
        irq_off();
        int got = ref_edgerec_pop(&g_eng, ticks_now_isr(), EDGE_LINE_TIMEOUT_TICKS, &r);
        irq_on();
        if (!got) return;
        if (!log_edges) continue;
        char a0[16], k0[16], a1[16], k1[16];
        outf("EDGE;n=%u;lvl=%s;t_us=%lu;delay_us=%u;arm0_us=%s;ack0_us=%s;arm1_us=%s;ack1_us=%s;flags=0x%02x\r\n", r.edge_seq,
             r.pressed ? "press" : "release", (unsigned long)tclock_us32(r.edge_t), r.delay_us, us3(r.arm[0], a0),
             us3(r.ack[0], k0), us3(r.arm[1], a1), us3(r.ack[1], k1), r.flags);
    }
}

static void vbus_poll(uint32_t now_ms)
{
    uint8_t raw = (GPIOB->INDR >> PIN_VBUS) & 1u;
    if (raw != vbus_raw) vbus_raw = raw, vbus_since = now_ms;
    if (raw == vbus || now_ms - vbus_since < VBUS_DEBOUNCE_MS) return;
    vbus = raw;
    outf("VBUS;on=%u\r\n", vbus);
    if (switch_to >= 0) return; /* the mode change connects when it is done */
    if (vbus) {
        irq_off();
        ref_setuplog_clear(&g_log); /* a new session: its enumeration is what ENUMLOG shows */
        irq_on();
        usbd_connect(1);
    } else {
        usbd_connect(0);
    }
}

static void gpio_init(void)
{
    RCC->APB2PCENR |= RCC_IOPAEN | RCC_IOPBEN | RCC_AFIOEN;
    /* PB8 LED, PB9 MARK: push-pull 2 MHz (0x2); PB12 VBUS: floating input (0x4) */
    GPIOB->BCR = (1u << PIN_LED) | (1u << PIN_MARK);
    GPIOB->CFGHR = (GPIOB->CFGHR & ~0x000F00FFu) | 0x00040022u;
}

static void make_serial(void)
{
    static const char hx[] = "0123456789ABCDEF";
    uint32_t u[2] = {*(volatile uint32_t *)0x1FFFF7E8u, *(volatile uint32_t *)0x1FFFF7ECu};
    for (int i = 0; i < 16; i++) g_serial[i] = hx[(u[i / 8] >> (28 - 4 * (i % 8))) & 0xFu];
    g_serial[16] = 0;
}

int main(void)
{
    struct ref_cfg cfg = {.mode = REF_MODE_DEFAULT, .stream = 0, .motion = 0, .delay_us = 0, .cheat_penalty_us = 0,
                          .cheat_tol_us = REF_CHEAT_TOL_DEFAULT_US, .cheat_k = REF_CHEAT_K_DEFAULT};
    ref_init(&g_eng, &cfg);
    ref_setuplog_clear(&g_log);
    make_serial();
    gpio_init();
    stim_init();
    uart_init();
    usbd_init(mode);
    irq_on();
    outf("REF;boot=1;fw=%s;mode=%s;clock=%s;baud=%lu;serial=%s\r\n", REFDEV_FW_VERSION, ref_mode_name(mode),
         ref_clock_ok ? "hse144" : "hsi8-FAIL", (unsigned long)g_uart_baud, g_serial);

    uint32_t last_led = 0;
    for (;;) {
        uint32_t now = ms_now();
        vbus_poll(now);
        if (g_mode_request != 0xFF && switch_to < 0) { /* vendor request: after its status stage */
            uint8_t m = g_mode_request;
            g_mode_request = 0xFF;
            request_mode(m);
            outf("MODE;mode=%s;exp=%u;reconnect=1;by=usb\r\n", ref_mode_name(m), ref_mode_is_experimental(m));
        }
        if (switch_to >= 0 && (int32_t)(now - switch_at) >= 0) {
            mode = (uint8_t)switch_to;
            switch_to = -1;
            usbd_init(mode);
            if (vbus) usbd_connect(1);
        }
        irq_off();
        usbd_idle_poll();
        irq_on();
        console();
        edge_lines();
        if (now != last_led) {
            last_led = now;
            uint8_t on = ref_led(vbus, usbd_configured(), mode, now, g_any_edge, g_last_edge_ms);
            if (on) GPIOB->BSHR = 1u << PIN_LED;
            else GPIOB->BCR = 1u << PIN_LED;
        }
        uart_poll_tx();
    }
}
