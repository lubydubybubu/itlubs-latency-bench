/* Enumeration log, the ENUM WIN / MIN check and the EP0 request handler.
 *
 * The host sequences below are written out from firmware/h743/ENUMERATION.md
 * (table "순서 (WIN, 기본)" and "순서 (MIN)") for this device, independently
 * of src/enumcheck.c, and replayed SETUP by SETUP through the control
 * handler the way src/usbd.c does (log first, then answer). */
#include <string.h>

#include "check.h"
#include "enumcheck.h"
#include "refdev.h"
#include "setuplog.h"
#include "usbctl.h"

static struct ref_desc_set D;
static struct ref_engine E;
static struct ref_setuplog L;
static struct ref_usbctl C;
static uint8_t buf[REF_CTL_BUF];
static uint32_t now_us;
#define RDLEN (ref_desc_at(&D, C.hs)->rdesc_len) /* report descriptor lengths at the current speed */

static void reset(uint8_t speed)
{
    now_us += 60000;
    ref_setuplog_add(&L, REF_LOG_RESET, speed, now_us, 0);
    ref_ctl_bus_reset(&C, speed == REF_SPEED_HS);
}

/* one control transfer; returns the result and the IN length */
static uint8_t req(uint8_t rt, uint8_t rq, uint16_t val, uint16_t idx, uint16_t wlen, uint16_t *len, uint32_t gap_us)
{
    const uint8_t p[8] = {rt, rq, (uint8_t)val, (uint8_t)(val >> 8), (uint8_t)idx, (uint8_t)(idx >> 8),
                          (uint8_t)wlen, (uint8_t)(wlen >> 8)};
    now_us += gap_us;
    ref_setuplog_add(&L, REF_LOG_SETUP, C.hs ? REF_SPEED_HS : REF_SPEED_FS, now_us, p);
    uint16_t n = 0;
    uint8_t r = ref_ctl_setup(&C, p, buf, &n);
    if (r == REF_CTL_OUT) {
        uint8_t led = 0;
        CHECK(ref_ctl_out_data(&C, &led, 1));
    }
    if (len) *len = n;
    return r;
}

static void start(uint8_t mode)
{
    ref_desc_build(mode, &D);
    struct ref_cfg cfg = {.mode = mode, .stream = 1};
    ref_init(&E, &cfg);
    ref_setuplog_clear(&L);
    ref_ctl_init(&C, &D, "0123456789ABCDEF", &E, &L);
    now_us = 1000;
    ref_setuplog_add(&L, REF_LOG_CONNECT, REF_SPEED_UNKNOWN, now_us, 0);
}

