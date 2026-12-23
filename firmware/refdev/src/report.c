#include "report.h"

#include <string.h>

#include "refdev.h"

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, (uint16_t)v), put16(p + 2, (uint16_t)(v >> 16)); }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t get32(const uint8_t *p) { return get16(p) | (uint32_t)get16(p + 2) << 16; }

void ref_vendor_put(uint8_t *p, const struct ref_vendor *v)
{
    put16(p + 0, v->seq);
    put16(p + 2, v->edge_seq);
    p[4] = v->flags;
    p[5] = REF_VF_LAYOUT;
    put16(p + 6, v->delay_us);
    put32(p + 8, v->t_edge_us);
    put32(p + 12, v->t_arm_us);
    put32(p + 16, v->edge_to_arm_ticks);
    put32(p + 20, v->prev_edge_to_ack_ticks);
}

void ref_vendor_put_timing(uint8_t *p, const struct ref_vendor *v)
{
    put32(p + 12, v->t_arm_us);
    put32(p + 16, v->edge_to_arm_ticks);
}

void ref_vendor_get(const uint8_t *p, struct ref_vendor *v)
{
    v->seq = get16(p + 0);
    v->edge_seq = get16(p + 2);
    v->flags = p[4];
    v->delay_us = get16(p + 6);
    v->t_edge_us = get32(p + 8);
    v->t_arm_us = get32(p + 12);
    v->edge_to_arm_ticks = get32(p + 16);
    v->prev_edge_to_ack_ticks = get32(p + 20);
}

uint16_t ref_report_mouse(uint8_t *buf, uint16_t len, int boot, int pressed, int16_t dx, const struct ref_vendor *v)
{
    if (boot) {
        buf[0] = pressed ? 1u : 0u;
        buf[1] = (uint8_t)(int8_t)(dx > 127 ? 127 : dx < -127 ? -127 : dx);
        buf[2] = 0;
        return 3;
    }
    if (len < REF_MOUSE_LEN) len = REF_MOUSE_LEN;
    memset(buf, 0, len);
    buf[0] = pressed ? 1u : 0u;
    put16(buf + 1, (uint16_t)dx);
    /* Y = 0, wheel = 0 */
    ref_vendor_put(buf + REF_VF_OFF_MOUSE, v);
    return len;
}

uint16_t ref_report_kbd(uint8_t *buf, int boot, int pressed, const struct ref_vendor *v)
{
    memset(buf, 0, REF_KBD_LEN);
    if (pressed) buf[2] = REF_KEY_USAGE;
    if (boot) return 8;
    ref_vendor_put(buf + REF_VF_OFF_KBD, v);
    return REF_KBD_LEN;
}
