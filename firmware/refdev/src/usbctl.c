#include "usbctl.h"

#include <string.h>

#include "refdev.h"
#include "tclock.h"

void ref_ctl_init(struct ref_usbctl *c, const struct ref_desc_set *d, const char *serial, struct ref_engine *e,
                  struct ref_setuplog *log)
{
    memset(c, 0, sizeof *c);
    c->d = d, c->serial = serial, c->e = e, c->log = log;
    ref_ctl_bus_reset(c, 0);
}

void ref_ctl_bus_reset(struct ref_usbctl *c, uint8_t hs)
{
    c->address = 0, c->config = 0, c->halted = 0, c->hs = hs;
    c->idle[0] = c->idle[1] = 0;
    c->protocol[0] = c->protocol[1] = 1;
    c->act = 0, c->ep_mask = 0;
}

static uint16_t clip(uint16_t n, uint16_t wlen) { return n < wlen ? n : wlen; }

static uint8_t in(uint16_t *len, uint16_t n, uint16_t wlen)
{
    *len = clip(n, wlen);
    return REF_CTL_IN;
}

static int ep_index(uint16_t idx)
{
    if ((idx & 0xFFu) == REF_EP_MOUSE) return 0;
    if ((idx & 0xFFu) == REF_EP_KBD) return 1;
    return -1;
}

static uint8_t standard(struct ref_usbctl *c, const uint8_t *p, uint8_t *buf, uint16_t *len)
{
    uint8_t rt = p[0], rq = p[1];
    uint16_t val = (uint16_t)(p[2] | p[3] << 8), idx = (uint16_t)(p[4] | p[5] << 8), wlen = (uint16_t)(p[6] | p[7] << 8);
    uint8_t recip = rt & 0x1Fu;
    const struct ref_desc_set *d = c->d;

    switch (rq) {
    case 6: { /* GET_DESCRIPTOR */
        if (!(rt & 0x80u)) return REF_CTL_STALL;
        uint8_t type = (uint8_t)(val >> 8), di = (uint8_t)val;
        if (recip == 0) {
            switch (type) {
            case 1: memcpy(buf, d->dev, 18); return in(len, 18, wlen);
            case 2: memcpy(buf, ref_desc_at(d, c->hs)->cfg, REF_CFG_LEN); return in(len, REF_CFG_LEN, wlen);
            case 3: {
                uint16_t n = ref_desc_string(di, c->serial, buf, 255);
                if (!n) return REF_CTL_STALL; /* incl. 0xEE (MS OS): no MS OS descriptor */
                return in(len, n, wlen);
            }
            case 6: /* device qualifier: dual-speed personalities only (fs1k is a full-speed-only device) */
                if (!d->dual) return REF_CTL_STALL;
                memcpy(buf, d->qual, 10);
                return in(len, 10, wlen);
            case 7: { /* other-speed configuration, consistent with the qualifier */
                uint16_t n = ref_desc_other_speed(d, c->hs, buf);
                if (!n) return REF_CTL_STALL;
                return in(len, n, wlen);
            }
            default: return REF_CTL_STALL; /* BOS, ... */
            }
        }
        if (recip == 1 && idx < 2) { /* interface: HID / report descriptor */
            if (type == 0x21) {
                memcpy(buf, ref_desc_hid(d, c->hs, (uint8_t)idx), 9);
                return in(len, 9, wlen);
            }
            if (type == 0x22) {
                uint16_t n = ref_desc_at(d, c->hs)->rdesc_len[idx];
                memcpy(buf, ref_desc_rdesc(d, c->hs, (uint8_t)idx), n);
                return in(len, n, wlen);
            }
        }
        return REF_CTL_STALL;
    }
    case 5: /* SET_ADDRESS */
        if (rt != 0x00 || val > 127) return REF_CTL_STALL;
        c->address = (uint8_t)val;
        c->act |= REF_ACT_SET_ADDRESS;
        return REF_CTL_STATUS;
    case 8: /* GET_CONFIGURATION */
        buf[0] = c->config;
        return in(len, 1, wlen);
    case 9: /* SET_CONFIGURATION */
        if (rt != 0x00 || (val & 0xFFu) > 1) return REF_CTL_STALL;
        c->config = (uint8_t)val;
        c->halted = 0;
        c->protocol[0] = c->protocol[1] = 1;
        c->idle[0] = c->idle[1] = 0; /* the engine starts the configuration the same way (ref_bus_reset) */
        c->act |= c->config ? REF_ACT_CONFIGURED : REF_ACT_UNCONFIGURED;
        return REF_CTL_STATUS;
    case 0: /* GET_STATUS */
        buf[0] = buf[1] = 0;
        if (recip == 2) {
            int i = ep_index(idx);
            if (i < 0 && (idx & 0x7Fu) != 0) return REF_CTL_STALL;
            if (i >= 0) buf[0] = (uint8_t)((c->halted >> i) & 1u);
        } else if (recip == 0) {
            buf[0] = 0x01; /* self powered (board +3V3) */
        }
        return in(len, 2, wlen);
    case 1: /* CLEAR_FEATURE */
    case 3: { /* SET_FEATURE */
        if (recip == 2 && val == 0) { /* ENDPOINT_HALT */
            int i = ep_index(idx);
            if (i < 0) return (idx & 0x7Fu) == 0 ? REF_CTL_STATUS : REF_CTL_STALL;
            if (rq == 3) c->halted |= (uint8_t)(1u << i), c->act |= REF_ACT_HALT;
            else c->halted &= (uint8_t)~(1u << i), c->act |= REF_ACT_UNHALT;
            c->ep_mask |= (uint8_t)(1u << i);
            return REF_CTL_STATUS;
        }
        if (recip == 0 && val == 1) return REF_CTL_STATUS; /* remote wakeup: accepted, never used */
        return REF_CTL_STALL;
    }
    case 10: /* GET_INTERFACE */
        if (idx >= 2 || !c->config) return REF_CTL_STALL;
        buf[0] = 0;
        return in(len, 1, wlen);
    case 11: /* SET_INTERFACE */
        return (idx < 2 && val == 0) ? REF_CTL_STATUS : REF_CTL_STALL;
    default:
        return REF_CTL_STALL;
    }
}