/* WIN, ENUMERATION.md steps 1..18 for this device */
static void host_win(uint8_t speed, int with_ee, uint32_t gap)
{
    uint16_t n;
    reset(speed);
    CHECK_EQ(req(0x80, 6, 0x0100, 0, 64, &n, 1000), REF_CTL_IN); /* 3: device, 64 */
    CHECK_EQ(n, 18);
    if (speed != REF_SPEED_HS) reset(speed);                       /* 4: second reset at LS/FS only */
    CHECK_EQ(req(0x00, 5, 1, 0, 0, &n, gap), REF_CTL_STATUS);       /* 5 */
    CHECK(C.act & REF_ACT_SET_ADDRESS);
    CHECK_EQ(C.address, 1);
    CHECK_EQ(req(0x80, 6, 0x0100, 0, 18, &n, 10000), REF_CTL_IN);  /* 6 */
    CHECK(!memcmp(buf, D.dev, 18));
    CHECK_EQ(req(0x80, 6, 0x0200, 0, 255, &n, gap), REF_CTL_IN);   /* 7: 255, wTotalLength 59 < 255: once */
    CHECK_EQ(n, REF_CFG_LEN);
    CHECK(!memcmp(buf, ref_desc_at(&D, speed == REF_SPEED_HS)->cfg, REF_CFG_LEN)); /* the configuration of this speed */
    if (with_ee) CHECK_EQ(req(0x80, 6, 0x03EE, 0, 0x12, &n, gap), REF_CTL_STALL); /* 8: no MS OS descriptor */
    CHECK_EQ(req(0x80, 6, 0x0303, 0x0409, 0xFF, &n, gap), REF_CTL_IN); /* 9: iSerialNumber */
    CHECK_EQ(n, 2 + 2 * 16);
    CHECK_EQ(req(0x80, 6, 0x0300, 0, 0xFF, &n, gap), REF_CTL_IN);  /* 10: language IDs */
    CHECK_EQ(n, 4);
    /* 11: no BOS (bcdUSB 2.00) */
    CHECK_EQ(req(0x80, 6, 0x0302, 0x0409, 0xFF, &n, gap), REF_CTL_IN); /* 12: iProduct */
    CHECK_EQ(req(0x00, 9, 1, 0, 0, &n, 40000), REF_CTL_STATUS);    /* 14 */
    CHECK(C.act & REF_ACT_CONFIGURED);
    for (uint16_t i = 0; i < 2; i++) {
        CHECK_EQ(req(0x21, 0x0A, 0, i, 0, &n, gap), REF_CTL_STATUS); /* 15 */
        CHECK_EQ(req(0x81, 6, 0x2200, i, (uint16_t)(RDLEN[i] + 0x40), &n, gap), REF_CTL_IN); /* 16 */
        CHECK_EQ(n, RDLEN[i]);
        CHECK(!memcmp(buf, ref_desc_rdesc(&D, C.hs, (uint8_t)i), n));
        if (i == 1) CHECK_EQ(req(0x21, 0x09, 0x0200, 1, 1, &n, gap), REF_CTL_OUT); /* 18: LED, SET_REPORT */
    }
    /* 17: no SET_PROTOCOL: report protocol */
    CHECK_EQ(C.protocol[0], 1);
    CHECK_EQ(E.ep[0].boot, 0);
}

static void host_min(uint8_t speed)
{
    uint16_t n;
    reset(speed);
    CHECK_EQ(req(0x80, 6, 0x0100, 0, 8, &n, 0), REF_CTL_IN);
    CHECK_EQ(n, 8);
    CHECK_EQ(req(0x00, 5, 1, 0, 0, &n, 0), REF_CTL_STATUS);
    CHECK_EQ(req(0x80, 6, 0x0100, 0, 18, &n, 0), REF_CTL_IN);
    CHECK_EQ(req(0x80, 6, 0x0200, 0, 9, &n, 0), REF_CTL_IN);
    CHECK_EQ(n, 9);
    CHECK_EQ(buf[2] | buf[3] << 8, REF_CFG_LEN);
    CHECK_EQ(req(0x80, 6, 0x0200, 0, REF_CFG_LEN, &n, 0), REF_CTL_IN);
    CHECK_EQ(req(0x00, 9, 1, 0, 0, &n, 0), REF_CTL_STATUS);
    for (uint16_t i = 0; i < 2; i++) {
        CHECK_EQ(req(0x21, 0x0A, 0, i, 0, &n, 0), REF_CTL_STATUS);
        CHECK_EQ(req(0x21, 0x0B, 1, i, 0, &n, 0), REF_CTL_STATUS);
        CHECK_EQ(req(0x81, 6, 0x2200, i, RDLEN[i], &n, 0), REF_CTL_IN);
        CHECK_EQ(n, RDLEN[i]);
    }
}

