/* Enumeration log: the SETUP packets the device received, with bus resets
 * and connects as markers, in a bounded buffer that keeps the FIRST
 * REF_SETUPLOG_N entries since it was last cleared (an enumeration is ~20
 * entries; later traffic must not push it out). Cleared when the loop
 * cable's VBUS appears (new session) and by `ENUMLOG CLEAR` / vendor
 * request 0x03. Portable. */
#pragma once
#include <stdint.h>

#define REF_SETUPLOG_N 64u
#define REF_SETUPLOG_WIRE 16u /* bytes per entry in the vendor request answer */

enum ref_log_kind {
    REF_LOG_SETUP = 1,   /* pkt = the 8 SETUP bytes */
    REF_LOG_RESET = 2,   /* bus reset seen; speed = speed after it */
    REF_LOG_CONNECT = 3, /* pull-up enabled (VBUS present) */
    REF_LOG_SUSPEND = 4,
};

enum ref_log_speed { REF_SPEED_FS = 0, REF_SPEED_HS = 1, REF_SPEED_LS = 2, REF_SPEED_UNKNOWN = 3 };

struct ref_setup_ent {
    uint32_t t_us;  /* device us clock */
    uint8_t kind, speed;
    uint8_t pkt[8];
};

struct ref_setuplog {
    struct ref_setup_ent e[REF_SETUPLOG_N];
    uint16_t n;        /* entries stored */
    uint16_t dropped;  /* entries that did not fit */
};

void ref_setuplog_clear(struct ref_setuplog *l);
void ref_setuplog_add(struct ref_setuplog *l, uint8_t kind, uint8_t speed, uint32_t t_us, const uint8_t *pkt);
/* Wire format, 16 bytes per entry from `first`: t_us u32 LE, kind u8,
 * speed u8, total entries u8 (min(n,255)), dropped u8 (min(dropped,255)),
 * pkt[8]. Returns bytes written (whole entries that fit in cap). */
uint16_t ref_setuplog_pack(const struct ref_setuplog *l, uint16_t first, uint8_t *buf, uint16_t cap);
/* Human-readable name of a SETUP packet, e.g. "GET_DESCRIPTOR(Device) len=64". */
void ref_setup_describe(const uint8_t *pkt, char *out, uint16_t cap);
