/* Input reports and the vendor field. Portable.
 *
 * Every report-protocol input report ends with the 24-byte vendor field
 * (usage page 0xFF00, so hosts and the H743 HID parser skip it), little
 * endian:
 *
 *   off size name                  meaning
 *    0   2   seq                   report counter of this interface (+1 per report handed to the controller), mod 2^16
 *    2   2   edge_seq              number of the latest edge this interface has reported (edges are numbered
 *                                  from 1 at power-on, mod 2^16: 0 follows 65535 and is a real edge; a jump
 *                                  > 1 between edge reports = a missed or merged edge)
 *    4   1   flags                 REF_VF_* below
 *    5   1   layout                REF_VF_LAYOUT (= 1)
 *    6   2   delay_us              added delay applied to the edge this report carries (incl. the cheat penalty), else 0
 *    8   4   t_edge_us             device us clock: captured time of that edge (0 only before the first edge)
 *   12   4   t_arm_us              device us clock: hand-off of this report to the controller (stamped after
 *                                  the report is built, just before the ACK response is written)
 *   16   4   edge_to_arm_ticks     TIM1 ticks (144 MHz) from the captured edge to the hand-off; 0 without a new edge
 *   20   4   prev_edge_to_ack_ticks  for the previous edge-carrying report of this interface: ticks from its edge
 *                                  to the completion ISR observing its transfer (after the host's handshake).
 *                                  A report cannot carry its own transmit time, so the next one does.
 *
 * The device us clock is TIM1 ticks / 144, wrapping at 2^32 us (71.6 min).
 * edge_to_arm includes the configured delay and the cheat penalty, and
 * excludes the INT_BUSY hold-off and the wait for the host's IN
 * (README "Timing fields"). Boot-protocol reports carry no vendor field. */
#pragma once
#include <stdint.h>

#define REF_VF_LEN 24u
#define REF_VF_LAYOUT 1u

#define REF_VF_MODE_MASK 0x03u  /* enum ref_mode */
#define REF_VF_HS 0x04u         /* the bus runs at high speed */
#define REF_VF_NEW_EDGE 0x08u   /* this report carries a new edge (the button/key state changed) */
#define REF_VF_PRESSED 0x10u    /* stimulus state in this report: 1 = pressed (REF_STIM low) */
#define REF_VF_CHEAT 0x20u      /* cheat mode on and this edge took the fast path (periodic stimulus) */
#define REF_VF_LATE 0x40u       /* the capture was serviced late (> 227 us) or an edge was lost/merged */
#define REF_VF_EXPERIMENTAL 0x80u /* hs2x / hs3x */

struct ref_vendor {
    uint16_t seq, edge_seq;
    uint8_t flags;
    uint16_t delay_us;
    uint32_t t_edge_us, t_arm_us;
    uint32_t edge_to_arm_ticks, prev_edge_to_ack_ticks;
};

#define REF_VF_OFF_MOUSE 6u /* vendor field offset in the report-protocol reports */
#define REF_VF_OFF_KBD 8u

void ref_vendor_put(uint8_t *p, const struct ref_vendor *v);
/* only t_arm_us and edge_to_arm_ticks (patched at the hand-off) */
void ref_vendor_put_timing(uint8_t *p, const struct ref_vendor *v);
void ref_vendor_get(const uint8_t *p, struct ref_vendor *v);

/* Report-protocol report lengths (bytes, no report ID). The mouse report
 * of the high-bandwidth modes is padded with constant bytes to the full
 * wMaxPacketSize so the host is offered the next transaction (a short
 * packet ends the microframe's service). */
#define REF_MOUSE_LEN (6u + REF_VF_LEN)   /* buttons, X16, Y16, wheel, vendor = 30 */
#define REF_KBD_LEN (8u + REF_VF_LEN)     /* modifier, reserved, 6 keys, vendor = 32 */
#define REF_HS2X_MPS 516u /* legal for 2 transactions: 513..1024 (USB 2.0 5.9.1, table 9-14) */
#define REF_HS3X_MPS 684u /* legal for 3 transactions: 683..1024 */
#define REF_REPORT_MAX REF_HS3X_MPS
#define REF_KEY_USAGE 0x04u /* keyboard 'A' */

/* Mouse: byte 0 bit 0 = button 1; X, Y int16; wheel int8; vendor; zero
 * padding to `len`. Boot protocol: buttons, X8, Y8 (3 bytes, no vendor).
 * Returns the bytes written. */
uint16_t ref_report_mouse(uint8_t *buf, uint16_t len, int boot, int pressed, int16_t dx, const struct ref_vendor *v);
/* Keyboard: modifier, reserved, key 'A' in slot 0 when pressed, vendor.
 * Boot protocol: the first 8 bytes only. */
uint16_t ref_report_kbd(uint8_t *buf, int boot, int pressed, const struct ref_vendor *v);