static void t_win(void)
{
    struct ref_enumcheck r;
    CASE("WIN at HS, first sight (0xEE)");
    start(REF_MODE_HS8K);
    host_win(REF_SPEED_HS, 1, 1500);
    ref_enumcheck_run(&L, &D, &r);
    CHECK_EQ(r.profile, REF_ENUM_WIN);
    CHECK(r.complete);
    CHECK_EQ(r.ee, 1);
    CHECK_EQ(r.first_diff, -1);
    CHECK_EQ(r.resets, 1);
    CHECK_EQ(r.resets_mid, 0);
    CHECK(r.resets_ok);
    CHECK_EQ(r.speed, REF_SPEED_HS);
    CHECK_EQ(r.gap_min_us, 1500);
    CHECK_EQ(r.gap_max_us, 40000);
    CHECK_EQ(r.setups, 14);

    CASE("WIN at HS, seen before (no 0xEE), vendor requests after");
    start(REF_MODE_HS8K);
    host_win(REF_SPEED_HS, 0, 1000);
    uint16_t n;
    CHECK_EQ(req(0xC0, REF_VREQ_GET_STATUS, 0, 0, 32, &n, 5000), REF_CTL_IN);
    ref_enumcheck_run(&L, &D, &r);
    CHECK_EQ(r.profile, REF_ENUM_WIN);
    CHECK(r.complete);
    CHECK_EQ(r.ee, 0);

    CASE("WIN at FS: second reset");
    start(REF_MODE_FS1K);
    host_win(REF_SPEED_FS, 1, 2000);
    ref_enumcheck_run(&L, &D, &r);
    CHECK(r.complete);
    CHECK_EQ(r.resets, 2);
    CHECK_EQ(r.resets_mid, 1);
    CHECK(r.resets_ok);

    CASE("WIN at HS with a (wrong) second reset");
    start(REF_MODE_HS8K);
    reset(REF_SPEED_HS);
    req(0x80, 6, 0x0100, 0, 64, &n, 1000);
    reset(REF_SPEED_HS);
    req(0x00, 5, 1, 0, 0, &n, 1000);
    ref_enumcheck_run(&L, &D, &r);
    CHECK_EQ(r.profile, REF_ENUM_WIN);
    CHECK(!r.complete);
    CHECK(!r.resets_ok);

    CASE("WIN with the report descriptor read at the exact length (deviation)");
    start(REF_MODE_HS8K);
    reset(REF_SPEED_HS);
    req(0x80, 6, 0x0100, 0, 64, &n, 1000);
    req(0x00, 5, 1, 0, 0, &n, 1000);
    req(0x80, 6, 0x0100, 0, 18, &n, 1000);
    req(0x80, 6, 0x0200, 0, 255, &n, 1000);
    req(0x80, 6, 0x0303, 0x0409, 0xFF, &n, 1000);
    req(0x80, 6, 0x0300, 0, 0xFF, &n, 1000);
    req(0x80, 6, 0x0302, 0x0409, 0xFF, &n, 1000);
    req(0x00, 9, 1, 0, 0, &n, 1000);
    req(0x21, 0x0A, 0, 0, 0, &n, 1000);
    req(0x81, 6, 0x2200, 0, RDLEN[0], &n, 1000);
    ref_enumcheck_run(&L, &D, &r);
    CHECK_EQ(r.profile, REF_ENUM_WIN);
    CHECK(!r.complete);
    CHECK_EQ(r.first_diff, 9);
    CHECK_EQ(r.got[6], RDLEN[0]);
    CHECK_EQ(r.want[6], (uint8_t)(RDLEN[0] + 0x40));
    CHECK_EQ(r.matched, 9);
}

