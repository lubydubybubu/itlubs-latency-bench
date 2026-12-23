/* Reference HID device (CH32V305RBT6, U27): shared constants.
 * Portable: the host tests (test/) include this file unchanged. */
#pragma once
#include <stdint.h>

#define REFDEV_FW_VERSION "0.1.0"
#define REFDEV_BCD_DEVICE 0x0010u /* bcdDevice = 0.1.0 */

/* TIM1 runs from PCLK2 = 144 MHz, prescaler 1: one tick = 6.94 ns. All
 * internal timestamps are TIM1 ticks extended to 64 bits (src/tclock.c). */
#define REF_TICKS_PER_US 144u

/* Rate modes. Only fs1k and hs8k are validation claims (README); hs2x and
 * hs3x are experimental until a bus trace shows 2/3 serviced INs per
 * microframe on both controllers. */
enum ref_mode {
    REF_MODE_FS1K = 0, /* full speed, bInterval 1 (1 kHz) */
    REF_MODE_HS8K = 1, /* high speed, bInterval 1 (8 kHz) */
    REF_MODE_HS2X = 2, /* EXPERIMENTAL: HS high-bandwidth, 2 transactions / microframe */
    REF_MODE_HS3X = 3, /* EXPERIMENTAL: HS high-bandwidth, 3 transactions / microframe */
    REF_MODE_COUNT
};

/* Power-on mode (RAM only, nothing is stored in flash). hs8k because the
 * board exists to validate the H743's high-speed DUT path; `MODE fs1k` on
 * the console or the vendor request switches. */
#define REF_MODE_DEFAULT REF_MODE_HS8K

const char *ref_mode_name(uint8_t mode);
/* "fs1k" | "hs8k" | "hs2x" | "hs3x" (case-insensitive) or "0".."3"; -1 = unknown */
int ref_mode_parse(const char *s);
static inline int ref_mode_is_hs(uint8_t mode) { return mode != REF_MODE_FS1K; }
static inline int ref_mode_is_experimental(uint8_t mode) { return mode == REF_MODE_HS2X || mode == REF_MODE_HS3X; }

/* Vendor control requests on EP0 (bmRequestType 0x40 OUT / 0xC0 IN,
 * recipient device). OUT requests carry no data stage (wLength 0). */
#define REF_VREQ_SET_MODE 0x01     /* OUT  wValue = mode; re-enumerates (soft disconnect) */
#define REF_VREQ_GET_ENUMLOG 0x02  /* IN   wValue = first entry; 16 bytes per entry (setuplog.h) */
#define REF_VREQ_CLEAR_ENUMLOG 0x03 /* OUT */
#define REF_VREQ_SET_DELAY 0x04    /* OUT  added delay in us = wValue | wIndex << 16 (<= REF_DELAY_MAX_US) */
#define REF_VREQ_SET_CHEAT 0x05    /* OUT  wValue = penalty us (0 = off), wIndex = tolerance us (0 = keep) */
#define REF_VREQ_GET_STATUS 0x06   /* IN   struct ref_status_wire (engine.h) */

#define REF_DELAY_MAX_US 100000u   /* added delay limit: 100 ms */
#define REF_CHEAT_MAX_US 100000u
