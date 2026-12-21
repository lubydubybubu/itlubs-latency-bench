/* Host test for the HID descriptor parser (src/hidparse.c, linked unchanged).
 * Build and run: make -C firmware/h743/test
 *
 * Descriptors: the HID 1.11 appendix E boot mouse and boot keyboard, and
 * descriptors shaped like current gaming mice and keyboards (report IDs,
 * 16-bit and 12-bit packed X/Y, 16 buttons, NKRO bitmap, consumer page next
 * to the mouse), a composite configuration descriptor and malformed input. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hidparse.h"

static int n;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "FAIL %s:%d (case %d): %s\n", __FILE__, __LINE__, n, #cond); \
            exit(1);                                                                   \
        }                                                                              \
    } while (0)

#define APPLY(l, ...)                                                   \
    do {                                                                \
        const uint8_t rep_[] = {__VA_ARGS__};                           \
        hid_apply(&(l), rep_, (uint16_t)sizeof(rep_), &st, &d);         \
    } while (0)

static struct hid_state st;
static struct hid_delta d;

/* HID 1.11 E.10: boot mouse (3 buttons, X, Y) */
static const uint8_t boot_mouse[] = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x01, 0xA1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03,
    0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06,
    0xC0, 0xC0};

/* gaming mouse: report ID 1 = 16 buttons, 16-bit X/Y, wheel, AC Pan
 * (consumer, skipped); report ID 2 = consumer control array (skipped) */
static const uint8_t gaming_mouse[] = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x01, 0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x10, 0x15, 0x00, 0x25, 0x01, 0x95, 0x10, 0x75, 0x01, 0x81, 0x02,
    0x05, 0x01, 0x16, 0x01, 0x80, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x02, 0x09, 0x30, 0x09, 0x31, 0x81, 0x06,
    0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x01, 0x09, 0x38, 0x81, 0x06,
    0x05, 0x0C, 0x0A, 0x38, 0x02, 0x95, 0x01, 0x81, 0x06,
    0xC0, 0xC0,
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x02, 0x15, 0x01, 0x26, 0xFF, 0x02, 0x19, 0x01, 0x2A, 0xFF, 0x02,
    0x75, 0x10, 0x95, 0x01, 0x81, 0x00, 0xC0};

/* 8 buttons, 12-bit packed X/Y (common on 1-8 kHz mice) */
static const uint8_t packed_mouse[] = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x01, 0xA1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x08,
    0x15, 0x00, 0x25, 0x01, 0x95, 0x08, 0x75, 0x01, 0x81, 0x02, 0x05, 0x01, 0x16, 0x01, 0xF8, 0x26,
    0xFF, 0x07, 0x75, 0x0C, 0x95, 0x02, 0x09, 0x30, 0x09, 0x31, 0x81, 0x06, 0xC0, 0xC0};

/* HID 1.11 E.6: boot keyboard (modifiers, reserved, LEDs out, 6 key array) */
static const uint8_t boot_kbd[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x05, 0x75, 0x01,
    0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02, 0x95, 0x01, 0x75, 0x03, 0x91, 0x01, 0x95, 0x06,
    0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xC0};

/* NKRO keyboard, report ID 4: modifiers + 120-bit bitmap (usages 0..0x77) */
static const uint8_t nkro_kbd[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x04, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00,
    0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x19, 0x00, 0x29, 0x77, 0x95, 0x78, 0x81, 0x02, 0xC0};

/* extended (4-byte) usages, Push/Pop and a long item */
static const uint8_t ext_mouse[] = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01,
    0xFE, 0x02, 0x10, 0xAA, 0xBB,                         /* long item: skipped */
    0x05, 0x09, 0x19, 0x01, 0x29, 0x02, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x02, 0x81, 0x02,
    0x95, 0x06, 0x81, 0x03,                               /* padding */
    0xA4,                                                 /* Push */
    0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x02,
    0x0B, 0x30, 0x00, 0x01, 0x00, 0x0B, 0x31, 0x00, 0x01, 0x00, /* GD:X, GD:Y while the page is Button */
    0x81, 0x06,
    0xB4,                                                 /* Pop: size 1, count 6, page Button */
    0x05, 0x09, 0x09, 0x03, 0x95, 0x01, 0x81, 0x02,       /* button 3 */
    0xC0};

