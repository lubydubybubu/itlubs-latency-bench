/* Device logic between the stimulus capture and the USB endpoints, free of
 * hardware so the host tests drive it with a simulated controller.
 *
 * Flow (src/main.c is the hardware glue):
 *  1. TIM1_CH1 captures an edge; the ISR calls ref_edge() with the captured
 *     64-bit tick time and the level. The engine counts it, runs the cheat
 *     detector on presses and schedules the edge for release at
 *     edge + delay (+ cheat penalty).
 *  2. ref_release_due() moves due edges to the released queue (immediately
 *     when the delay is 0, else from the TIM1_CH2 compare interrupt).
 *  3. For each endpoint, ref_ep_build() builds the next report: the next
 *     released edge (state change, REF_VF_NEW_EDGE) if any, else in stream
 *     mode a plain report with a new seq, else (event mode) an unchanged
 *     report when the HID idle duration (SET_IDLE) has run out, else
 *     nothing (endpoint NAKs). The timing fields are left zero: the
 *     hardware writes TX_LEN, then ref_ep_stamp() takes the arm time and
 *     patches t_arm_us / edge_to_arm_ticks, then the ACK response is
 *     written (the hand-off). So "arm" is the moment the finished buffer is
 *     handed to the controller, not the moment its construction started.
 *     An armed report without an edge may be replaced when an edge arrives:
 *     ref_ep_unarm() takes it back (its seq is reused). An armed edge report
 *     is never replaced: later edges wait for its completion, so the host
 *     sees every press and release. A change of protocol (SET_PROTOCOL)
 *     re-renders the armed report in the new format (ref_ep_rebuild(), same
 *     seq, same edge) and stamps it again.
 *  4. On transfer complete the ISR calls ref_ep_acked(): an edge report's
 *     edge -> completion-ISR time goes into the next report's
 *     prev_edge_to_ack field.
 *
 * Concurrency: every entry point runs inside the TIM1 / USBHS ISRs, which
 * share one priority and never nest, or in the main loop with interrupts
 * off. */
#pragma once
#include <stdint.h>

#include "cheat.h"
#include "refdev.h"
#include "report.h"

#define REF_EVQ 16u      /* pending and released edge queues (power of two) */
#define REF_EDGEREC 16u  /* per-edge records for the console (power of two) */
#define REF_NEP 2u       /* 0 = mouse (EP1), 1 = keyboard (EP2) */

struct ref_cfg {
    uint8_t mode;          /* enum ref_mode */
    uint8_t stream;        /* 1: every IN gets a new report (seq + 1); 0: NAK unless an edge is pending */
    uint8_t motion;        /* stream mode: mouse X alternates +motion / -motion (0 = still) */
    uint32_t delay_us;     /* added delay, 0..REF_DELAY_MAX_US */
    uint32_t cheat_penalty_us; /* 0 = cheat mode off */
    uint32_t cheat_tol_us;
    uint8_t cheat_k;
};

struct ref_ev {
    uint64_t edge_t, release_t;
    uint16_t edge_seq;
    uint16_t delay_us;
    uint8_t pressed, flags; /* REF_VF_CHEAT / REF_VF_LATE */
};

struct ref_ep {
    uint16_t seq;          /* seq of the last report built */
    uint8_t armed;         /* a report sits in the controller buffer */
    uint8_t armed_edge;    /* ... and it carries an edge not yet acknowledged */
    uint8_t pressed;       /* state shown in reports */
    uint8_t boot;          /* boot protocol selected by the host */
    int8_t motion_sign;
    uint8_t rd;            /* next released event to deliver */
    uint8_t edge_valid;    /* armed_edge_t / _seq hold an edge (edge_seq 0 is a real edge after 65535) */
    uint64_t armed_edge_t, armed_t; /* armed_edge_t / _seq: the latest edge built into a report (kept after the ack) */
    uint16_t armed_edge_seq;
    int16_t armed_dx;      /* mouse X of the armed report */
    struct ref_vendor av;  /* vendor field of the armed report (rebuilt in the other protocol from it) */
    uint32_t prev_edge_to_ack;
    uint32_t idle_ticks;   /* HID idle duration (SET_IDLE), 0 = indefinite */
    uint64_t last_t;       /* last completed report (or configuration): start of the idle period */
    uint32_t reports, edge_reports, replaced, ev_lost, idle_reports, rebuilt;
};

/* One stimulus edge as the console prints it (EDGE line). */
struct ref_edgerec {
    uint16_t edge_seq;
    uint8_t pressed, flags;
    uint8_t done;          /* bit i: endpoint i acknowledged the report */
    uint8_t valid;
    uint16_t delay_us;
    uint64_t edge_t;
    uint32_t arm[REF_NEP], ack[REF_NEP]; /* ticks after the edge, 0xFFFFFFFF = not yet */
};