static void t_min(void)
{
    struct ref_enumcheck r;
    for (uint8_t sp = 0; sp < 2; sp++) {
        CASE(sp ? "MIN at HS" : "MIN at FS");
        start(sp ? REF_MODE_HS8K : REF_MODE_FS1K);
        host_min(sp ? REF_SPEED_HS : REF_SPEED_FS);
        ref_enumcheck_run(&L, &D, &r);
        CHECK_EQ(r.profile, REF_ENUM_MIN);
        CHECK(r.complete);
        CHECK(r.resets_ok);
        CHECK_EQ(r.gap_min_us, 0); /* MIN sends back to back */
        CHECK_EQ(C.protocol[1], 1);
    }
    CASE("only the session after the last CONNECT counts");
    start(REF_MODE_HS8K);
    host_min(REF_SPEED_HS);
    ref_setuplog_add(&L, REF_LOG_CONNECT, REF_SPEED_UNKNOWN, now_us, 0);
    host_win(REF_SPEED_HS, 0, 1000);
    ref_enumcheck_run(&L, &D, &r);
    CHECK_EQ(r.profile, REF_ENUM_WIN);
    CHECK(r.complete);
    CASE("empty log");
    start(REF_MODE_HS8K);
    ref_enumcheck_run(&L, &D, &r);
    CHECK_EQ(r.profile, REF_ENUM_NONE);
    CHECK(!r.complete);
}

static void t_log(void)
{
    CASE("setup log: keep first, wire format");
    struct ref_setuplog l;
    ref_setuplog_clear(&l);
    uint8_t p[8] = {0x80, 6, 0, 1, 0, 0, 0x40, 0};
    for (uint32_t i = 0; i < REF_SETUPLOG_N + 10; i++) {
        p[2] = (uint8_t)i;
        ref_setuplog_add(&l, REF_LOG_SETUP, REF_SPEED_HS, 0x01020300u + i, p);
    }
    CHECK_EQ(l.n, REF_SETUPLOG_N);
    CHECK_EQ(l.dropped, 10);
    CHECK_EQ(l.e[0].pkt[2], 0);
    CHECK_EQ(l.e[REF_SETUPLOG_N - 1].pkt[2], REF_SETUPLOG_N - 1);
    uint8_t w[64];
    CHECK_EQ(ref_setuplog_pack(&l, 2, w, sizeof w), 64);
    CHECK_EQ(ref_setuplog_pack(&l, 2, w, 40), 32); /* whole entries only */
    CHECK_EQ(w[0], 0x02);
    CHECK_EQ(w[1], 0x03);
    CHECK_EQ(w[3], 0x01);
    CHECK_EQ(w[4], REF_LOG_SETUP);
    CHECK_EQ(w[5], REF_SPEED_HS);
    CHECK_EQ(w[6], REF_SETUPLOG_N);
    CHECK_EQ(w[7], 10);
    CHECK_EQ(w[8], 0x80);
    CHECK_EQ(w[10], 2);
    CHECK_EQ(ref_setuplog_pack(&l, REF_SETUPLOG_N, w, sizeof w), 0);
    char s[96];
    ref_setup_describe(p, s, sizeof s);
    CHECK(!strncmp(s, "GET_DESCRIPTOR(Device) len=64", 29));
    const uint8_t q[8] = {0x81, 6, 0, 0x22, 1, 0, 0x8F, 0};
    ref_setup_describe(q, s, sizeof s);
    CHECK(!strcmp(s, "GET_DESCRIPTOR(Report if=1) len=143"));
    const uint8_t sr[8] = {0x21, 9, 0, 2, 1, 0, 1, 0};
    ref_setup_describe(sr, s, sizeof s);
    CHECK(!strcmp(s, "SET_REPORT if=1 type=2 id=0 len=1"));
}

