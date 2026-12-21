/* HID descriptor parsing for DUT host capture. No HAL: see hidparse.h. */
#include "hidparse.h"

#include <string.h>

/* ------------------------------------------------------------ configuration descriptor */
int hid_parse_config(const uint8_t *d, uint16_t len, struct hid_config *out)
{
    memset(out, 0, sizeof(*out));
    if (len < 9 || d[1] != 2 || d[0] < 9) return -1;
    uint16_t total = (uint16_t)(d[2] | d[3] << 8);
    if (total < len) len = total;
    out->value = d[5];
    struct hid_iface cur;
    int in_hid = 0, have_ep = 0;
    uint16_t i = 0;
    while (i + 2 <= len) {
        uint8_t bl = d[i], type = d[i + 1];
        if (bl < 2 || i + bl > len) return -1;
        const uint8_t *p = d + i;
        if (type == 4 && bl >= 9) { /* interface */
            if (in_hid && have_ep) {
                if (out->n < HID_MAX_IFACES) out->ifc[out->n++] = cur;
                else out->skipped++;
            }
            in_hid = p[3] == 0 && p[5] == 3; /* alternate setting 0, class HID */
            have_ep = 0;
            memset(&cur, 0, sizeof(cur));
            cur.number = p[2];
            cur.subclass = p[6];
            cur.protocol = p[7];
        } else if (type == 0x21 && in_hid && bl >= 9) { /* HID descriptor: (type, length) pairs from byte 6 */
            uint8_t nd = p[5];
            for (uint8_t k = 0; k < nd && 6 + 3 * k + 2 < bl; k++)
                if (p[6 + 3 * k] == 0x22) cur.rdesc_len = (uint16_t)(p[7 + 3 * k] | p[8 + 3 * k] << 8);
        } else if (type == 5 && in_hid && bl >= 7) { /* endpoint: first interrupt IN */
            if (!cur.ep_out && !(p[2] & 0x80) && (p[3] & 3) == 3) { /* first interrupt OUT */
                cur.ep_out = p[2];
                cur.mps_out = (uint16_t)((p[4] | p[5] << 8) & 0x7FF);
                cur.binterval_out = p[6];
            }
            if (!have_ep && (p[2] & 0x80) && (p[3] & 3) == 3) {
                uint16_t w = (uint16_t)(p[4] | p[5] << 8);
                cur.ep = p[2];
                cur.mps = w & 0x7FF;
                cur.mult = (uint8_t)((w >> 11) & 3);
                cur.binterval = p[6];
                have_ep = 1;
            }
        }
        i = (uint16_t)(i + bl);
    }
    if (in_hid && have_ep) {
        if (out->n < HID_MAX_IFACES) out->ifc[out->n++] = cur;
        else out->skipped++;
    }
    return 0;
}

uint32_t hid_poll_period_us(enum hid_speed speed, uint8_t b)
{
    if (speed == HID_SPEED_HIGH) {
        if (b < 1) b = 1;
        if (b > 16) b = 16;
        return 125u << (b - 1);
    }
    uint32_t ms = b ? b : 1, p = 1;
    if (ms > 32) ms = 32;
    while (p * 2 <= ms) p *= 2;
    return p * 1000u;
}

/* ------------------------------------------------------------ report descriptor */
#define MAX_SEG 16
struct seg {
    uint16_t page; /* 0 = take the usage page in effect at the main item */
    uint16_t min, max;
};

struct globals {
    uint16_t page;
    int32_t lmin, lmax;
    uint32_t rsize, rcount;
    uint8_t rid;
};

static int32_t item_s(const uint8_t *p, uint8_t n)
{
    if (n == 1) return (int8_t)p[0];
    if (n == 2) return (int16_t)(p[0] | p[1] << 8);
    if (n == 4) return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24);
    return 0;
}

static uint32_t item_u(const uint8_t *p, uint8_t n)
{
    if (n == 1) return p[0];
    if (n == 2) return (uint32_t)(p[0] | p[1] << 8);
    if (n == 4) return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
    return 0;
}

