/* Host test for the DUT information lines (src/devinfo.c, linked unchanged).
 * Build and run: make -C firmware/h743/test
 *
 * The capture side (usbh.c keeps what the enumeration read, without extra
 * requests) is tested in test_usbh (devinfo group). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "devinfo.h"

static int n;
#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "FAIL %s:%d (case %d): %s\n", __FILE__, __LINE__, n, #cond); \
            exit(1);                                                                   \
        }                                                                              \
    } while (0)

static char sent[DEVINFO_LINES_MAX + 4][DEVINFO_LINE_MAX + 1];
static int nsent;
static void send(const char *l)
{
    CHECK(nsent < (int)(DEVINFO_LINES_MAX + 4));
    CHECK(strlen(l) <= DEVINFO_LINE_MAX);
    CHECK(!strstr(l, ";serial=") || strstr(l, ";serial=present") || strstr(l, ";serial=none")); /* never the text */
    strcpy(sent[nsent++], l);
}

static struct usbh_info in;
static struct usbh_desc ds;

static void setup(void)
{
    memset(&in, 0, sizeof in);
    memset(&ds, 0, sizeof ds);
    static const uint8_t dev[18] = {18, 1, 0x00, 0x02, 0, 0, 0, 64, 0x6d, 0x04, 0x9a, 0xc5, 0x23, 0x01, 1, 2, 3, 1};
    memcpy(ds.dev, dev, 18);
    ds.dev_ok = 1;
    in.speed = HID_SPEED_HIGH;
    in.state = USBH_RUN;
    ds.cfg_len = 34, ds.cfg_total = 34;
    for (int i = 0; i < 34; i++) ds.cfg[i] = (uint8_t)i;
    ds.cfg[7] = 0xA0, ds.cfg[8] = 49;
    ds.langid = 0x0409;
    static const uint8_t prod[] = {'M', 0, 'o', 0, 'u', 0, 's', 0, 'e', 0};
    memcpy(ds.product, prod, sizeof prod);
    ds.product_len = sizeof prod, ds.product_ok = 1;
    in.nif = 2;
    in.ifc[0].d.number = 0, in.ifc[0].d.rdesc_len = 300;
    in.ifc[1].d.number = 2, in.ifc[1].d.rdesc_len = 21;
    ds.rdesc_len[0] = 300, ds.rdesc_len[1] = 21;
    for (int i = 0; i < 300; i++) ds.rdesc[0][i] = (uint8_t)(i * 7);
    for (int i = 0; i < 21; i++) ds.rdesc[1][i] = (uint8_t)(0xF0 + i);
}

