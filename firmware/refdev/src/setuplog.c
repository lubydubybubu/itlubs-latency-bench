#include "setuplog.h"

#include <stdio.h>
#include <string.h>

void ref_setuplog_clear(struct ref_setuplog *l) { l->n = 0, l->dropped = 0; }

void ref_setuplog_add(struct ref_setuplog *l, uint8_t kind, uint8_t speed, uint32_t t_us, const uint8_t *pkt)
{
    if (l->n >= REF_SETUPLOG_N) {
        if (l->dropped < 0xFFFFu) l->dropped++;
        return;
    }
    struct ref_setup_ent *e = &l->e[l->n++];
    e->t_us = t_us, e->kind = kind, e->speed = speed;
    if (pkt) memcpy(e->pkt, pkt, 8);
    else memset(e->pkt, 0, 8);
}

uint16_t ref_setuplog_pack(const struct ref_setuplog *l, uint16_t first, uint8_t *buf, uint16_t cap)
{
    uint16_t w = 0;
    for (uint16_t i = first; i < l->n && (uint32_t)w + REF_SETUPLOG_WIRE <= cap; i++) {
        const struct ref_setup_ent *e = &l->e[i];
        uint8_t *p = buf + w;
        p[0] = (uint8_t)e->t_us, p[1] = (uint8_t)(e->t_us >> 8), p[2] = (uint8_t)(e->t_us >> 16), p[3] = (uint8_t)(e->t_us >> 24);
        p[4] = e->kind, p[5] = e->speed;
        p[6] = (uint8_t)(l->n > 255 ? 255 : l->n);
        p[7] = (uint8_t)(l->dropped > 255 ? 255 : l->dropped);
        memcpy(p + 8, e->pkt, 8);
        w = (uint16_t)(w + REF_SETUPLOG_WIRE);
    }
    return w;
}

static const char *desc_name(uint8_t t)
{
    switch (t) {
    case 1: return "Device";
    case 2: return "Configuration";
    case 3: return "String";
    case 6: return "Qualifier";
    case 7: return "OtherSpeed";
    case 0x0F: return "BOS";
    case 0x21: return "HID";
    case 0x22: return "Report";
    default: return "?";
    }
}

void ref_setup_describe(const uint8_t *p, char *out, uint16_t cap)
{
    uint8_t rt = p[0], rq = p[1];
    uint16_t val = (uint16_t)(p[2] | p[3] << 8), idx = (uint16_t)(p[4] | p[5] << 8), len = (uint16_t)(p[6] | p[7] << 8);
    uint8_t type = rt & 0x60u;
    if (type == 0x00) {
        switch (rq) {
        case 6:
            if ((val >> 8) == 3)
                snprintf(out, cap, "GET_DESCRIPTOR(String %u lang=0x%04x) len=%u", val & 0xFFu, idx, len);
            else if ((val >> 8) == 0x22)
                snprintf(out, cap, "GET_DESCRIPTOR(Report if=%u) len=%u", idx, len);
            else
                snprintf(out, cap, "GET_DESCRIPTOR(%s) len=%u", desc_name((uint8_t)(val >> 8)), len);
            return;
        case 5: snprintf(out, cap, "SET_ADDRESS %u", val); return;
        case 9: snprintf(out, cap, "SET_CONFIGURATION %u", val); return;
        case 8: snprintf(out, cap, "GET_CONFIGURATION"); return;
        case 0: snprintf(out, cap, "GET_STATUS rt=0x%02x idx=%u", rt, idx); return;
        case 1: snprintf(out, cap, "CLEAR_FEATURE rt=0x%02x f=%u idx=0x%x", rt, val, idx); return;
        case 3: snprintf(out, cap, "SET_FEATURE rt=0x%02x f=%u idx=0x%x", rt, val, idx); return;
        case 10: snprintf(out, cap, "GET_INTERFACE %u", idx); return;
        case 11: snprintf(out, cap, "SET_INTERFACE %u alt=%u", idx, val); return;
        default: break;
        }
    } else if (type == 0x20) {
        switch (rq) {
        case 0x0A: snprintf(out, cap, "SET_IDLE if=%u dur=%u id=%u", idx, val >> 8, val & 0xFFu); return;
        case 0x0B: snprintf(out, cap, "SET_PROTOCOL if=%u %s", idx, val ? "report" : "boot"); return;
        case 0x09: snprintf(out, cap, "SET_REPORT if=%u type=%u id=%u len=%u", idx, val >> 8, val & 0xFFu, len); return;
        case 0x01: snprintf(out, cap, "GET_REPORT if=%u type=%u id=%u len=%u", idx, val >> 8, val & 0xFFu, len); return;
        case 0x02: snprintf(out, cap, "GET_IDLE if=%u", idx); return;
        case 0x03: snprintf(out, cap, "GET_PROTOCOL if=%u", idx); return;
        default: break;
        }
    } else if (type == 0x40) {
        snprintf(out, cap, "VENDOR req=0x%02x val=0x%04x idx=0x%04x len=%u", rq, val, idx, len);
        return;
    }
    snprintf(out, cap, "REQ rt=0x%02x req=0x%02x val=0x%04x idx=0x%04x len=%u", rt, rq, val, idx, len);
}
