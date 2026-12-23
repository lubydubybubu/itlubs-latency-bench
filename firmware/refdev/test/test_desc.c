/* Descriptors and reports of every mode, parsed by the H743's own HID
 * parser (firmware/h743/src/hidparse.c, linked unchanged): the DUT host must
 * find both interfaces, the button / X / Y / key fields, skip the vendor
 * field, and decode the reports this firmware sends. */
#include <string.h>

#include "check.h"
#include "desc.h"
#include "hidparse.h"
#include "refdev.h"
#include "report.h"

/* every mode at the speed it runs at: fs1k at FS only; hs* at HS and, behind
 * a full-speed hub, at FS */
static void one_mode(uint8_t mode, uint8_t hs)
{
    struct ref_desc_set ds;
    ref_desc_build(mode, &ds);
    CHECK_EQ(ds.mode, mode);
    const struct ref_desc_speed s0 = *ref_desc_at(&ds, hs), *sp = &s0;
    struct {
        uint8_t dev[18];
        const uint8_t *cfg, *rdesc_mouse, *rdesc_kbd;
        const uint16_t *rdesc_len, *report_len;
    } s = {.cfg = sp->cfg, .rdesc_mouse = sp->rdesc_mouse, .rdesc_kbd = ds.rdesc_kbd, .rdesc_len = sp->rdesc_len,
           .report_len = sp->report_len};
    memcpy(s.dev, ds.dev, 18);
    uint8_t hb = hs && ref_mode_is_experimental(mode); /* high bandwidth in effect */

    /* device descriptor */
    CHECK_EQ(s.dev[0], 18);
    CHECK_EQ(s.dev[2] | s.dev[3] << 8, 0x0200); /* bcdUSB 2.00: no BOS request */
    CHECK_EQ(s.dev[7], 64);
    CHECK_EQ(s.dev[8] | s.dev[9] << 8, REF_VID);
    CHECK_EQ(s.dev[14], REF_STR_MANUFACTURER);
    CHECK_EQ(s.dev[15], REF_STR_PRODUCT);
    CHECK_EQ(s.dev[16], REF_STR_SERIAL);

    /* configuration */
    CHECK_EQ(s.cfg[2] | s.cfg[3] << 8, REF_CFG_LEN);
    struct hid_config hc;
    CHECK_EQ(hid_parse_config(s.cfg, REF_CFG_LEN, &hc), 0);
    CHECK_EQ(hc.value, 1);
    CHECK_EQ(hc.n, 2);
    CHECK_EQ(hc.skipped, 0);
    for (uint8_t i = 0; i < 2; i++) {
        const struct hid_iface *f = &hc.ifc[i];
        CHECK_EQ(f->number, i);
        CHECK_EQ(f->subclass, 1);
        CHECK_EQ(f->protocol, i == REF_IF_MOUSE ? 2 : 1);
        CHECK_EQ(f->ep, i == REF_IF_MOUSE ? REF_EP_MOUSE : REF_EP_KBD);
        CHECK_EQ(f->binterval, 1);
        CHECK_EQ(f->rdesc_len, s.rdesc_len[i]);
        CHECK_EQ(f->ep_out, 0);
        CHECK(f->mps >= s.report_len[i]); /* one packet holds a report */
    }
    /* polling period the way a PC schedules it */
    enum hid_speed hsp = hs ? HID_SPEED_HIGH : HID_SPEED_FULL;
    CHECK_EQ(hid_poll_period_us(hsp, hc.ifc[0].binterval), hs ? 125 : 1000);

    /* high bandwidth: legal sizes only (USB 2.0 5.9.1, table 9-14) */
    const struct hid_iface *m = &hc.ifc[0];
    if (hb && mode == REF_MODE_HS2X) {
        CHECK_EQ(m->mult, 1);
        CHECK(m->mps >= 513 && m->mps <= 1024);
    } else if (hb && mode == REF_MODE_HS3X) {
        CHECK_EQ(m->mult, 2);
        CHECK(m->mps >= 683 && m->mps <= 1024);
    } else {
        CHECK_EQ(m->mult, 0);
        CHECK(m->mps <= 64); /* also legal at full speed */
    }
    CHECK_EQ(hc.ifc[1].mult, 0);
    if (hb) CHECK_EQ(s.report_len[0], m->mps); /* full-size packets */
    if (!hs) { /* full speed: interrupt packets <= 64 bytes, no multiplier, reports fit one packet */
        for (uint8_t i = 0; i < 2; i++) {
            CHECK_EQ(sp->mps_field[i] >> 11, 0);
            CHECK(sp->mps_bytes[i] <= 64);
            CHECK(sp->report_len[i] <= sp->mps_bytes[i]);
        }
    }
    for (uint8_t i = 0; i < 2; i++) CHECK_EQ(sp->mps_bytes[i], sp->mps_field[i] & 0x7FFu);

    /* qualifier and other-speed configuration: only for the dual-speed
     * personalities, and they describe the other speed exactly */
    CHECK_EQ(ds.dual, ref_mode_is_hs(mode));
    uint8_t other[REF_CFG_LEN];
    uint16_t on = ref_desc_other_speed(&ds, hs, other);
    if (ds.dual) {
        CHECK_EQ(ds.qual[0], 10);
        CHECK_EQ(ds.qual[1], 6);
        CHECK_EQ(ds.qual[8], 1); /* one other-speed configuration */
        CHECK_EQ(on, REF_CFG_LEN);
        CHECK_EQ(other[1], 7);
        const uint8_t *oc = ref_desc_at(&ds, !hs)->cfg;
        CHECK(!memcmp(other + 2, oc + 2, REF_CFG_LEN - 2));
        other[1] = 2;
        struct hid_config ho;
        CHECK_EQ(hid_parse_config(other, REF_CFG_LEN, &ho), 0);
        if (hs) { /* the FS view of an HS mode: never HS multipliers or > 64-byte packets */
            CHECK_EQ(ho.ifc[0].mult, 0);
            CHECK(ho.ifc[0].mps <= 64);
        }
    } else {
        CHECK_EQ(on, 0);
        CHECK_EQ(hs, 0);
    }

    /* HID descriptor pointer inside the configuration */
    for (uint8_t i = 0; i < 2; i++) {
        const uint8_t *h = ref_desc_hid(&ds, hs, i);
        CHECK_EQ(h[0], 9);
        CHECK_EQ(h[1], 0x21);
        CHECK_EQ(h[7] | h[8] << 8, s.rdesc_len[i]);
    }

    /* mouse report descriptor */
    struct hid_layout lm, lk;
    CHECK_EQ(hid_parse_report(s.rdesc_mouse, s.rdesc_len[0], &lm), 0);
    CHECK(lm.has_buttons && lm.has_xy && !lm.has_keys);
    CHECK_EQ(lm.uses_ids, 0);
    CHECK_EQ(lm.truncated, 0);
    CHECK_EQ(lm.nid, 1);
    CHECK_EQ(lm.id_bytes[0], s.report_len[0]); /* vendor field and padding counted in the length */
    /* keyboard */
    CHECK_EQ(hid_parse_report(s.rdesc_kbd, s.rdesc_len[1], &lk), 0);
    CHECK(lk.has_keys && !lk.has_xy);
    CHECK_EQ(lk.id_bytes[0], REF_KBD_LEN);
    CHECK(lk.has_led); /* the H743 WIN profile sends SET_REPORT(Output) */
    CHECK_EQ(lk.led_rid, 0);
    CHECK_EQ(lk.led_bytes, 1);
    CHECK_EQ(lk.led_bit[0], 0);
    CHECK_EQ(lk.led_bit[1], 1);
    CHECK_EQ(lk.led_bit[2], 2);

    /* the reports decode: press, motion, release; the vendor bytes never
     * show up as buttons or keys */
    struct ref_vendor v;
    memset(&v, 0xFF, sizeof v); /* worst case: all vendor bits set */
    uint8_t buf[REF_REPORT_MAX];
    struct hid_state st;
    struct hid_delta dl;
    memset(&st, 0, sizeof st);
    uint16_t n = ref_report_mouse(buf, s.report_len[0], 0, 1, -5, &v);
    CHECK_EQ(n, s.report_len[0]);
    hid_apply(&lm, buf, n, &st, &dl);
    CHECK(dl.known);
    CHECK_EQ(st.buttons, 1);
    CHECK_EQ(dl.dx, -5);
    CHECK_EQ(dl.dy, 0);
    CHECK_EQ(dl.wheel, 0);
    n = ref_report_mouse(buf, s.report_len[0], 0, 0, 0, &v);
    hid_apply(&lm, buf, n, &st, &dl);
    CHECK_EQ(st.buttons, 0);
    CHECK_EQ(dl.motion, 0);

    memset(&st, 0, sizeof st);
    n = ref_report_kbd(buf, 0, 1, &v);
    CHECK_EQ(n, REF_KBD_LEN);
    hid_apply(&lk, buf, n, &st, &dl);
    CHECK(hid_key_down(&st, REF_KEY_USAGE));
    int keys = 0;
    for (int u = 0; u < 256; u++) keys += hid_key_down(&st, (uint8_t)u);
    CHECK_EQ(keys, 1);
    n = ref_report_kbd(buf, 0, 0, &v);
    hid_apply(&lk, buf, n, &st, &dl);
    CHECK(!hid_key_down(&st, REF_KEY_USAGE));

    /* boot protocol layouts decode with the boot parser */
    struct hid_layout bm, bk;
    hid_layout_boot(2, &bm);
    hid_layout_boot(1, &bk);
    memset(&st, 0, sizeof st);
    n = ref_report_mouse(buf, s.report_len[0], 1, 1, 3, &v);
    CHECK_EQ(n, 3);
    hid_apply(&bm, buf, n, &st, &dl);
    CHECK_EQ(st.buttons, 1);
    CHECK_EQ(dl.dx, 3);
    n = ref_report_kbd(buf, 1, 1, &v);
    CHECK_EQ(n, 8);
    hid_apply(&bk, buf, n, &st, &dl);
    CHECK(hid_key_down(&st, REF_KEY_USAGE));
}

