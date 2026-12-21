/* HID descriptor parsing for DUT host capture. Pure C, no HAL: the host
 * test (test/test_hidparse.c) links this file unchanged.
 *
 *  - hid_parse_config: configuration descriptor -> the HID interfaces with
 *    an interrupt IN endpoint (number, endpoint, wMaxPacketSize, bInterval,
 *    report descriptor length, boot subclass/protocol).
 *  - hid_poll_period_us: bInterval -> polling period the way a PC schedules it.
 *  - hid_parse_report: report descriptor -> where the buttons, X/Y, wheel and
 *    key state are inside each input report (per report ID).
 *  - hid_apply: one input report -> motion delta of that report and the
 *    accumulated button/key state of the interface.
 *
 * Scope: what mice and keyboards use. Input items only (Output/Feature only
 * advance nothing in the input layout; the Num/Caps/Scroll Lock bits of the
 * first LED Output report are noted for the keyboard LED report). Buttons on the Button page
 * (variable), relative X/Y and wheel on Generic Desktop (absolute X/Y of
 * joysticks and tablets is a position, not motion: skipped), keys on the
 * Keyboard page as bitmap (variable, NKRO and modifiers) or array (6KRO
 * boot style).
 * Consumer-page and vendor fields are skipped. */
#pragma once
#include <stdint.h>

#define HID_MAX_IFACES 4
#define HID_MAX_FIELDS 32
#define HID_MAX_IDS 16
#define HID_LED_NONE 0xFFFFu

enum hid_speed { HID_SPEED_HIGH = 0, HID_SPEED_FULL = 1, HID_SPEED_LOW = 2 };

struct hid_iface {
    uint8_t number;      /* bInterfaceNumber */
    uint8_t subclass;    /* 1 = boot interface */
    uint8_t protocol;    /* boot protocol: 1 = keyboard, 2 = mouse */
    uint8_t ep;          /* interrupt IN endpoint address (0x8n) */
    uint16_t mps;        /* wMaxPacketSize bits 10..0 */
    uint8_t mult;        /* HS additional transactions per microframe (bits 12..11) */
    uint8_t binterval;   /* bInterval as in the descriptor */
    uint16_t rdesc_len;  /* report descriptor length (HID descriptor) */
    uint8_t ep_out;      /* interrupt OUT endpoint address (0 = none: output reports go by SET_REPORT) */
    uint16_t mps_out;    /* its wMaxPacketSize bits 10..0 */
    uint8_t binterval_out; /* its bInterval (NAK retry interval of the LED report) */
};

struct hid_config {
    uint8_t value;       /* bConfigurationValue */
    uint8_t n;           /* HID interfaces found (<= HID_MAX_IFACES) */
    uint8_t skipped;     /* further HID interfaces that did not fit */
    struct hid_iface ifc[HID_MAX_IFACES];
};

/* 0 = ok (n may still be 0: no HID interface), -1 = malformed descriptor */
int hid_parse_config(const uint8_t *d, uint16_t len, struct hid_config *out);

/* Polling period of an interrupt endpoint: HS = 2^(bInterval-1) x 125 us
 * (bInterval clamped to 1..16); FS/LS = bInterval ms rounded down to a power
 * of two, at most 32 ms (EHCI/xHCI schedule; bInterval 0 is treated as 1). */
uint32_t hid_poll_period_us(enum hid_speed speed, uint8_t binterval);

enum hid_field_kind {
    HF_BUTTONS = 1, /* variable run on the Button page; usage = first button number (1-based) */
    HF_X,
    HF_Y,
    HF_WHEEL,
    HF_KEYVAR,      /* variable run on the Keyboard page (bitmap): usage = first key usage */
    HF_KEYARR,      /* array on the Keyboard page: each entry holds a key index */
};

struct hid_field {
    uint8_t kind;
    uint8_t rid;      /* report ID (0 when the descriptor uses none) */
    uint8_t size;     /* bits per entry (<= 32) */
    uint8_t is_signed;
    uint16_t bit;     /* bit offset in the report, after the ID byte */
    uint16_t count;   /* entries */
    uint16_t usage;   /* first usage (button number / key usage) */
    int32_t lmin, lmax;
};

struct hid_layout {
    uint8_t uses_ids;
    uint8_t n;
    uint8_t truncated;        /* more fields than HID_MAX_FIELDS: later ones dropped */
    uint8_t has_xy, has_buttons, has_keys;
    struct hid_field f[HID_MAX_FIELDS];
    uint8_t nid;              /* input report IDs seen and their byte length (after the ID) */
    uint8_t id[HID_MAX_IDS];
    uint16_t id_bytes[HID_MAX_IDS];
    /* keyboard lock LEDs: the first Output report (per report ID) that carries
     * Num Lock, Caps Lock or Scroll Lock (LED page 0x08, usages 1..3) as
     * 1-bit variable fields. The host sends it at start (usbh.c Windows-like
     * enumeration) with those bits set and every other bit 0. Constant
     * padding and other indicators (Compose, Kana, vendor) are not lock
     * bits. has_led stays 0 when the layout is unsupported (a lock usage in
     * an array or wider than 1 bit, a report ID mix) or the descriptor is
     * malformed (hid_parse_report returns -1). */
    uint8_t has_led;
    uint8_t led_rid;          /* its report ID (0 = none) */
    uint16_t led_bytes;       /* its length in bytes, after the ID */
    uint16_t led_bit[3];      /* bit offset (after the ID) of Num, Caps, Scroll Lock; HID_LED_NONE = absent */
};

/* 0 = ok, -1 = malformed (layout still holds what was parsed before the error) */
int hid_parse_report(const uint8_t *d, uint16_t len, struct hid_layout *out);
/* Boot protocol layouts (HID 1.11 appendix B), used when a boot interface
 * has no usable report descriptor. protocol: 1 = keyboard, 2 = mouse. */
void hid_layout_boot(uint8_t protocol, struct hid_layout *out);

/* Accumulated input state of one interface (or several, merged). */
struct hid_state {
    uint32_t buttons;    /* bit n-1 = button n pressed */
    uint8_t keys[32];    /* bit u = key usage u pressed (0..255) */
};

struct hid_delta {
    int32_t dx, dy, wheel;
    uint8_t motion;      /* dx or dy non-zero in this report */
    uint8_t known;       /* the report matched a known report ID */
};

/* Decode one input report into its motion delta and update the state. */
void hid_apply(const struct hid_layout *l, const uint8_t *r, uint16_t len, struct hid_state *s, struct hid_delta *d);

static inline int hid_key_down(const struct hid_state *s, uint8_t usage) { return (s->keys[usage >> 3] >> (usage & 7)) & 1; }
static inline int hid_button_down(const struct hid_state *s, uint8_t n) { return n >= 1 && n <= 32 && ((s->buttons >> (n - 1)) & 1); }
void hid_state_merge(struct hid_state *dst, const struct hid_state *src); /* dst |= src */