static int id_slot(struct hid_layout *l, uint8_t rid)
{
    for (int i = 0; i < l->nid; i++)
        if (l->id[i] == rid) return i;
    if (l->nid >= HID_MAX_IDS) return -1;
    l->id[l->nid] = rid;
    l->id_bytes[l->nid] = 0;
    return l->nid++;
}

static void add_field(struct hid_layout *l, const struct hid_field *f)
{
    /* merge a button/key bitmap entry into the previous run when contiguous */
    if (l->n && (f->kind == HF_BUTTONS || f->kind == HF_KEYVAR)) {
        struct hid_field *p = &l->f[l->n - 1];
        if (p->kind == f->kind && p->rid == f->rid && p->size == f->size && p->bit + p->size * p->count == f->bit &&
            p->usage + p->count == f->usage) {
            p->count++;
            return;
        }
    }
    if (l->n >= HID_MAX_FIELDS) {
        l->truncated = 1;
        return;
    }
    l->f[l->n++] = *f;
}

/* usage i of the current main item: segments in order; past the end the last
 * usage repeats (HID 1.11, 6.2.2.8) */
static int usage_at(const struct seg *s, int ns, uint16_t gpage, uint32_t i, uint16_t *page, uint16_t *usage)
{
    if (!ns) return 0;
    for (int k = 0; k < ns; k++) {
        uint32_t w = (uint32_t)(s[k].max - s[k].min) + 1u;
        if (i < w) {
            *page = s[k].page ? s[k].page : gpage;
            *usage = (uint16_t)(s[k].min + i);
            return 1;
        }
        i -= w;
    }
    *page = s[ns - 1].page ? s[ns - 1].page : gpage;
    *usage = s[ns - 1].max;
    return 1;
}

static void input_item(struct hid_layout *l, const struct globals *g, uint32_t flags, const struct seg *s, int ns,
                       uint32_t *bits)
{
    uint32_t size = g->rsize, count = g->rcount;
    if (!(flags & 1) && size >= 1 && size <= 32 && *bits < 0x10000u) { /* not constant (padding) */
        struct hid_field f = {0};
        f.rid = g->rid;
        f.size = (uint8_t)size;
        f.is_signed = g->lmin < 0;
        f.lmin = g->lmin;
        f.lmax = g->lmax;
        f.count = 1;
        if (flags & 2) { /* variable: one usage per entry */
            for (uint32_t i = 0; i < count && i < 1024; i++) {
                uint16_t page, u;
                if (!usage_at(s, ns, g->page, i, &page, &u)) break;
                f.bit = (uint16_t)(*bits + i * size);
                f.usage = u;
                f.kind = 0;
                if (page == 0x09 && u >= 1 && u <= 32) f.kind = HF_BUTTONS, l->has_buttons = 1;
                /* X/Y count as motion only when Relative (Input bit 2): an
                 * absolute X/Y (joystick, tablet, digitizer) is a position,
                 * and is ignored for motion matching */
                else if (page == 0x01 && u == 0x30 && (flags & 4)) f.kind = HF_X, l->has_xy = 1;
                else if (page == 0x01 && u == 0x31 && (flags & 4)) f.kind = HF_Y, l->has_xy = 1;
                else if (page == 0x01 && u == 0x38) f.kind = HF_WHEEL;
                else if (page == 0x07 && u <= 0xFF) f.kind = HF_KEYVAR, l->has_keys = 1;
                if (f.kind) add_field(l, &f);
            }
        } else { /* array: entries hold indices into the usage range */
            uint16_t page, u;
            if (usage_at(s, ns, g->page, 0, &page, &u) && page == 0x07) {
                f.kind = HF_KEYARR;
                f.bit = (uint16_t)*bits;
                f.count = (uint16_t)(count > 0xFFFF ? 0xFFFF : count);
                f.usage = u;
                f.is_signed = 0;
                l->has_keys = 1;
                add_field(l, &f);
            }
        }
    }
    *bits += size * count;
}

/* Output item: note where Num/Caps/Scroll Lock (LED page, usages 1..3) are.
 * Only 1-bit variable fields count; the first report ID that has one is the
 * LED report, lock usages under other IDs are ignored. bad: a lock usage in a
 * layout the host does not write (array selector, wider than 1 bit). */