int main(void)
{
    char buf[DEVINFO_LINE_MAX + 1];
    struct devinfo d;

    /* 1: the whole sequence, one line per allowed pass */
    n = 1;
    setup();
    nsent = 0;
    devinfo_arm(&d);
    for (int p = 0; p < 40; p++) devinfo_poll(&d, &in, &ds, 1, send);
    CHECK(!d.armed);
    /* DUTDESC, dev, 1 cfg, 3 + 1 rdesc, done */
    CHECK(nsent == 8);
    CHECK(!strcmp(sent[0], "DUTDESC;vid=046d;pid=c59a;bcd_usb=0200;bcd_dev=0123;class=0;subclass=0;protocol=0;mps0=64;"
                           "ncfg=1;i_mfr=1;i_product=2;i_serial=3;speed=high;cfg_attr=160;max_power=49;cfg_total=34;"
                           "langid=0409;product=4d006f00750073006500;serial=none"));
    CHECK(!strcmp(sent[1], "DUTRAW;kind=dev;len=18;off=0;hex=12010002000000406d049ac5230101020301"));
    CHECK(!strncmp(sent[2], "DUTRAW;kind=cfg;len=34;total=34;off=0;hex=000102030405", 54));
    CHECK(strlen(strstr(sent[2], "hex=") + 4) == 68);
    CHECK(!strncmp(sent[3], "DUTRAW;kind=rdesc;if=0;len=300;adv=300;off=0;hex=00070e15", 57));
    CHECK(strlen(strstr(sent[3], "hex=") + 4) == 2 * DEVINFO_CHUNK);
    CHECK(!strncmp(sent[4], "DUTRAW;kind=rdesc;if=0;len=300;adv=300;off=128;hex=", 51));
    CHECK(!strncmp(sent[5], "DUTRAW;kind=rdesc;if=0;len=300;adv=300;off=256;hex=", 51));
    CHECK(strlen(strstr(sent[5], "hex=") + 4) == 2 * 44);
    CHECK(!strcmp(sent[6], "DUTRAW;kind=rdesc;if=2;len=21;adv=21;off=0;hex=f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff0001020304"));
    CHECK(!strcmp(sent[7], "DUTINFO;state=done;lines=7"));

    /* 2: not allowed (CDC busy, a run): nothing goes out and nothing is skipped */
    n = 2;
    nsent = 0;
    devinfo_arm(&d);
    for (int p = 0; p < 10; p++) CHECK(!devinfo_poll(&d, &in, &ds, 0, send));
    CHECK(nsent == 0 && d.armed && d.next == 0);
    CHECK(devinfo_poll(&d, &in, &ds, 1, send) == 1);
    for (int p = 0; p < 5; p++) devinfo_poll(&d, &in, &ds, 0, send); /* a run starts: held */
    CHECK(nsent == 1 && d.next == 1);
    while (devinfo_poll(&d, &in, &ds, 1, send)) {
    }
    CHECK(nsent == 8 && !strcmp(sent[1], "DUTRAW;kind=dev;len=18;off=0;hex=12010002000000406d049ac5230101020301"));

    /* 3: disarmed (detach) stops the rest; nothing enumerated -> no lines */
    n = 3;
    nsent = 0;
    devinfo_arm(&d);
    devinfo_poll(&d, &in, &ds, 1, send);
    devinfo_disarm(&d);
    CHECK(!devinfo_poll(&d, &in, &ds, 1, send) && nsent == 1);
    ds.dev_ok = 0;
    CHECK(!devinfo_line(&in, &ds, 0, buf, sizeof buf));

    /* 4: longest line: 63-code-unit product string, wide fields, still fits out(); the serial
     * number only as present (0.11.10: its text never goes out) */
    n = 4;
    setup();
    ds.product_len = ds.serial_len = USBH_STR_KEEP;
    ds.serial_ok = 1, ds.serial_hash = 0x12345678u;
    memset(ds.product, 0xFF, USBH_STR_KEEP);
    ds.cfg_total = 65535;
    ds.dev[4] = ds.dev[5] = ds.dev[6] = ds.dev[7] = ds.dev[14] = ds.dev[15] = ds.dev[16] = ds.dev[17] = 255;
    CHECK(devinfo_line(&in, &ds, 0, buf, sizeof buf));
    CHECK(strlen(buf) < DEVINFO_LINE_MAX);
    CHECK(strstr(buf, ";product=ffff") && strlen(strstr(buf, ";product=") + 9) == 2 * USBH_STR_KEEP + 15);
    CHECK(!strcmp(strstr(buf, ";serial="), ";serial=present"));
    /* an empty product string is "" (read, empty), not none */
    ds.product_len = 0;
    devinfo_line(&in, &ds, 0, buf, sizeof buf);
    CHECK(strstr(buf, ";product=;serial=present"));

    /* 4b: the product string repeats the serial number (another index, same text): product=none,
     * the serial number never goes out as the product name (PR #43 review) */
    n = 41;
    setup();
    ds.serial_hash = usbh_str_hash(ds.product, ds.product_len);
    ds.serial_len = ds.product_len, ds.serial_ok = 1;
    devinfo_line(&in, &ds, 0, buf, sizeof buf);
    CHECK(!strcmp(strstr(buf, ";product="), ";product=none;serial=present"));
    {
        static const uint8_t other[] = {'N', 0, 'o', 0, 'u', 0, 's', 0, 'e', 0}; /* different text: the product stays */
        ds.serial_hash = usbh_str_hash(other, sizeof other);
    }
    devinfo_line(&in, &ds, 0, buf, sizeof buf);
    CHECK(!strcmp(strstr(buf, ";product="), ";product=4d006f00750073006500;serial=present"));
    ds.serial_len = 8; /* same hash, another length: another string, the product stays */
    ds.serial_hash = usbh_str_hash(ds.product, ds.product_len);
    devinfo_line(&in, &ds, 0, buf, sizeof buf);
    CHECK(strstr(buf, ";product=4d006f00750073006500;serial=present"));

    /* 42: limits shared with the page: bInterfaceNumber past DEVINFO_IF_NUM_MAX is not sent,
     * the set stays under DEVINFO_LINES_MAX lines */
    n = 42;
    setup();
    in.ifc[1].d.number = 32;
    nsent = 0;
    devinfo_arm(&d);
    while (devinfo_poll(&d, &in, &ds, 1, send)) {
    }
    CHECK(nsent == 7 && !strcmp(sent[6], "DUTINFO;state=done;lines=6"));
    for (int i = 0; i < nsent; i++) CHECK(!strstr(sent[i], "if=32"));
    setup();
    in.nif = HID_MAX_IFACES;
    ds.cfg_len = USBH_CFG_KEEP;
    for (int i = 0; i < HID_MAX_IFACES; i++)
        in.ifc[i].d.number = (uint8_t)i, in.ifc[i].d.rdesc_len = USBH_RDESC_KEEP, ds.rdesc_len[i] = USBH_RDESC_KEEP;
    nsent = 0;
    devinfo_arm(&d);
    while (devinfo_poll(&d, &in, &ds, 1, send)) {
    }
    CHECK((unsigned)nsent == DEVINFO_LINES_MAX);

    /* 5: no report descriptors, no configuration copy: DUTDESC, dev, done */
    n = 5;
    setup();
    ds.cfg_len = 0, ds.rdesc_len[0] = ds.rdesc_len[1] = 0;
    nsent = 0;
    devinfo_arm(&d);
    while (devinfo_poll(&d, &in, &ds, 1, send)) {
    }
    CHECK(nsent == 3 && !strcmp(sent[2], "DUTINFO;state=done;lines=2"));
    CHECK(strstr(sent[0], ";cfg_attr=0;max_power=0;"));

    printf("test_devinfo: ok\n");
    return 0;
}
