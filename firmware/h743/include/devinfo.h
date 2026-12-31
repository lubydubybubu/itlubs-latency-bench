/* DUT information lines (0.11.9, DUTINFO; pure C, host-tested in test_devinfo).
 *
 * What the board already knows about the DUT after enumeration, sent to the
 * page once so it can fill its device fields (vendor/product, firmware
 * revision bcdDevice, declared polling, speed) and keep the raw descriptors
 * with the results. Everything comes from usbh_desc(): copies of what the
 * enumeration itself read. Nothing is requested from the device for it, so
 * the DUT sees exactly the Windows-like sequence of ENUMERATION.md (the
 * manufacturer string is not read: Windows does not read it either).
 *
 * Lines, in order (hex = lower-case bytes, no separators):
 *   DUTDESC;vid=;pid=;bcd_usb=;bcd_dev=;class=;subclass=;protocol=;mps0=;ncfg=;i_mfr=;i_product=;i_serial=;
 *           speed=<high|full|low>;cfg_attr=;max_power=;cfg_total=;langid=;product=<hex|none>;serial=<hex|none>
 *       product is "none" too when it would repeat the serial number (same string index or same text);
 *       16-bit values as 4 hex digits (bcd_dev 0x0123 -> 0123), indexes and bytes as decimal; product /
 *       serial = UTF-16LE payload of the string descriptor ("none" = not read or failed); max_power =
 *       bMaxPower as in the descriptor (2 mA units at low/full/high speed)
 *   DUTRAW;kind=dev;len=18;off=0;hex=<36 hex>
 *   DUTRAW;kind=cfg;len=<bytes kept>;total=<wTotalLength>;off=<n>;hex=<up to 2 x DEVINFO_CHUNK>
 *   DUTRAW;kind=rdesc;if=<bInterfaceNumber>;len=<bytes received>;adv=<wDescriptorLength>;off=<n>;hex=...
 *       (one interface after the other, DEVINFO_CHUNK bytes per line)
 *   DUTINFO;state=done;lines=<lines before this one>
 *
 * Scheduling (main.c): armed when the DUT becomes configured and by the
 * DUTINFO command; one line per main-loop pass and only while the CDC is free
 * and no run, POLLRATE or MCAP is active (a measurement started meanwhile
 * holds the rest until it ends). A detach disarms it. */
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "usbh.h"

#define DEVINFO_CHUNK 128u /* descriptor bytes per DUTRAW line (256 hex characters) */

struct devinfo {
    uint8_t armed;
    uint16_t next; /* index of the next line */
};

void devinfo_arm(struct devinfo *d);
void devinfo_disarm(struct devinfo *d);
/* format line k into buf; returns 1 if there is a line k, 0 past the end.
 * buf must hold DEVINFO_LINE_MAX + 1 bytes (fits out(): CTL_LINE_MAX). */
#define DEVINFO_LINE_MAX 760u
int devinfo_line(const struct usbh_info *in, const struct usbh_desc *ds, unsigned k, char *buf, size_t size);
/* one step: if armed and allowed (CDC free, nothing measuring), write the
 * next line with send(); returns 1 if a line was sent */
int devinfo_poll(struct devinfo *d, const struct usbh_info *in, const struct usbh_desc *ds, int allowed,
                 void (*send)(const char *line));