static void output_item(struct hid_layout *l, const struct globals *g, uint32_t flags, const struct seg *s, int ns,
                        uint32_t bits, int slot, int *led_slot, int *bad)
{
    if (flags & 1) return; /* constant: padding */
    if (!(flags & 2)) {    /* array: a lock usage in the selector range is not a bit the host can set */
        for (int k = 0; k < ns; k++)
            if ((s[k].page ? s[k].page : g->page) == 0x08 && s[k].min <= 3 && s[k].max >= 1) *bad = 1;
        return;
    }
    for (uint32_t i = 0; i < g->rcount && i < 1024; i++) {
        uint16_t page, u;
        if (!usage_at(s, ns, g->page, i, &page, &u)) break;
        if (page != 0x08 || u < 1 || u > 3) continue; /* other indicators (Compose, Kana, ...) and vendor fields */
        if (g->rsize != 1) {
            *bad = 1;
            continue;
        }
        if (*led_slot < 0) *led_slot = slot;
        if (slot != *led_slot) continue;
        uint32_t at = bits + i;
        if (at >= HID_LED_NONE) {
            *bad = 1;
            continue;
        }
        if (l->led_bit[u - 1] == HID_LED_NONE) l->led_bit[u - 1] = (uint16_t)at;
    }
}

static int parse_report(const uint8_t *d, uint16_t len, struct hid_layout *l);

int hid_parse_report(const uint8_t *d, uint16_t len, struct hid_layout *l)
{
    int rc = parse_report(d, len, l);
    if (rc) { /* malformed: never write an LED report from a partial parse */
        l->has_led = 0;
        l->led_rid = 0;
        l->led_bytes = 0;
    }
    return rc;
}

static int parse_report(const uint8_t *d, uint16_t len, struct hid_layout *l)
{
    memset(l, 0, sizeof(*l));
    struct globals g = {0}, stack[4];
    int sp = 0;
    struct seg s[MAX_SEG];
    int ns = 0, have_min = 0;
    uint16_t min_page = 0, umin = 0;
    uint32_t bits[HID_MAX_IDS] = {0}, obits[HID_MAX_IDS] = {0};
    int slot = id_slot(l, 0), led_slot = -1, led_bad = 0;
    for (int k = 0; k < 3; k++) l->led_bit[k] = HID_LED_NONE;
    uint16_t i = 0;
    while (i < len) {
        uint8_t b = d[i];
        if (b == 0xFE) { /* long item: skip */
            if (i + 2 >= len) return -1;
            i = (uint16_t)(i + 3 + d[i + 1]);
            continue;
        }
        uint8_t n = b & 3;
        if (n == 3) n = 4;
        if (i + 1 + n > len) return -1;
        const uint8_t *p = d + i + 1;
        uint8_t type = (b >> 2) & 3, tag = b >> 4;
        if (type == 0) { /* main */
            /* size x count of a data item: checked before multiplying (a 32-bit
             * wrap would give a plausible short length) */
            if ((tag == 8 || tag == 9) && g.rcount && g.rsize > 0xFFFFu * 8u / g.rcount) return -1;
            if (tag == 8) { /* Input */
                if (slot < 0) return -1;
                input_item(l, &g, item_u(p, n), s, ns, &bits[slot]);
                if (bits[slot] > 0xFFFFu * 8u) return -1;
                l->id_bytes[slot] = (uint16_t)((bits[slot] + 7) / 8);
            }
            if (tag == 9 && slot < 0) led_bad = 1; /* more report IDs than tracked */
            if (tag == 9 && slot >= 0) { /* Output: its length, and where the lock LEDs are */
                output_item(l, &g, item_u(p, n), s, ns, obits[slot], slot, &led_slot, &led_bad);
                obits[slot] += g.rsize * g.rcount;
                if (obits[slot] > 0xFFFFu * 8u) return -1;
            }
            /* Output, Feature, Collection, End Collection: no input layout */
            ns = 0;
            have_min = 0;
        } else if (type == 1) { /* global */
            switch (tag) {
            case 0: g.page = (uint16_t)item_u(p, n); break;
            case 1: g.lmin = item_s(p, n); break;
            case 2: g.lmax = item_s(p, n); break;
            case 7: g.rsize = item_u(p, n); break;
            case 8:
                g.rid = (uint8_t)item_u(p, n);
                if (!g.rid) return -1; /* report ID 0 is reserved */
                if (!l->uses_ids) { /* first ID: drop the implicit ID 0 if nothing was declared under it */
                    l->uses_ids = 1;
                    if (bits[0] == 0) {
                        l->nid = 0;
                        if (obits[0]) led_bad |= led_slot == 0; /* output without an ID, then IDs: mixed */
                        obits[0] = 0;
                        if (led_slot == 0) led_slot = -1;
                    }
                }
                slot = id_slot(l, g.rid);
                break;
            case 9: g.rcount = item_u(p, n); break;
            case 10:
                if (sp >= 4) return -1;
                stack[sp++] = g;
                break;
            case 11:
                if (!sp) return -1;
                g = stack[--sp];
                slot = id_slot(l, g.rid);
                break;
            default: break;
            }
            /* logical max encoded without a sign bit (e.g. 0xFF with min 0) */
            if ((tag == 1 || tag == 2) && g.lmax < g.lmin && n < 4) g.lmax = (int32_t)item_u(p, n);
        } else if (type == 2) { /* local */
            uint32_t v = item_u(p, n);
            uint16_t page = n == 4 ? (uint16_t)(v >> 16) : 0;
            if (tag == 0 && ns < MAX_SEG) {
                s[ns].page = page, s[ns].min = s[ns].max = (uint16_t)v;
                ns++;
            } else if (tag == 1) {
                umin = (uint16_t)v, min_page = page, have_min = 1;
            } else if (tag == 2 && have_min && ns < MAX_SEG) {
                uint16_t umax = (uint16_t)v;
                if (umax < umin) return -1;
                s[ns].page = min_page ? min_page : page, s[ns].min = umin, s[ns].max = umax;
                ns++;
                have_min = 0;
            }
        }
        i = (uint16_t)(i + 1 + n);
    }
    if (led_slot >= 0 && !led_bad) {
        l->has_led = 1;
        l->led_rid = l->id[led_slot];
        l->led_bytes = (uint16_t)((obits[led_slot] + 7) / 8);
    }
    return 0;
}