struct ref_engine {
    struct ref_cfg cfg;
    uint8_t hs;            /* bus speed actually negotiated */
    uint8_t level_pressed; /* last stimulus level */
    uint16_t edge_seq;
    struct ref_ev pend[REF_EVQ];
    uint8_t pend_rd, pend_wr;
    struct ref_ev rel[REF_EVQ];
    uint8_t rel_wr;
    uint64_t last_release_t;
    struct ref_cheat cheat;
    uint8_t cheat_fast;    /* decision of the last press (used by its release) */
    struct ref_ep ep[REF_NEP];
    struct ref_edgerec rec[REF_EDGEREC];
    uint16_t rec_rd, rec_wr;
    uint32_t edges, presses, glitches, pend_overflow, late;
    uint16_t report_len[REF_NEP];
};

void ref_init(struct ref_engine *e, const struct ref_cfg *cfg);
/* Apply cfg changes that need no re-enumeration (delay, cheat, stream, motion). */
void ref_set_cfg(struct ref_engine *e, const struct ref_cfg *cfg);
/* Bus reset / new configuration at `now`: endpoints idle, nothing armed,
 * released edges not yet delivered are dropped (pending delayed edges are
 * kept), the report state follows the current stimulus level, report
 * protocol, idle indefinite. */
void ref_bus_reset(struct ref_engine *e, uint8_t hs, const uint16_t report_len[REF_NEP], uint64_t now);
/* A captured edge. pressed = REF_STIM low after the edge. flags: REF_VF_LATE. */
void ref_edge(struct ref_engine *e, uint64_t edge_t, uint8_t pressed, uint8_t flags);
/* Release due edges (release_t <= now). Returns how many; *next = next release time (UINT64_MAX = none). */
uint8_t ref_release_due(struct ref_engine *e, uint64_t now, uint64_t *next);
/* The endpoint has a released edge waiting for it. */
int ref_ep_has_event(const struct ref_engine *e, uint8_t i);
/* The endpoint should be (re)armed now from outside its completion ISR:
 * an edge is waiting and the armed report (if any) may be replaced, or the
 * endpoint is idle (nothing armed, NAKing) while stream mode wants a report
 * on every IN (e.g. right after `TX STREAM` from event mode). */
static inline int ref_ep_wants_kick(const struct ref_engine *e, uint8_t i)
{
    if (ref_ep_has_event(e, i)) return !e->ep[i].armed_edge;
    return !e->ep[i].armed && e->cfg.stream;
}
/* Take back an armed report that was not sent (before replacing it). */
void ref_ep_unarm(struct ref_engine *e, uint8_t i);
/* Build the next report into buf (>= REF_REPORT_MAX bytes); `now` only
 * decides whether the idle duration ran out. The timing fields stay zero
 * until ref_ep_stamp(). Returns its length, 0 = nothing to send (leave the
 * endpoint NAK). */
uint16_t ref_ep_build(struct ref_engine *e, uint8_t i, uint64_t now, uint8_t *buf);
/* The built report is handed to the controller at t_arm: write t_arm_us and
 * edge_to_arm_ticks into buf (report protocol only) and the console record. */
void ref_ep_stamp(struct ref_engine *e, uint8_t i, uint8_t *buf, uint64_t t_arm);
/* Protocol of interface i (SET_PROTOCOL): 1 = boot. Returns 1 when an armed
 * report is in the old format and must be rebuilt (ref_ep_rebuild). */
int ref_ep_set_boot(struct ref_engine *e, uint8_t i, uint8_t boot);
/* Re-render the armed report in the current protocol (same seq, same edge,
 * same state); stamp it again before handing it over. Returns its length,
 * 0 = nothing armed. */
uint16_t ref_ep_rebuild(struct ref_engine *e, uint8_t i, uint8_t *buf);
/* HID SET_IDLE: duration in 4 ms units, 0 = indefinite (report on change only). */
void ref_ep_set_idle(struct ref_engine *e, uint8_t i, uint8_t rate4ms);
/* Event mode: the idle duration ran out and nothing is armed, so the
 * unchanged report must be armed (HID 1.11 7.2.4). Stream mode reports on
 * every IN and never needs it. */
int ref_ep_idle_due(const struct ref_engine *e, uint8_t i, uint64_t now);
/* The armed report went out (transfer complete) at `now`. */
void ref_ep_acked(struct ref_engine *e, uint8_t i, uint64_t now);
/* Pop the oldest edge record if complete (both endpoints acknowledged) or
 * older than max_age ticks. Returns 1 and fills *out. */
int ref_edgerec_pop(struct ref_engine *e, uint64_t now, uint64_t max_age, struct ref_edgerec *out);

/* Answer of REF_VREQ_GET_STATUS (little endian, 32 bytes). */
#define REF_STATUS_WIRE 32u
void ref_status_pack(const struct ref_engine *e, uint8_t configured, uint8_t *out);