static void t_speeds(void)
{
    uint16_t n;
    struct ref_enumcheck r;
    for (uint8_t mode = REF_MODE_HS2X; mode <= REF_MODE_HS3X; mode++)
        for (uint8_t hs = 0; hs < 2; hs++) {
            CASE(hs ? "high-bandwidth mode at HS: qualifier, other-speed = FS view"
                    : "high-bandwidth mode behind a FS hub: plain FS personality, other-speed = HS view");
            start(mode);
            host_win(hs ? REF_SPEED_HS : REF_SPEED_FS, 0, 1000);
            ref_enumcheck_run(&L, &D, &r);
            CHECK(r.complete); /* the report descriptor length of this speed is expected */
            /* configuration at this speed */
            CHECK_EQ(req(0x80, 6, 0x0200, 0, 255, &n, 0), REF_CTL_IN);
            uint16_t mps = (uint16_t)(buf[9 + 9 + 9 + 4] | buf[9 + 9 + 9 + 5] << 8);
            if (hs) CHECK_EQ(mps >> 11, mode == REF_MODE_HS2X ? 1 : 2);
            else CHECK_EQ(mps, 32);
            /* report descriptor and GET_REPORT follow it */
            CHECK_EQ(req(0x81, 6, 0x2200, 0, 255, &n, 0), REF_CTL_IN);
            CHECK_EQ(n, RDLEN[0]);
            CHECK_EQ(req(0xA1, 0x01, 0x0100, 0, 1024, &n, 0), REF_CTL_IN);
            CHECK_EQ(n, hs ? (mode == REF_MODE_HS2X ? REF_HS2X_MPS : REF_HS3X_MPS) : REF_MOUSE_LEN);
            /* qualifier and the other-speed configuration */
            CHECK_EQ(req(0x80, 6, 0x0600, 0, 10, &n, 0), REF_CTL_IN);
            CHECK_EQ(buf[8], 1);
            CHECK_EQ(req(0x80, 6, 0x0700, 0, 255, &n, 0), REF_CTL_IN);
            CHECK_EQ(n, REF_CFG_LEN);
            CHECK_EQ(buf[1], 7);
            CHECK(!memcmp(buf + 2, ref_desc_at(&D, !hs)->cfg + 2, REF_CFG_LEN - 2));
            mps = (uint16_t)(buf[9 + 9 + 9 + 4] | buf[9 + 9 + 9 + 5] << 8);
            if (hs) CHECK_EQ(mps, 32); /* FS view: no multiplier, <= 64 bytes */
            else CHECK_EQ(mps >> 11, mode == REF_MODE_HS2X ? 1 : 2);
            CHECK_EQ(req(0x80, 6, 0x0700, 0, 9, &n, 0), REF_CTL_IN); /* header only */
            CHECK_EQ(n, 9);
        }
    CASE("fs1k is a full-speed-only device: qualifier and other-speed STALL");
    start(REF_MODE_FS1K);
    host_min(REF_SPEED_FS);
    CHECK_EQ(req(0x80, 6, 0x0600, 0, 10, &n, 0), REF_CTL_STALL);
    CHECK_EQ(req(0x80, 6, 0x0700, 0, 255, &n, 0), REF_CTL_STALL);
    CASE("hs8k other-speed configuration");
    start(REF_MODE_HS8K);
    host_min(REF_SPEED_HS);
    CHECK_EQ(req(0x80, 6, 0x0700, 0, 255, &n, 0), REF_CTL_IN);
    CHECK_EQ(buf[1], 7);
}