static uint8_t hid_class(struct ref_usbctl *c, const uint8_t *p, uint8_t *buf, uint16_t *len)
{
    uint8_t rq = p[1];
    uint16_t val = (uint16_t)(p[2] | p[3] << 8), idx = (uint16_t)(p[4] | p[5] << 8), wlen = (uint16_t)(p[6] | p[7] << 8);
    if ((p[0] & 0x1Fu) != 1 || idx >= 2) return REF_CTL_STALL;
    switch (rq) {
    case 0x0A: /* SET_IDLE: duration (4 ms units) in the high byte; report ID 0 = all (no report IDs here) */
        if ((val & 0xFFu) != 0) return REF_CTL_STALL;
        c->idle[idx] = (uint8_t)(val >> 8);
        if (c->e) ref_ep_set_idle(c->e, (uint8_t)idx, c->idle[idx]);
        return REF_CTL_STATUS;
    case 0x02: /* GET_IDLE */
        if ((val & 0xFFu) != 0) return REF_CTL_STALL;
        buf[0] = c->idle[idx];
        return in(len, 1, wlen);
    case 0x0B: /* SET_PROTOCOL: 0 boot, 1 report */
        if (val > 1) return REF_CTL_STALL;
        c->protocol[idx] = (uint8_t)val;
        /* an armed report in the old format is rebuilt before the status
         * stage (src/usbd.c), so no IN after the request returns it */
        if (c->e && ref_ep_set_boot(c->e, (uint8_t)idx, val == 0)) {
            c->act |= REF_ACT_PROTOCOL;
            c->ep_mask |= (uint8_t)(1u << idx);
        }
        return REF_CTL_STATUS;
    case 0x03: buf[0] = c->protocol[idx]; return in(len, 1, wlen);
    case 0x01: { /* GET_REPORT(Input): the current state, vendor field zero */
        if ((val >> 8) != 1 || (val & 0xFFu) != 0) return REF_CTL_STALL;
        struct ref_vendor v;
        memset(&v, 0, sizeof v);
        uint8_t pressed = c->e ? c->e->ep[idx].pressed : 0;
        uint8_t boot = c->protocol[idx] == 0;
        uint16_t n = idx == 0 ? ref_report_mouse(buf, ref_desc_at(c->d, c->hs)->report_len[0], boot, pressed, 0, &v)
                              : ref_report_kbd(buf, boot, pressed, &v);
        return in(len, n, wlen);
    }
    case 0x09: /* SET_REPORT(Output): keyboard LEDs, 1 byte */
        if (idx != REF_IF_KBD || (val >> 8) != 2 || (val & 0xFFu) != 0 || wlen < 1 || wlen > 8) return REF_CTL_STALL;
        return REF_CTL_OUT;
    default:
        return REF_CTL_STALL;
    }
}