static void vendor_field(void)
{
    CASE("vendor field layout");
    struct ref_vendor v = {.seq = 0x1234, .edge_seq = 0xBEEF, .flags = 0xA5, .delay_us = 0x0102,
                           .t_edge_us = 0x11223344, .t_arm_us = 0x55667788, .edge_to_arm_ticks = 0x99AABBCC,
                           .prev_edge_to_ack_ticks = 0xDDEEFF00};
    uint8_t b[REF_VF_LEN];
    ref_vendor_put(b, &v);
    const uint8_t want[REF_VF_LEN] = {0x34, 0x12, 0xEF, 0xBE, 0xA5, REF_VF_LAYOUT, 0x02, 0x01,
                                      0x44, 0x33, 0x22, 0x11, 0x88, 0x77, 0x66, 0x55,
                                      0xCC, 0xBB, 0xAA, 0x99, 0x00, 0xFF, 0xEE, 0xDD};
    CHECK(!memcmp(b, want, sizeof want));
    /* the hand-off patch writes t_arm_us and edge_to_arm_ticks only */
    uint8_t t[REF_VF_LEN];
    memset(t, 0x5A, sizeof t);
    ref_vendor_put_timing(t, &v);
    for (unsigned i = 0; i < REF_VF_LEN; i++) CHECK_EQ(t[i], i >= 12 && i < 20 ? want[i] : 0x5A);
    struct ref_vendor r;
    ref_vendor_get(b, &r);
    CHECK_EQ(r.seq, v.seq);
    CHECK_EQ(r.edge_seq, v.edge_seq);
    CHECK_EQ(r.flags, v.flags);
    CHECK_EQ(r.delay_us, v.delay_us);
    CHECK_EQ(r.t_edge_us, v.t_edge_us);
    CHECK_EQ(r.t_arm_us, v.t_arm_us);
    CHECK_EQ(r.edge_to_arm_ticks, v.edge_to_arm_ticks);
    CHECK_EQ(r.prev_edge_to_ack_ticks, v.prev_edge_to_ack_ticks);
    /* the mouse report puts it at byte 6, the keyboard at byte 8 */
    uint8_t m[REF_REPORT_MAX];
    ref_report_mouse(m, REF_MOUSE_LEN, 0, 1, 0, &v);
    CHECK(!memcmp(m + 6, want, sizeof want));
    ref_report_kbd(m, 0, 1, &v);
    CHECK(!memcmp(m + 8, want, sizeof want));
    CHECK_EQ(m[2], REF_KEY_USAGE);
    /* high-bandwidth padding is zero */
    ref_report_mouse(m, REF_HS3X_MPS, 0, 0, 0, &v);
    for (unsigned i = REF_MOUSE_LEN; i < REF_HS3X_MPS; i++) CHECK_EQ(m[i], 0);
}

