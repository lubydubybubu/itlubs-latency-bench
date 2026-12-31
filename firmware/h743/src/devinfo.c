/* DUT information lines: see devinfo.h. No HAL. */
#include "devinfo.h"

#include <stdio.h>
#include <string.h>

void devinfo_arm(struct devinfo *d) { d->armed = 1, d->next = 0; }
void devinfo_disarm(struct devinfo *d) { d->armed = 0, d->next = 0; }

static void hex(char *dst, const uint8_t *s, unsigned n)
{
    static const char h[] = "0123456789abcdef";
    for (unsigned i = 0; i < n; i++) dst[2 * i] = h[s[i] >> 4], dst[2 * i + 1] = h[s[i] & 15u];
    dst[2 * n] = 0;
}

static unsigned chunks(unsigned len)
{
    if (len > DEVINFO_DESC_MAX) len = DEVINFO_DESC_MAX;
    return len ? (len + DEVINFO_CHUNK - 1u) / DEVINFO_CHUNK : 0u;
}

static const char *speed_name(enum hid_speed s)
{
    return s == HID_SPEED_HIGH ? "high" : s == HID_SPEED_FULL ? "full" : "low";
}

static int raw(char *buf, size_t size, const char *head, const uint8_t *d, unsigned len, unsigned c)
{
    char h[2 * DEVINFO_CHUNK + 1];
    unsigned off = c * DEVINFO_CHUNK, n = len - off < DEVINFO_CHUNK ? len - off : DEVINFO_CHUNK;
    hex(h, d + off, n);
    snprintf(buf, size, "%s;off=%u;hex=%s", head, off, h);
    return 1;
}

int devinfo_line(const struct usbh_info *in, const struct usbh_desc *ds, unsigned k, char *buf, size_t size)
{
    if (!ds->dev_ok) return 0; /* nothing enumerated */
    unsigned line = 0;
    if (k == line++) {
        const uint8_t *v = ds->dev, *c = ds->cfg;
        char prod[2 * USBH_STR_KEEP + 1];
        /* the serial number never goes out (0.11.10: not even as hex, only whether there is one),
         * nor as the product name: a product string equal to the serial string (another index,
         * same text: same length and hash) is left out too */
        int same = ds->product_ok && ds->serial_ok && ds->product_len == ds->serial_len &&
                   usbh_str_hash(ds->product, ds->product_len) == ds->serial_hash;
        if (ds->product_ok && !same) hex(prod, ds->product, ds->product_len);
        else strcpy(prod, "none");
        snprintf(buf, size,
                 "DUTDESC;vid=%04x;pid=%04x;bcd_usb=%04x;bcd_dev=%04x;class=%u;subclass=%u;protocol=%u;mps0=%u;"
                 "ncfg=%u;i_mfr=%u;i_product=%u;i_serial=%u;speed=%s;cfg_attr=%u;max_power=%u;cfg_total=%u;"
                 "langid=%04x;product=%s;serial=%s",
                 (unsigned)(v[8] | v[9] << 8), (unsigned)(v[10] | v[11] << 8), (unsigned)(v[2] | v[3] << 8),
                 (unsigned)(v[12] | v[13] << 8), v[4], v[5], v[6], v[7], v[17], v[14], v[15], v[16],
                 speed_name(in->speed), ds->cfg_len >= 9 ? c[7] : 0u, ds->cfg_len >= 9 ? c[8] : 0u,
                 (unsigned)ds->cfg_total, (unsigned)ds->langid, prod, ds->serial_ok ? "present" : "none");
        return 1;
    }
    char head[96];
    if (k == line++) return raw(buf, size, "DUTRAW;kind=dev;len=18", ds->dev, 18, 0);
    unsigned nc = chunks(ds->cfg_len);
    if (k < line + nc) {
        snprintf(head, sizeof head, "DUTRAW;kind=cfg;len=%u;total=%u", (unsigned)ds->cfg_len, (unsigned)ds->cfg_total);
        return raw(buf, size, head, ds->cfg, ds->cfg_len, k - line);
    }
    line += nc;
    for (int i = 0; i < in->nif && i < HID_MAX_IFACES; i++) {
        /* bInterfaceNumber past the limit: not sent (the page keeps 0..DEVINFO_IF_NUM_MAX) */
        unsigned n = in->ifc[i].d.number <= DEVINFO_IF_NUM_MAX ? chunks(ds->rdesc_len[i]) : 0u;
        if (k < line + n) {
            snprintf(head, sizeof head, "DUTRAW;kind=rdesc;if=%u;len=%u;adv=%u", in->ifc[i].d.number,
                     (unsigned)ds->rdesc_len[i], (unsigned)in->ifc[i].d.rdesc_len);
            return raw(buf, size, head, ds->rdesc[i], ds->rdesc_len[i], k - line);
        }
        line += n;
    }
    if (k == line) {
        snprintf(buf, size, "DUTINFO;state=done;lines=%u", line);
        return 1;
    }
    return 0;
}

int devinfo_poll(struct devinfo *d, const struct usbh_info *in, const struct usbh_desc *ds, int allowed,
                 void (*send)(const char *line))
{
    if (!d->armed || !allowed) return 0;
    char buf[DEVINFO_LINE_MAX + 1];
    if (!devinfo_line(in, ds, d->next, buf, sizeof buf)) {
        devinfo_disarm(d);
        return 0;
    }
    send(buf);
    d->next++;
    return 1;
}
