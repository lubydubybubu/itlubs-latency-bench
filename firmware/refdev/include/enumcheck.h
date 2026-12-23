/* Compare the enumeration log with the request sequences of the H743's
 * `ENUM WIN` and `ENUM MIN` profiles (firmware/h743/ENUMERATION.md), as
 * they apply to this device: bcdUSB 2.00 (no BOS), iSerialNumber and
 * iProduct present, two boot HID interfaces (mouse IF0, keyboard IF1 with a
 * Num/Caps/Scroll LED output report and no interrupt OUT endpoint).
 *
 * WIN:  GET_DESCRIPTOR(Device) 64, [second reset at FS only], SET_ADDRESS,
 *       Device 18, Configuration 255, [String 0xEE 0x12: first sight of this
 *       VID/PID/rev only], String iSerial 0x0409 0xFF, String 0 0xFF,
 *       String iProduct 0x0409 0xFF, SET_CONFIGURATION 1, then per
 *       interface SET_IDLE(0), GET_DESCRIPTOR(Report) wDescriptorLength + 0x40,
 *       and for the keyboard SET_REPORT(Output, 1 byte); >= 1 ms between
 *       requests.
 * MIN:  Device 8, SET_ADDRESS, Device 18, Configuration 9, Configuration
 *       wTotalLength, SET_CONFIGURATION 1, per interface SET_IDLE(0),
 *       SET_PROTOCOL(report), GET_DESCRIPTOR(Report) wDescriptorLength.
 * Portable. */
#pragma once
#include <stdint.h>

#include "desc.h"
#include "setuplog.h"

enum ref_enum_profile { REF_ENUM_NONE = 0, REF_ENUM_WIN = 1, REF_ENUM_MIN = 2 };

struct ref_enumcheck {
    uint8_t profile;      /* best match */
    uint8_t complete;     /* every expected request seen, in order */
    uint8_t ee;           /* WIN: the 0xEE request was present */
    uint8_t speed;        /* enum ref_log_speed at the last SETUP (the speed is settled after the reset's chirp) */
    uint16_t setups;      /* SETUP entries analysed (after the last CONNECT) */
    uint16_t matched;     /* expected requests matched in order */
    uint16_t expected;
    int16_t first_diff;   /* index (in the analysed SETUPs) of the first mismatch, -1 = none */
    uint8_t got[8], want[8]; /* the mismatching packets (when first_diff >= 0 and a request was expected) */
    uint8_t resets;       /* bus resets after the last CONNECT */
    uint8_t resets_mid;   /* resets between GET_DESCRIPTOR(Device) and SET_ADDRESS (WIN: 1 at FS, 0 at HS) */
    uint8_t resets_ok;
    uint32_t gap_min_us, gap_max_us; /* between consecutive SETUPs of the matched part */
};

void ref_enumcheck_run(const struct ref_setuplog *l, const struct ref_desc_set *d, struct ref_enumcheck *r);
const char *ref_enum_profile_name(uint8_t p);