static void strings(void)
{
    CASE("strings");
    uint8_t b[256];
    CHECK_EQ(ref_desc_string(0, "x", b, sizeof b), 4);
    CHECK_EQ(b[2] | b[3] << 8, 0x0409);
    uint16_t n = ref_desc_string(REF_STR_SERIAL, "ABCD", b, sizeof b);
    CHECK_EQ(n, 10);
    CHECK_EQ(b[0], 10);
    CHECK_EQ(b[1], 3);
    CHECK_EQ(b[2], 'A');
    CHECK_EQ(b[3], 0);
    CHECK_EQ(ref_desc_string(0xEE, "x", b, sizeof b), 0); /* no MS OS descriptor */
    CHECK(ref_desc_string(REF_STR_PRODUCT, "x", b, sizeof b) > 2);
}

int main(void)
{
    static const char *names[][2] = {{"fs1k", "fs1k"}, {"hs8k at FS", "hs8k at HS"}, {"hs2x at FS", "hs2x at HS"},
                                     {"hs3x at FS", "hs3x at HS"}};
    for (uint8_t m = 0; m < REF_MODE_COUNT; m++)
        for (uint8_t hs = 0; hs <= (uint8_t)ref_mode_is_hs(m); hs++) {
            CASE(names[m][hs]);
            one_mode(m, hs);
        }
    vendor_field();
    strings();
    printf("test_desc: ok (4 modes at FS and HS parsed by the H743 HID parser, other-speed configuration, vendor field "
           "layout, strings)\n");
    return 0;
}
