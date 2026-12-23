#include "desc.h"

#include <string.h>

#include "refdev.h"
#include "report.h"

/* Mouse, report protocol: 8 buttons, X/Y int16 relative, wheel int8, then
 * the vendor field (usage page 0xFF00, 24 bytes) and, in the high-bandwidth
 * modes, constant padding up to the full packet size. */
static const uint8_t rd_mouse_head[] = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01,                   /* Generic Desktop / Mouse / Application */
    0x09, 0x01, 0xA1, 0x00,                               /* Pointer / Physical */
    0x05, 0x09, 0x19, 0x01, 0x29, 0x08, 0x15, 0x00, 0x25, 0x01, 0x95, 0x08, 0x75, 0x01, 0x81, 0x02,
    0x05, 0x01, 0x16, 0x01, 0x80, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x02, 0x09, 0x30, 0x09, 0x31, 0x81, 0x06,
    0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x01, 0x09, 0x38, 0x81, 0x06,
    0xC0,                                                 /* end Physical */
    0x06, 0x00, 0xFF, 0x09, 0x01, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, REF_VF_LEN, 0x81, 0x02,
};

/* Keyboard, boot layout first (modifiers, reserved, 6-key array), LED
 * output (Num/Caps/Scroll/Compose/Kana + 3 pad), then the vendor field. */
static const uint8_t rd_kbd[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
    0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02,
    0x95, 0x01, 0x75, 0x03, 0x91, 0x01,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00,
    0x06, 0x00, 0xFF, 0x09, 0x02, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, REF_VF_LEN, 0x81, 0x02,
    0xC0,
};

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }

static void build_speed(uint8_t mode, uint8_t hs, uint16_t rdesc_kbd_len, struct ref_desc_speed *s)
{
    /* report descriptors: the padded mouse report only where its packet size exists */
    uint8_t hb = hs && (mode == REF_MODE_HS2X || mode == REF_MODE_HS3X);
    uint16_t n = sizeof rd_mouse_head;
    memcpy(s->rdesc_mouse, rd_mouse_head, n);
    uint16_t mouse_len = REF_MOUSE_LEN;
    if (hb) {
        mouse_len = mode == REF_MODE_HS2X ? REF_HS2X_MPS : REF_HS3X_MPS;
        uint16_t pad = (uint16_t)(mouse_len - REF_MOUSE_LEN);
        const uint8_t padd[] = {0x75, 0x08, 0x96, (uint8_t)pad, (uint8_t)(pad >> 8), 0x81, 0x03}; /* Input (Cnst,Var) */
        memcpy(s->rdesc_mouse + n, padd, sizeof padd);
        n = (uint16_t)(n + sizeof padd);
    }
    s->rdesc_mouse[n++] = 0xC0;
    s->rdesc_len[REF_IF_MOUSE] = n;
    s->rdesc_len[REF_IF_KBD] = rdesc_kbd_len;
    s->report_len[REF_IF_MOUSE] = mouse_len;
    s->report_len[REF_IF_KBD] = REF_KBD_LEN;

    /* endpoints: FS / HS 1 transaction: 32 bytes (reports are 30 / 32).
     * High-bandwidth (HS only, mouse only; the keyboard stays at one
     * transaction): bits 10..0 = full report size, bits 12..11 = additional
     * transactions. */
    s->mps_bytes[REF_IF_MOUSE] = 32, s->mps_bytes[REF_IF_KBD] = 32;
    s->mps_field[REF_IF_MOUSE] = 32, s->mps_field[REF_IF_KBD] = 32;
    if (hb && mode == REF_MODE_HS2X) s->mps_bytes[0] = REF_HS2X_MPS, s->mps_field[0] = (uint16_t)(REF_HS2X_MPS | 1u << 11);
    if (hb && mode == REF_MODE_HS3X) s->mps_bytes[0] = REF_HS3X_MPS, s->mps_field[0] = (uint16_t)(REF_HS3X_MPS | 2u << 11);

    uint8_t *c = s->cfg;
    const uint8_t cfg_head[9] = {9, 2, REF_CFG_LEN, 0, 2, 1, 0, 0x80, 50}; /* bus powered flag, 100 mA */
    memcpy(c, cfg_head, 9);
    c += 9;
    for (uint8_t i = 0; i < 2; i++) {
        const uint8_t itf[9] = {9, 4, i, 0, 1, 3, 1, i == REF_IF_MOUSE ? 2 : 1, 0}; /* HID, boot, mouse / keyboard */
        memcpy(c, itf, 9);
        c += 9;
        const uint8_t hid[9] = {9, 0x21, 0x11, 0x01, 0, 1, 0x22, (uint8_t)s->rdesc_len[i], (uint8_t)(s->rdesc_len[i] >> 8)};
        memcpy(c, hid, 9);
        c += 9;
        c[0] = 7, c[1] = 5, c[2] = i == REF_IF_MOUSE ? REF_EP_MOUSE : REF_EP_KBD, c[3] = 3;
        put16(c + 4, s->mps_field[i]);
        c[6] = 1; /* bInterval 1: 1 ms at FS, 125 us at HS */
        c += 7;
    }
}