void hid_layout_boot(uint8_t protocol, struct hid_layout *l)
{
    memset(l, 0, sizeof(*l));
    l->nid = 1;
    if (protocol == 1) { /* keyboard: modifiers, reserved, 6 key indices */
        l->f[0] = (struct hid_field){.kind = HF_KEYVAR, .size = 1, .bit = 0, .count = 8, .usage = 0xE0, .lmax = 1};
        l->f[1] = (struct hid_field){.kind = HF_KEYARR, .size = 8, .bit = 16, .count = 6, .usage = 0, .lmax = 255};
        l->n = 2;
        l->has_keys = 1;
        l->id_bytes[0] = 8;
    } else { /* mouse: 3 buttons, X, Y (bytes 0..2) */
        l->f[0] = (struct hid_field){.kind = HF_BUTTONS, .size = 1, .bit = 0, .count = 3, .usage = 1, .lmax = 1};
        l->f[1] = (struct hid_field){.kind = HF_X, .size = 8, .is_signed = 1, .bit = 8, .count = 1, .lmin = -127, .lmax = 127};
        l->f[2] = (struct hid_field){.kind = HF_Y, .size = 8, .is_signed = 1, .bit = 16, .count = 1, .lmin = -127, .lmax = 127};
        l->n = 3;
        l->has_xy = l->has_buttons = 1;
        l->id_bytes[0] = 3;
    }
}

/* ------------------------------------------------------------ decode */
static int get_bits(const uint8_t *r, uint16_t len, uint32_t bit, uint8_t size, uint32_t *v)
{
    if (bit + size > (uint32_t)len * 8u) return 0;
    uint32_t x = 0;
    for (uint8_t k = 0; k < size; k++) {
        uint32_t b = bit + k;
        x |= (uint32_t)((r[b >> 3] >> (b & 7)) & 1) << k;
    }
    *v = x;
    return 1;
}