static uint8_t vendor(struct ref_usbctl *c, const uint8_t *p, uint8_t *buf, uint16_t *len)
{
    uint8_t rt = p[0], rq = p[1];
    uint16_t val = (uint16_t)(p[2] | p[3] << 8), idx = (uint16_t)(p[4] | p[5] << 8), wlen = (uint16_t)(p[6] | p[7] << 8);
    if (rt == 0x40) {
        if (wlen) return REF_CTL_STALL; /* OUT requests carry no data stage */
        switch (rq) {
        case REF_VREQ_SET_MODE:
            if (val >= REF_MODE_COUNT) return REF_CTL_STALL;
            c->new_mode = (uint8_t)val;
            c->act |= REF_ACT_MODE;
            return REF_CTL_STATUS;
        case REF_VREQ_CLEAR_ENUMLOG:
            if (c->log) ref_setuplog_clear(c->log);
            return REF_CTL_STATUS;
        case REF_VREQ_SET_DELAY: {
            uint32_t us = val | (uint32_t)idx << 16;
            if (us > REF_DELAY_MAX_US || !c->e) return REF_CTL_STALL;
            struct ref_cfg cfg = c->e->cfg;
            cfg.delay_us = us;
            ref_set_cfg(c->e, &cfg);
            return REF_CTL_STATUS;
        }
        case REF_VREQ_SET_CHEAT: {
            if (!c->e) return REF_CTL_STALL; /* wValue <= 65535 us < REF_CHEAT_MAX_US */
            struct ref_cfg cfg = c->e->cfg;
            cfg.cheat_penalty_us = val;
            if (idx) cfg.cheat_tol_us = idx;
            ref_set_cfg(c->e, &cfg);
            return REF_CTL_STATUS;
        }
        default:
            return REF_CTL_STALL;
        }
    }
    if (rt == 0xC0) {
        switch (rq) {
        case REF_VREQ_GET_ENUMLOG: {
            if (!c->log) return REF_CTL_STALL;
            uint16_t cap = wlen < REF_CTL_BUF ? wlen : REF_CTL_BUF;
            *len = ref_setuplog_pack(c->log, val, buf, cap);
            return REF_CTL_IN;
        }
        case REF_VREQ_GET_STATUS:
            if (!c->e) return REF_CTL_STALL;
            ref_status_pack(c->e, c->config != 0, buf);
            return in(len, REF_STATUS_WIRE, wlen);
        default:
            return REF_CTL_STALL;
        }
    }
    return REF_CTL_STALL;
}

uint8_t ref_ctl_setup(struct ref_usbctl *c, const uint8_t pkt[8], uint8_t *buf, uint16_t *len)
{
    memcpy(c->pkt, pkt, 8);
    c->act = 0, c->ep_mask = 0;
    *len = 0;
    switch (pkt[0] & 0x60u) {
    case 0x00: return standard(c, pkt, buf, len);
    case 0x20: return hid_class(c, pkt, buf, len);
    case 0x40: return vendor(c, pkt, buf, len);
    default: return REF_CTL_STALL;
    }
}

int ref_ctl_out_data(struct ref_usbctl *c, const uint8_t *buf, uint16_t len)
{
    if (c->pkt[0] == 0x21 && c->pkt[1] == 0x09 && len >= 1) {
        c->leds = buf[0];
        return 1;
    }
    return 0;
}
