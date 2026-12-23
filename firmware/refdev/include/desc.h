/* USB descriptors for each rate mode. Portable (the host test parses them
 * with the H743's own HID parser, firmware/h743/src/hidparse.c).
 *
 * One configuration, two HID boot interfaces, one interrupt IN endpoint
 * each:  IF0 mouse  -> EP 0x81,  IF1 keyboard -> EP 0x82.
 * VID 0x1209 / PID 0x0001 is the pid.codes test PID ("for testing only",
 * never shipped): this device never leaves the bench. */
#pragma once
#include <stdint.h>

#define REF_VID 0x1209u
#define REF_PID 0x0001u
#define REF_IF_MOUSE 0u
#define REF_IF_KBD 1u
#define REF_EP_MOUSE 0x81u
#define REF_EP_KBD 0x82u
#define REF_EP0_MPS 64u
#define REF_CFG_LEN 59u
#define REF_STR_MANUFACTURER 1u
#define REF_STR_PRODUCT 2u
#define REF_STR_SERIAL 3u

/* Everything that depends on the bus speed. The high-bandwidth modes
 * (hs2x / hs3x) exist only at high speed: behind a full-speed hub the same
 * device falls back to the plain full-speed personality (32-byte packets,
 * 30-byte mouse report, no multiplier bits), USB 2.0 5.7.3 / 9.6.2. */
struct ref_desc_speed {
    uint8_t cfg[REF_CFG_LEN];
    uint8_t rdesc_mouse[96];
    uint16_t rdesc_len[2]; /* [REF_IF_MOUSE], [REF_IF_KBD] */
    uint16_t report_len[2];/* report-protocol input report bytes */
    uint16_t mps_field[2]; /* wMaxPacketSize as in the descriptor (bits 12..11 = extra transactions) */
    uint16_t mps_bytes[2]; /* bits 10..0 */
};

struct ref_desc_set {
    uint8_t mode;
    uint8_t dual;          /* high-speed capable (hs* modes): qualifier and other-speed configuration served;
                            * fs1k forces the controller to full speed and stalls both (USB 2.0 9.6.2) */
    uint8_t dev[18];
    uint8_t qual[10];      /* device qualifier (dual only) */
    uint8_t rdesc_kbd[96];
    struct ref_desc_speed sp[2]; /* [0] full speed, [1] high speed (fs1k: both full speed) */
};

void ref_desc_build(uint8_t mode, struct ref_desc_set *s);
/* The descriptors in effect at the negotiated speed (hs = 1: high speed). */
const struct ref_desc_speed *ref_desc_at(const struct ref_desc_set *s, uint8_t hs);
const uint8_t *ref_desc_rdesc(const struct ref_desc_set *s, uint8_t hs, uint8_t iface);
/* HID descriptor (9 bytes) of an interface inside the configuration */
const uint8_t *ref_desc_hid(const struct ref_desc_set *s, uint8_t hs, uint8_t iface);
/* Other-speed configuration (type 7) as seen from speed hs: the other
 * speed's configuration with bDescriptorType 7. Returns 0 (STALL) when the
 * device is not dual speed. */
uint16_t ref_desc_other_speed(const struct ref_desc_set *s, uint8_t hs, uint8_t *out);

/* String descriptor `index` (0 = language IDs) into out (UTF-16LE), serial
 * from the caller (chip UID as hex). Returns its length, 0 = no such string. */
uint16_t ref_desc_string(uint8_t index, const char *serial, uint8_t *out, uint16_t cap);