static int32_t sext(uint32_t v, uint8_t size) { return size < 32 && (v >> (size - 1)) & 1 ? (int32_t)(v | ~((1u << size) - 1)) : (int32_t)v; }

static void key_set(struct hid_state *s, uint32_t u, int on)
{
    if (u > 255) return;
    if (on) s->keys[u >> 3] |= (uint8_t)(1u << (u & 7));
    else s->keys[u >> 3] &= (uint8_t)~(1u << (u & 7));
}

void hid_apply(const struct hid_layout *l, const uint8_t *r, uint16_t len, struct hid_state *s, struct hid_delta *d)
{
    memset(d, 0, sizeof(*d));
    uint8_t rid = 0;
    if (l->uses_ids) {
        if (!len) return;
        rid = r[0], r++, len--;
    }
    /* two passes: key arrays first (they rewrite their whole usage range),
     * then everything else, so a bitmap (e.g. the modifier byte) wins */
    for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < l->n; i++) {
        const struct hid_field *f = &l->f[i];
        if (f->rid != rid || (f->kind == HF_KEYARR) != (pass == 0)) continue;
        uint32_t v;
        switch (f->kind) {
        case HF_X:
        case HF_Y:
        case HF_WHEEL: {
            if (!get_bits(r, len, f->bit, f->size, &v)) break;
            int32_t x = f->is_signed ? sext(v, f->size) : (int32_t)v;
            d->known = 1;
            if (f->kind == HF_X) d->dx += x;
            else if (f->kind == HF_Y) d->dy += x;
            else d->wheel += x;
            break;
        }
        case HF_BUTTONS:
            for (uint16_t k = 0; k < f->count; k++) {
                uint32_t n = (uint32_t)f->usage + k; /* button number, 1-based */
                if (n < 1 || n > 32 || !get_bits(r, len, f->bit + (uint32_t)k * f->size, f->size, &v)) continue;
                d->known = 1;
                if (v) s->buttons |= 1u << (n - 1);
                else s->buttons &= ~(1u << (n - 1));
            }
            break;
        case HF_KEYVAR:
            for (uint16_t k = 0; k < f->count; k++) {
                if (!get_bits(r, len, f->bit + (uint32_t)k * f->size, f->size, &v)) continue;
                d->known = 1;
                key_set(s, (uint32_t)f->usage + k, v != 0);
            }
            break;
        case HF_KEYARR: {
            /* all entries present? (a short report leaves the state alone) */
            if ((uint32_t)f->bit + (uint32_t)f->size * f->count > (uint32_t)len * 8u) break;
            /* ErrorRollOver (usage 1) in any entry: phantom state, keep the previous keys */
            int rollover = 0;
            for (uint16_t k = 0; k < f->count; k++) {
                get_bits(r, len, f->bit + (uint32_t)k * f->size, f->size, &v);
                if ((int32_t)v >= f->lmin && (int32_t)v <= f->lmax && f->usage + (v - (uint32_t)f->lmin) == 1) rollover = 1;
            }
            d->known = 1;
            if (rollover) break;
            /* the array reports the complete set of its usage range (minus modifiers
             * reported elsewhere): clear the range, then set what is listed */
            uint32_t first = f->usage, last = (uint32_t)f->usage + (uint32_t)(f->lmax - f->lmin);
            if (last > 255) last = 255;
            for (uint32_t u = first < 4 ? 4 : first; u <= last; u++) key_set(s, u, 0);
            for (uint16_t k = 0; k < f->count; k++) {
                get_bits(r, len, f->bit + (uint32_t)k * f->size, f->size, &v);
                if ((int32_t)v < f->lmin || (int32_t)v > f->lmax) continue;
                uint32_t u = f->usage + (v - (uint32_t)f->lmin);
                if (u >= 4) key_set(s, u, 1); /* 0 = none, 1..3 = error codes */
            }
            break;
        }
        default: break;
        }
    }
    d->motion = d->dx != 0 || d->dy != 0;
}

void hid_state_merge(struct hid_state *dst, const struct hid_state *src)
{
    dst->buttons |= src->buttons;
    for (int i = 0; i < 32; i++) dst->keys[i] |= src->keys[i];
}