void ref_desc_build(uint8_t mode, struct ref_desc_set *s)
{
    memset(s, 0, sizeof *s);
    if (mode >= REF_MODE_COUNT) mode = REF_MODE_DEFAULT;
    s->mode = mode;
    s->dual = (uint8_t)ref_mode_is_hs(mode);

    memcpy(s->rdesc_kbd, rd_kbd, sizeof rd_kbd);
    build_speed(mode, 0, sizeof rd_kbd, &s->sp[0]);
    build_speed(mode, s->dual, sizeof rd_kbd, &s->sp[1]);

    /* device: bcdUSB 2.00 (no BOS), class at interface level */
    const uint8_t dev[18] = {18, 1, 0x00, 0x02, 0, 0, 0, REF_EP0_MPS,
                             (uint8_t)REF_VID, (uint8_t)(REF_VID >> 8), (uint8_t)REF_PID, (uint8_t)(REF_PID >> 8),
                             (uint8_t)REFDEV_BCD_DEVICE, (uint8_t)(REFDEV_BCD_DEVICE >> 8),
                             REF_STR_MANUFACTURER, REF_STR_PRODUCT, REF_STR_SERIAL, 1};
    memcpy(s->dev, dev, sizeof dev);
    /* qualifier: the other speed has the same class codes, EP0 size and one configuration */
    const uint8_t qual[10] = {10, 6, 0x00, 0x02, 0, 0, 0, REF_EP0_MPS, 1, 0};
    if (s->dual) memcpy(s->qual, qual, sizeof qual);
}

const struct ref_desc_speed *ref_desc_at(const struct ref_desc_set *s, uint8_t hs)
{
    return &s->sp[hs && s->dual ? 1 : 0];
}

const uint8_t *ref_desc_rdesc(const struct ref_desc_set *s, uint8_t hs, uint8_t iface)
{
    return iface == REF_IF_MOUSE ? ref_desc_at(s, hs)->rdesc_mouse : s->rdesc_kbd;
}

const uint8_t *ref_desc_hid(const struct ref_desc_set *s, uint8_t hs, uint8_t iface)
{
    return ref_desc_at(s, hs)->cfg + 9 + iface * 25u + 9;
}

uint16_t ref_desc_other_speed(const struct ref_desc_set *s, uint8_t hs, uint8_t *out)
{
    if (!s->dual) return 0;
    memcpy(out, s->sp[hs ? 0 : 1].cfg, REF_CFG_LEN);
    out[1] = 7;
    return REF_CFG_LEN;
}

uint16_t ref_desc_string(uint8_t index, const char *serial, uint8_t *out, uint16_t cap)
{
    const char *str;
    switch (index) {
    case 0:
        if (cap < 4) return 0;
        out[0] = 4, out[1] = 3, out[2] = 0x09, out[3] = 0x04;
        return 4;
    case REF_STR_MANUFACTURER: str = "itlubs-bench"; break;
    case REF_STR_PRODUCT: str = "itlubs reference HID (CH32V305)"; break;
    case REF_STR_SERIAL: str = serial ? serial : "0"; break;
    default: return 0;
    }
    uint16_t n = (uint16_t)strlen(str);
    if ((uint32_t)2 + 2u * n > cap || 2u + 2u * n > 255u) n = (uint16_t)((cap < 255 ? cap - 2 : 253) / 2);
    out[0] = (uint8_t)(2 + 2 * n), out[1] = 3;
    for (uint16_t i = 0; i < n; i++) out[2 + 2 * i] = (uint8_t)str[i], out[3 + 2 * i] = 0;
    return (uint16_t)(2 + 2 * n);
}