/* joystick: 4 buttons, absolute 8-bit X/Y (Input Data,Var,Abs = 0x81 0x02) */
static const uint8_t joystick[] = {
    0x05, 0x01, 0x09, 0x04, 0xA1, 0x01, 0x05, 0x09, 0x19, 0x01, 0x29, 0x04, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x04, 0x81, 0x02, 0x95, 0x04, 0x81, 0x03,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x02, 0x81, 0x02,
    0xC0};

/* report ID 1: relative mouse (buttons, X/Y Rel); report ID 2: absolute
 * pointer (tip button, 16-bit X/Y Abs) as tablets and some mice expose */
static const uint8_t rel_abs_mouse[] = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x01, 0x05, 0x09, 0x19, 0x01, 0x29, 0x08, 0x15, 0x00,
    0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81,
    0x25, 0x7F, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06, 0xC0,
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x02, 0x05, 0x09, 0x09, 0x01, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x01, 0x81, 0x02, 0x95, 0x07, 0x81, 0x03, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31,
    0x15, 0x00, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02, 0xC0};

int main(void)
{
    struct hid_layout l;

    /* --- boot mouse --- */
    CHECK(hid_parse_report(boot_mouse, sizeof boot_mouse, &l) == 0);
    CHECK(!l.uses_ids && l.has_xy && l.has_buttons && !l.has_keys);
    CHECK(l.nid == 1 && l.id_bytes[0] == 3);
    memset(&st, 0, sizeof st);
    APPLY(l, 0x01, 0x05, 0xFB);
    CHECK(d.known && d.motion && d.dx == 5 && d.dy == -5 && st.buttons == 1);
    CHECK(hid_button_down(&st, 1) && !hid_button_down(&st, 2));
    APPLY(l, 0x04, 0x00, 0x00);
    CHECK(!d.motion && st.buttons == 4 && hid_button_down(&st, 3));
    APPLY(l, 0x04); /* short report: buttons decoded, X/Y not present */
    CHECK(!d.motion && st.buttons == 4);
    n++;

    /* --- gaming mouse with report IDs --- */
    CHECK(hid_parse_report(gaming_mouse, sizeof gaming_mouse, &l) == 0);
    CHECK(l.uses_ids && l.has_xy && l.has_buttons && !l.has_keys);
    CHECK(l.nid == 2 && l.id[0] == 1 && l.id_bytes[0] == 8 && l.id[1] == 2 && l.id_bytes[1] == 2);
    memset(&st, 0, sizeof st);
    APPLY(l, 0x01, 0x02, 0x80, 0xD4, 0xFE, 0xE8, 0x03, 0xFF, 0x00); /* button 2 + 16, X -300, Y +1000, wheel -1 */
    CHECK(d.known && d.dx == -300 && d.dy == 1000 && d.wheel == -1 && d.motion);
    CHECK(hid_button_down(&st, 2) && hid_button_down(&st, 16) && !hid_button_down(&st, 1));
    APPLY(l, 0x02, 0xE9, 0x00); /* consumer report: no known field, state kept */
    CHECK(!d.known && !d.motion && hid_button_down(&st, 2));
    APPLY(l, 0x07, 0x00, 0x00); /* unknown report ID */
    CHECK(!d.known && hid_button_down(&st, 2));
    APPLY(l, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00);
    CHECK(d.known && !d.motion && st.buttons == 0);
    n++;

    /* --- 12-bit packed X/Y --- */
    CHECK(hid_parse_report(packed_mouse, sizeof packed_mouse, &l) == 0);
    CHECK(l.id_bytes[0] == 4);
    memset(&st, 0, sizeof st);
    APPLY(l, 0x00, 0xFF, 0x2F, 0x00); /* X = 0xFFF = -1, Y = 0x002 */
    CHECK(d.dx == -1 && d.dy == 2 && d.motion);
    APPLY(l, 0x10, 0x00, 0xF0, 0x7F); /* button 5, X 0, Y = 0x7FF = 2047 */
    CHECK(d.dx == 0 && d.dy == 2047 && hid_button_down(&st, 5));
    n++;

    /* --- boot keyboard --- */
    CHECK(hid_parse_report(boot_kbd, sizeof boot_kbd, &l) == 0);
    CHECK(!l.uses_ids && l.has_keys && !l.has_xy && l.id_bytes[0] == 8);
    memset(&st, 0, sizeof st);
    APPLY(l, 0x02, 0x00, 0x04, 0x16, 0x00, 0x00, 0x00, 0x00); /* LShift + A + S */
    CHECK(hid_key_down(&st, 0xE1) && hid_key_down(&st, 0x04) && hid_key_down(&st, 0x16) && !hid_key_down(&st, 0x05));
    APPLY(l, 0x00, 0x00, 0x16, 0x00, 0x00, 0x00, 0x00, 0x00); /* A and shift released */
    CHECK(!hid_key_down(&st, 0xE1) && !hid_key_down(&st, 0x04) && hid_key_down(&st, 0x16));
    APPLY(l, 0x00, 0x00, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01); /* ErrorRollOver: state kept */
    CHECK(hid_key_down(&st, 0x16) && !hid_key_down(&st, 0x01));
    APPLY(l, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00);
    CHECK(!hid_key_down(&st, 0x16));
    APPLY(l, 0x00, 0x00, 0x04); /* short report: array not decoded, modifiers are */
    CHECK(!hid_key_down(&st, 0x04));
    n++;

    /* boot layout used when the descriptor is unusable */
    hid_layout_boot(1, &l);
    memset(&st, 0, sizeof st);
    APPLY(l, 0x01, 0x00, 0x29, 0x00, 0x00, 0x00, 0x00, 0x00); /* LCtrl + Esc */
    CHECK(hid_key_down(&st, 0xE0) && hid_key_down(&st, 0x29));
    hid_layout_boot(2, &l);
    memset(&st, 0, sizeof st);
    APPLY(l, 0x02, 0xFF, 0x01, 0x00); /* right button, X -1, Y +1, extra byte ignored */
    CHECK(hid_button_down(&st, 2) && d.dx == -1 && d.dy == 1);
    n++;

    /* --- NKRO bitmap keyboard --- */
    CHECK(hid_parse_report(nkro_kbd, sizeof nkro_kbd, &l) == 0);
    CHECK(l.uses_ids && l.has_keys && l.nid == 1 && l.id[0] == 4 && l.id_bytes[0] == 16);
    CHECK(l.n == 2); /* modifiers run + one 120-entry bitmap run (merged) */
    memset(&st, 0, sizeof st);
    {
        uint8_t r[17] = {0x04, 0x01};
        r[2 + 0x1E / 8] |= 1u << (0x1E % 8); /* '1' */
        r[2 + 0x77 / 8] |= 1u << (0x77 % 8); /* last usage of the map */
        hid_apply(&l, r, sizeof r, &st, &d);
        CHECK(hid_key_down(&st, 0xE0) && hid_key_down(&st, 0x1E) && hid_key_down(&st, 0x77) && !hid_key_down(&st, 0x1F));
        r[2 + 0x1E / 8] = 0;
        hid_apply(&l, r, sizeof r, &st, &d);
        CHECK(!hid_key_down(&st, 0x1E) && hid_key_down(&st, 0x77));
    }
    n++;

    /* --- extended usages, Push/Pop, long item --- */
    CHECK(hid_parse_report(ext_mouse, sizeof ext_mouse, &l) == 0);
    CHECK(l.has_xy && l.has_buttons && l.id_bytes[0] == 4);
    memset(&st, 0, sizeof st);
    APPLY(l, 0x02, 0x03, 0xFD, 0x01); /* button 2, X 3, Y -3, button 3 */
    CHECK(d.dx == 3 && d.dy == -3 && hid_button_down(&st, 2) && hid_button_down(&st, 3) && !hid_button_down(&st, 1));
    n++;

    /* --- malformed --- */
    {
        const uint8_t trunc[] = {0x05, 0x01, 0x09, 0x02, 0x26, 0xFF}; /* 2-byte item cut short */
        CHECK(hid_parse_report(trunc, sizeof trunc, &l) == -1);
        const uint8_t id0[] = {0x85, 0x00};
        CHECK(hid_parse_report(id0, sizeof id0, &l) == -1);
        const uint8_t pop[] = {0xB4};
        CHECK(hid_parse_report(pop, sizeof pop, &l) == -1);
        const uint8_t range[] = {0x05, 0x09, 0x19, 0x05, 0x29, 0x01};
        CHECK(hid_parse_report(range, sizeof range, &l) == -1);
        const uint8_t vendor[] = {0x06, 0x00, 0xFF, 0x09, 0x01, 0xA1, 0x01, 0x15, 0x00, 0x26, 0xFF, 0x00,
                                  0x75, 0x08, 0x95, 0x40, 0x09, 0x01, 0x81, 0x02, 0xC0};
        CHECK(hid_parse_report(vendor, sizeof vendor, &l) == 0);
        CHECK(!l.has_xy && !l.has_buttons && !l.has_keys && l.id_bytes[0] == 64);
        CHECK(hid_parse_report(boot_mouse, 0, &l) == 0 && l.n == 0);
    }
    n++;

    /* --- configuration descriptor: composite HS device --- */
    {
        const uint8_t cfg[] = {
            0x09, 0x02, 0x62, 0x00, 0x03, 0x01, 0x00, 0xA0, 0x32,
            /* if 0: HID boot mouse, EP 0x81 interrupt IN, mps 8, bInterval 1 */
            0x09, 0x04, 0x00, 0x00, 0x01, 0x03, 0x01, 0x02, 0x00,
            0x09, 0x21, 0x11, 0x01, 0x00, 0x01, 0x22, 0x4A, 0x00,
            0x07, 0x05, 0x81, 0x03, 0x08, 0x00, 0x01,
            /* if 1: HID (no boot), interrupt OUT first, then IN 0x82 mps 64 (mult 1) bInterval 4 */
            0x09, 0x04, 0x01, 0x00, 0x02, 0x03, 0x00, 0x00, 0x00,
            0x09, 0x21, 0x11, 0x01, 0x00, 0x01, 0x22, 0x30, 0x00,
            0x07, 0x05, 0x02, 0x03, 0x40, 0x00, 0x04,
            0x07, 0x05, 0x82, 0x03, 0x40, 0x08, 0x04,
            /* if 1 alt 1: ignored */
            0x09, 0x04, 0x01, 0x01, 0x01, 0x03, 0x00, 0x00, 0x00,
            0x07, 0x05, 0x83, 0x03, 0x40, 0x00, 0x01,
            /* if 2: vendor class with an interrupt IN: ignored */
            0x09, 0x04, 0x02, 0x00, 0x01, 0xFF, 0x00, 0x00, 0x00,
            0x07, 0x05, 0x84, 0x03, 0x40, 0x00, 0x01,
        };
        struct hid_config c;
        CHECK(sizeof cfg == 0x62);
        CHECK(hid_parse_config(cfg, sizeof cfg, &c) == 0);
        CHECK(c.value == 1 && c.n == 2 && c.skipped == 0);
        CHECK(c.ifc[0].number == 0 && c.ifc[0].subclass == 1 && c.ifc[0].protocol == 2 && c.ifc[0].ep == 0x81 &&
              c.ifc[0].mps == 8 && c.ifc[0].binterval == 1 && c.ifc[0].rdesc_len == 0x4A);
        CHECK(c.ifc[1].number == 1 && c.ifc[1].ep == 0x82 && c.ifc[1].mps == 64 && c.ifc[1].mult == 1 &&
              c.ifc[1].binterval == 4 && c.ifc[1].rdesc_len == 0x30);
        /* interrupt OUT endpoint (output reports go there, not to SET_REPORT) */
        CHECK(c.ifc[0].ep_out == 0 && c.ifc[1].ep_out == 0x02 && c.ifc[1].mps_out == 64);
        /* wTotalLength shorter than the buffer: the rest is not parsed */
        uint8_t cut[sizeof cfg];
        memcpy(cut, cfg, sizeof cfg);
        cut[2] = 9 + 9 + 9 + 7;
        CHECK(hid_parse_config(cut, sizeof cut, &c) == 0 && c.n == 1);
        /* broken: zero bLength inside, or not a configuration descriptor */
        cut[2] = sizeof cfg;
        cut[9 + 9] = 0;
        CHECK(hid_parse_config(cut, sizeof cut, &c) == -1);
        CHECK(hid_parse_config(cfg + 9, sizeof cfg - 9, &c) == -1);
        /* no HID interface at all */
        const uint8_t msc[] = {0x09, 0x02, 0x19, 0x00, 0x01, 0x01, 0x00, 0x80, 0x32, 0x09, 0x04, 0x00, 0x00,
                               0x01, 0x08, 0x06, 0x50, 0x00, 0x07, 0x05, 0x81, 0x02, 0x00, 0x02, 0x00};
        CHECK(hid_parse_config(msc, sizeof msc, &c) == 0 && c.n == 0);
    }
    n++;

    /* --- keyboard LED output report (Windows-like enumeration sends it) --- */
    CHECK(hid_parse_report(boot_kbd, sizeof boot_kbd, &l) == 0);
    CHECK(l.has_led && l.led_rid == 0 && l.led_bytes == 1); /* 5 LED bits + 3 padding */
    CHECK(l.nid == 1 && l.id_bytes[0] == 8);                /* input layout unchanged */
    CHECK(hid_parse_report(nkro_kbd, sizeof nkro_kbd, &l) == 0 && !l.has_led);
    CHECK(hid_parse_report(boot_mouse, sizeof boot_mouse, &l) == 0 && !l.has_led);
    {
        /* LEDs under report ID 2 (usage page set by a 4-byte usage), output under ID 3 without LEDs first */
        const uint8_t kb[] = {0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7,
                              0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
                              0x85, 0x03, 0x06, 0x00, 0xFF, 0x09, 0x01, 0x75, 0x08, 0x95, 0x04, 0x91, 0x02,
                              0x85, 0x02, 0x05, 0x01, 0x95, 0x03, 0x75, 0x01, 0x0B, 0x01, 0x00, 0x08, 0x00,
                              0x0B, 0x02, 0x00, 0x08, 0x00, 0x0B, 0x03, 0x00, 0x08, 0x00, 0x91, 0x02,
                              0x95, 0x0D, 0x91, 0x01, 0xC0};
        CHECK(hid_parse_report(kb, sizeof kb, &l) == 0);
        CHECK(l.has_led && l.led_rid == 2 && l.led_bytes == 2 && l.has_keys);
        CHECK(l.led_bit[0] == 0 && l.led_bit[1] == 1 && l.led_bit[2] == 2);
    }
    CHECK(hid_parse_report(boot_kbd, sizeof boot_kbd, &l) == 0);
    CHECK(l.led_bit[0] == 0 && l.led_bit[1] == 1 && l.led_bit[2] == 2); /* Compose, Kana: not lock bits */
    {
        /* composite: ID 2 output = vendor byte, Num/Caps/Scroll, Kana, padding; ID 3 = lock usages again (ignored) */
        const uint8_t kb[] = {0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7,
                              0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
                              0x85, 0x02, 0x06, 0x00, 0xFF, 0x09, 0x01, 0x75, 0x08, 0x95, 0x01, 0x91, 0x02,
                              0x05, 0x08, 0x19, 0x01, 0x29, 0x03, 0x75, 0x01, 0x95, 0x03, 0x91, 0x02,
                              0x09, 0x05, 0x95, 0x01, 0x91, 0x02, 0x95, 0x04, 0x91, 0x01,
                              0x85, 0x03, 0x19, 0x01, 0x29, 0x03, 0x95, 0x03, 0x91, 0x02, 0x95, 0x05, 0x91, 0x01, 0xC0};
        CHECK(hid_parse_report(kb, sizeof kb, &l) == 0);
        CHECK(l.has_led && l.led_rid == 2 && l.led_bytes == 2);
        CHECK(l.led_bit[0] == 8 && l.led_bit[1] == 9 && l.led_bit[2] == 10);
        /* the same with a malformed trailing item: parse fails, no LED report */
        uint8_t bad[sizeof kb + 1];
        memcpy(bad, kb, sizeof kb);
        bad[sizeof kb] = 0x95; /* Report Count without its data byte */
        CHECK(hid_parse_report(bad, sizeof bad, &l) == -1 && !l.has_led && l.has_keys);
    }
    {
        /* only Caps Lock, after constant padding: the other bits stay absent */
        const uint8_t kb[] = {0x05, 0x08, 0x75, 0x01, 0x95, 0x01, 0x91, 0x01, 0x09, 0x02, 0x91, 0x02,
                              0x95, 0x06, 0x91, 0x01};
        CHECK(hid_parse_report(kb, sizeof kb, &l) == 0 && l.has_led && l.led_bytes == 1);
        CHECK(l.led_bit[0] == HID_LED_NONE && l.led_bit[1] == 1 && l.led_bit[2] == HID_LED_NONE);
    }
    {
        /* unsupported: lock usages in an array, or 2 bits wide; only other indicators */
        const uint8_t arr[] = {0x05, 0x08, 0x19, 0x01, 0x29, 0x03, 0x15, 0x01, 0x25, 0x03, 0x75, 0x02, 0x95, 0x01, 0x91, 0x00};
        CHECK(hid_parse_report(arr, sizeof arr, &l) == 0 && !l.has_led);
        const uint8_t wide[] = {0x05, 0x08, 0x19, 0x01, 0x29, 0x03, 0x75, 0x02, 0x95, 0x03, 0x91, 0x02};
        CHECK(hid_parse_report(wide, sizeof wide, &l) == 0 && !l.has_led);
        const uint8_t other[] = {0x05, 0x08, 0x19, 0x04, 0x29, 0x05, 0x75, 0x01, 0x95, 0x02, 0x91, 0x02,
                                 0x06, 0x00, 0xFF, 0x09, 0x01, 0x95, 0x01, 0x75, 0x08, 0x91, 0x02};
        CHECK(hid_parse_report(other, sizeof other, &l) == 0 && !l.has_led);
    }
    {
        /* size x count that wraps 32 bits (0x10000 x 0x10000 = 0): malformed, not a 0-bit field */
        const uint8_t in_wrap[] = {0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x77, 0x00, 0x00, 0x01, 0x00,
                                   0x97, 0x00, 0x00, 0x01, 0x00, 0x81, 0x02};
        CHECK(hid_parse_report(in_wrap, sizeof in_wrap, &l) == -1);
        const uint8_t out_wrap[] = {0x05, 0x08, 0x19, 0x01, 0x29, 0x03, 0x75, 0x01, 0x95, 0x03, 0x91, 0x02,
                                    0x77, 0x00, 0x00, 0x01, 0x00, 0x97, 0x00, 0x00, 0x01, 0x00, 0x91, 0x01};
        CHECK(hid_parse_report(out_wrap, sizeof out_wrap, &l) == -1 && !l.has_led);
    }
    n++;

    /* --- absolute X/Y (joystick, tablet) is a position, not motion --- */
    CHECK(hid_parse_report(joystick, sizeof joystick, &l) == 0);
    CHECK(l.has_buttons && !l.has_xy);
    memset(&st, 0, sizeof st);
    APPLY(l, 0x01, 0x80, 0x80); /* button 1, stick centred */
    CHECK(d.known && !d.motion && d.dx == 0 && d.dy == 0 && hid_button_down(&st, 1));
    APPLY(l, 0x01, 0xFF, 0x10); /* stick moved: a new position, still no motion */
    CHECK(!d.motion && d.dx == 0 && d.dy == 0);
    n++;
    CHECK(hid_parse_report(rel_abs_mouse, sizeof rel_abs_mouse, &l) == 0);
    CHECK(l.uses_ids && l.has_xy && l.has_buttons);
    memset(&st, 0, sizeof st);
    APPLY(l, 0x02, 0x01, 0x34, 0x12, 0x78, 0x56); /* absolute report: tip down, X/Y position */
    CHECK(d.known && !d.motion && d.dx == 0 && d.dy == 0 && hid_button_down(&st, 1));
    APPLY(l, 0x01, 0x00, 0x03, 0xFE); /* relative report: X +3, Y -2 */
    CHECK(d.motion && d.dx == 3 && d.dy == -2);
    n++;

    /* --- polling period (what a PC schedules) --- */
    CHECK(hid_poll_period_us(HID_SPEED_HIGH, 1) == 125);  /* 8 kHz */
    CHECK(hid_poll_period_us(HID_SPEED_HIGH, 2) == 250);  /* 4 kHz */
    CHECK(hid_poll_period_us(HID_SPEED_HIGH, 4) == 1000); /* 1 kHz */
    CHECK(hid_poll_period_us(HID_SPEED_HIGH, 0) == 125);
    CHECK(hid_poll_period_us(HID_SPEED_HIGH, 20) == 125u << 15);
    CHECK(hid_poll_period_us(HID_SPEED_FULL, 1) == 1000); /* 1 kHz */
    CHECK(hid_poll_period_us(HID_SPEED_FULL, 0) == 1000);
    CHECK(hid_poll_period_us(HID_SPEED_FULL, 3) == 2000);
    CHECK(hid_poll_period_us(HID_SPEED_FULL, 10) == 8000);
    CHECK(hid_poll_period_us(HID_SPEED_FULL, 255) == 32000);
    CHECK(hid_poll_period_us(HID_SPEED_LOW, 10) == 8000);
    n++;

    printf("test_hidparse: %d groups passed\n", n);
    return 0;
}
