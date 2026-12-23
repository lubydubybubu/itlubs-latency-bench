/* EP0 control requests: standard, HID class and vendor. Portable: decides
 * the answer, src/usbd.c moves the bytes through the USBHS controller.
 *
 * Supported: GET_DESCRIPTOR (device, configuration, string 0..3, device
 * qualifier and other-speed configuration in the dual-speed modes only,
 * HID, report; everything else -> STALL, e.g. string 0xEE and BOS, as most
 * mice do; configuration, HID and report descriptors follow the speed in
 * ref_usbctl.hs), SET_ADDRESS, SET/GET_CONFIGURATION, GET_STATUS,
 * CLEAR/SET_FEATURE(ENDPOINT_HALT), GET/SET_INTERFACE (alt 0), HID
 * SET_IDLE (sent unchanged reports in event mode, engine), GET_IDLE,
 * SET_PROTOCOL (armed report rebuilt in the new format), GET_PROTOCOL, GET_REPORT(Input),
 * SET_REPORT(Output, keyboard LEDs), and the vendor requests of refdev.h. */
#pragma once
#include <stdint.h>

#include "desc.h"
#include "engine.h"
#include "setuplog.h"

#define REF_CTL_BUF 1024u /* largest data stage (GET_ENUMLOG: 64 entries x 16 bytes) */

enum ref_ctl_res {
    REF_CTL_STALL = 0,
    REF_CTL_IN,      /* send buf[0..len) (already clipped to wLength) then status OUT */
    REF_CTL_OUT,     /* receive wLength bytes, then ref_ctl_out_data(), then status IN */
    REF_CTL_STATUS,  /* no data stage: status IN (zero-length) */
};

/* actions for the hardware, in ref_usbctl.act */
#define REF_ACT_SET_ADDRESS 0x01u /* after the status stage: DEV_AD = address */
#define REF_ACT_CONFIGURED 0x02u  /* endpoints on, first reports armed */
#define REF_ACT_UNCONFIGURED 0x04u
#define REF_ACT_HALT 0x08u        /* ep_mask: endpoints to STALL */
#define REF_ACT_UNHALT 0x10u      /* ep_mask: endpoints to clear (DATA0, re-arm) */
#define REF_ACT_MODE 0x20u        /* after the status stage: switch to new_mode (soft disconnect) */
#define REF_ACT_PROTOCOL 0x40u    /* ep_mask: armed report to rebuild in the new protocol before the status stage */

struct ref_usbctl {
    const struct ref_desc_set *d;
    const char *serial;
    struct ref_engine *e;
    struct ref_setuplog *log;
    uint8_t address, config;
    uint8_t idle[2], protocol[2]; /* protocol: 1 = report (default), 0 = boot */
    uint8_t halted;               /* bit i: endpoint i+1 halted */
    uint8_t leds;                 /* last keyboard LED output report */
    uint8_t act, ep_mask, new_mode;
    uint8_t hs;                   /* negotiated speed; the hardware refreshes it before every SETUP */
    uint8_t pkt[8];               /* the SETUP being served */
};

void ref_ctl_init(struct ref_usbctl *c, const struct ref_desc_set *d, const char *serial, struct ref_engine *e,
                  struct ref_setuplog *log);
/* Bus reset: address 0, unconfigured, report protocol. */
void ref_ctl_bus_reset(struct ref_usbctl *c, uint8_t hs);
/* A SETUP packet. buf holds REF_CTL_BUF bytes. Sets c->act. */
uint8_t ref_ctl_setup(struct ref_usbctl *c, const uint8_t pkt[8], uint8_t *buf, uint16_t *len);
/* OUT data stage complete. Returns 0 to STALL the status stage. */
int ref_ctl_out_data(struct ref_usbctl *c, const uint8_t *buf, uint16_t len);
