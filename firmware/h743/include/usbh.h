/* DUT host capture on OTG_HS + ULPI (USB3300 wired straight to the USB-A DUT port).
 *
 * The board is the USB host of the mouse/keyboard under test: it enumerates
 * the device (no hub), polls every HID interrupt IN endpoint at the rate a PC
 * would (bInterval) and timestamps each report with TIM2 in the OTG_HS
 * interrupt. See hardware/README.md (DUT 호스트 캡처) for the timing budget. */
#pragma once
#include <stdint.h>

#include "hidparse.h"

enum usbh_state {
    USBH_OFF = 0,     /* HS port in device (HS HID) mode */
    USBH_IDLE,        /* host running, nothing attached */
    USBH_ENUM,        /* attached, enumerating */
    USBH_RUN,         /* configured, HID endpoints polled */
    USBH_ERROR,       /* enumeration failed (see err) */
};

struct usbh_ifc {
    struct hid_iface d;
    struct hid_layout layout;
    uint8_t boot;          /* boot protocol in use (report descriptor not usable) */
    uint8_t polled;        /* has buttons, X/Y or keys and is usable: a channel polls it */
    const char *unusable;  /* not used, why (e.g. "set_protocol": boot refused, no usable descriptor) */
    uint32_t period_us;    /* service interval from bInterval (hid_poll_period_us) */
    uint8_t hb;            /* transactions per service interval in use: 1, or mult+1 (HS high-bandwidth) */
    uint8_t hb_unsupported; /* mult > 0 but one transaction is used (USBH_HB=0, reserved mult 3, RX FIFO) */
};

struct usbh_info {
    enum usbh_state state;
    enum hid_speed speed;
    uint16_t vid, pid;
    uint8_t nif;
    struct usbh_ifc ifc[HID_MAX_IFACES];
    const char *err;       /* USBH_ERROR: reason */
    uint8_t poll_frame;    /* 1 = poll every (micro)frame instead of bInterval */
};

/* One captured IN report (ring filled by the OTG_HS ISR). */
#define USBH_RPT_MAX 64 /* bytes kept per report; a longer (high-bandwidth) packet is read whole, len says how long */
struct usbh_rpt {
    uint64_t t;      /* TIM2 (64-bit) right after the GRXSTSP pop of the DATA packet (never early) */
    uint8_t ifc;     /* index into usbh_info.ifc */
    uint8_t gap;     /* reports may have been lost right before this one */
    uint16_t len;    /* bytes received (data[] holds the first USBH_RPT_MAX) */
    uint8_t data[USBH_RPT_MAX];
};

void usbh_start(void);       /* start the DUT host (from boot), power the DUT */
void usbh_stop(void);        /* host off, DUT VBUS off */
void usbh_poll(uint64_t now); /* main loop: attach/reset/enumeration state machine, status lines */
void usbh_irq(void);         /* OTG_HS IRQ while in host mode */
int usbh_pop(struct usbh_rpt *r);
int usbh_peek_t(uint64_t *t); /* timestamp of the oldest report, 0 if none */
uint32_t usbh_lost(void);    /* reports lost (ring overflow, transfer errors) */
uint32_t usbh_resync(void);  /* out of step, nothing lost: a DATA packet no request waited for (still
                              * reported on its own), a completion without a DATA packet */
uint32_t usbh_pid_odd(void); /* accepted DATA packets with a DATA2/MDATA PID (not an interrupt PID) */
uint32_t usbh_queue_max(void); /* report ring high-water mark (reports waiting for the main loop) */
void usbh_queue_max_reset(void);
const struct usbh_info *usbh_info(void);
/* report period the host polls for: service interval (bInterval, or one
 * (micro)frame with DUTPOLL FRAME) / transactions per interval, in ns */
uint32_t usbh_period_ns(const struct usbh_ifc *f);
const char *usbh_fmt_us(char *buf, unsigned size, uint32_t ns); /* ns -> "62.5", "125" */
void usbh_set_poll_frame(int on);

/* Enumeration profile (ENUM command, firmware/h743/ENUMERATION.md), used from
 * the next attach on:
 *   USBH_ENUM_WIN (default): the request sequence and timing of a Windows
 *     10/11 PC (64-byte first device descriptor read, second reset at low/full
 *     speed, 255-byte configuration read, MS OS 0xEE / serial / language /
 *     BOS / product strings, no SET_PROTOCOL, report descriptor length + 0x40,
 *     keyboard LED output report, ms gaps); every optional request may STALL
 *   USBH_ENUM_MIN: the minimal sequence of 0.11.3 and earlier (debugging)
 * leds: lock-LED byte the WIN profile sends to keyboards (bit 0 Num, 1 Caps,
 * 2 Scroll). Mode and leds are latched together at attach. Setting it also forgets which VID/PID/bcdDevice were seen
 * (Windows asks for 0xEE only on first sight). */
enum { USBH_ENUM_WIN = 0, USBH_ENUM_MIN = 1 };
void usbh_set_enum(int mode, uint8_t leds);
int usbh_enum_mode(void);
uint8_t usbh_enum_leds(void);