static void t_requests(void)
{
    uint16_t n;
    CASE("vendor requests");
    start(REF_MODE_HS8K);
    reset(REF_SPEED_HS);
    CHECK_EQ(req(0x40, REF_VREQ_SET_MODE, REF_MODE_FS1K, 0, 0, &n, 0), REF_CTL_STATUS);
    CHECK(C.act & REF_ACT_MODE);
    CHECK_EQ(C.new_mode, REF_MODE_FS1K);
    CHECK_EQ(req(0x40, REF_VREQ_SET_MODE, 4, 0, 0, &n, 0), REF_CTL_STALL);
    CHECK_EQ(req(0x40, REF_VREQ_SET_MODE, 1, 0, 2, &n, 0), REF_CTL_STALL); /* no data stage allowed */
    CHECK_EQ(req(0x40, REF_VREQ_SET_DELAY, 0x86A0, 0x0001, 0, &n, 0), REF_CTL_STATUS); /* 100000 us */
    CHECK_EQ(E.cfg.delay_us, 100000);
    CHECK_EQ(req(0x40, REF_VREQ_SET_DELAY, 0x86A1, 0x0001, 0, &n, 0), REF_CTL_STALL);
    CHECK_EQ(req(0x40, REF_VREQ_SET_CHEAT, 3000, 800, 0, &n, 0), REF_CTL_STATUS);
    CHECK_EQ(E.cfg.cheat_penalty_us, 3000);
    CHECK_EQ(E.cheat.tol_us, 800);
    CHECK_EQ(E.cfg.mode, REF_MODE_HS8K); /* only SET_MODE changes the mode */
    CHECK_EQ(req(0xC0, REF_VREQ_GET_STATUS, 0, 0, 64, &n, 0), REF_CTL_IN);
    CHECK_EQ(n, REF_STATUS_WIRE);
    CHECK_EQ(buf[1], REF_MODE_HS8K);
    CHECK_EQ(buf[14] | buf[15] << 8 | buf[16] << 16, 100000);
    CHECK_EQ(req(0xC0, REF_VREQ_GET_ENUMLOG, 0, 0, 1024, &n, 0), REF_CTL_IN);
    CHECK_EQ(n, L.n * REF_SETUPLOG_WIRE);
    CHECK_EQ(buf[4], REF_LOG_CONNECT);
    CHECK_EQ(buf[16 + 4], REF_LOG_RESET);
    CHECK_EQ(req(0xC0, REF_VREQ_GET_ENUMLOG, 2, 0, 20, &n, 0), REF_CTL_IN);
    CHECK_EQ(n, 16);
    CHECK_EQ(buf[8], 0x40); /* entry 2: the SET_MODE packet */
    CHECK_EQ(req(0x40, REF_VREQ_CLEAR_ENUMLOG, 0, 0, 0, &n, 0), REF_CTL_STATUS);
    CHECK_EQ(L.n, 0);
    CHECK_EQ(req(0xC0, 0x7F, 0, 0, 4, &n, 0), REF_CTL_STALL);

    CASE("standard and HID requests");
    CHECK_EQ(req(0x80, 6, 0x0F00, 0, 5, &n, 0), REF_CTL_STALL); /* BOS */
    CHECK_EQ(req(0x80, 6, 0x0600, 0, 10, &n, 0), REF_CTL_IN);   /* qualifier */
    CHECK_EQ(n, 10);
    CHECK_EQ(req(0x80, 6, 0x0700, 0, 59, &n, 0), REF_CTL_IN); /* other speed (hs8k is dual speed) */
    CHECK_EQ(buf[1], 7);
    CHECK_EQ(req(0x80, 6, 0x0304, 0x0409, 0xFF, &n, 0), REF_CTL_STALL);
    CHECK_EQ(req(0x80, 6, 0x0200, 0, 4, &n, 0), REF_CTL_IN);
    CHECK_EQ(n, 4); /* clipped to wLength */
    CHECK_EQ(req(0x81, 6, 0x2100, 1, 9, &n, 0), REF_CTL_IN);
    CHECK_EQ(buf[1], 0x21);
    CHECK_EQ(req(0x81, 6, 0x2200, 2, 64, &n, 0), REF_CTL_STALL); /* no interface 2 */
    CHECK_EQ(req(0x00, 9, 1, 0, 0, &n, 0), REF_CTL_STATUS);
    CHECK_EQ(req(0x80, 8, 0, 0, 1, &n, 0), REF_CTL_IN);
    CHECK_EQ(buf[0], 1);
    E.ep[0].armed = 1; /* a report waits in the controller buffer */
    CHECK_EQ(req(0x21, 0x0B, 0, 0, 0, &n, 0), REF_CTL_STATUS); /* boot protocol on the mouse */
    CHECK_EQ(E.ep[0].boot, 1);
    CHECK(C.act & REF_ACT_PROTOCOL); /* the hardware rebuilds it before the status stage */
    CHECK_EQ(C.ep_mask, 1);
    CHECK_EQ(req(0x21, 0x0B, 0, 0, 0, &n, 0), REF_CTL_STATUS); /* unchanged: nothing to rebuild */
    CHECK(!(C.act & REF_ACT_PROTOCOL));
    E.ep[0].armed = 0;
    CHECK_EQ(req(0x21, 0x0B, 2, 0, 0, &n, 0), REF_CTL_STALL);
    /* SET_IDLE / GET_IDLE: duration in 4 ms units, report ID 0 only */
    CHECK_EQ(req(0x21, 0x0A, 0x7D00, 1, 0, &n, 0), REF_CTL_STATUS); /* 500 ms */
    CHECK_EQ(E.ep[1].idle_ticks, 500000ull * REF_TICKS_PER_US);
    CHECK_EQ(req(0xA1, 0x02, 0, 1, 1, &n, 0), REF_CTL_IN);
    CHECK_EQ(buf[0], 0x7D);
    CHECK_EQ(req(0x21, 0x0A, 0x7D01, 1, 0, &n, 0), REF_CTL_STALL); /* no report IDs */
    CHECK_EQ(req(0x21, 0x0A, 0, 1, 0, &n, 0), REF_CTL_STATUS);
    CHECK_EQ(E.ep[1].idle_ticks, 0);
    CHECK_EQ(req(0xA1, 0x03, 0, 0, 1, &n, 0), REF_CTL_IN);
    CHECK_EQ(buf[0], 0);
    CHECK_EQ(req(0xA1, 0x01, 0x0100, 0, 64, &n, 0), REF_CTL_IN); /* GET_REPORT(Input), boot mouse */
    CHECK_EQ(n, 3);
    CHECK_EQ(req(0xA1, 0x01, 0x0100, 1, 64, &n, 0), REF_CTL_IN);
    CHECK_EQ(n, REF_KBD_LEN);
    CHECK_EQ(req(0xA1, 0x01, 0x0300, 1, 64, &n, 0), REF_CTL_STALL); /* feature: none */
    CHECK_EQ(req(0x02, 3, 0, REF_EP_KBD, 0, &n, 0), REF_CTL_STATUS); /* SET_FEATURE(HALT) */
    CHECK(C.act & REF_ACT_HALT);
    CHECK_EQ(C.ep_mask, 2);
    CHECK_EQ(req(0x82, 0, 0, REF_EP_KBD, 2, &n, 0), REF_CTL_IN);
    CHECK_EQ(buf[0], 1);
    CHECK_EQ(req(0x02, 1, 0, REF_EP_KBD, 0, &n, 0), REF_CTL_STATUS); /* CLEAR_FEATURE(HALT) */
    CHECK(C.act & REF_ACT_UNHALT);
    CHECK_EQ(req(0x82, 0, 0, REF_EP_KBD, 2, &n, 0), REF_CTL_IN);
    CHECK_EQ(buf[0], 0);
    CHECK_EQ(req(0x02, 1, 0, 0x85, 0, &n, 0), REF_CTL_STALL);
    CHECK_EQ(req(0x21, 0x09, 0x0200, 0, 1, &n, 0), REF_CTL_STALL); /* LED report to the mouse */
    CHECK_EQ(req(0x80, 0, 0, 0, 2, &n, 0), REF_CTL_IN);
    CHECK_EQ(buf[0], 1); /* self powered */
    CHECK_EQ(req(0x00, 9, 0, 0, 0, &n, 0), REF_CTL_STATUS);
    CHECK(C.act & REF_ACT_UNCONFIGURED);
    CHECK_EQ(req(0x60, 0, 0, 0, 0, &n, 0), REF_CTL_STALL); /* reserved type */
}

int main(void)
{
    t_win();
    t_min();
    t_log();
    t_speeds();
    t_requests();
    printf("test_enum: ok (ENUM WIN/MIN sequences at FS/HS recognised and answered, deviations, log ring, per-speed descriptors and other-speed configuration, requests)\n");
    return 0;
}
