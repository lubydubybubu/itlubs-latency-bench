/* Slide-start onset of the sensor jig (FW 0.11.8, board v1.1 J21 -> PA1 TIM2_CH2). Pure C, no
 * HAL: the host test (test/test_slide.c) links slide.c unchanged.
 *
 * The jig closes a contact while the slide rests on its home stop (hardware/sensor-jig/README.md
 * 1.3): J21 SIG is pulled up on the board, so SLIDE is low at rest and goes high at the first
 * micrometres of travel. TIM2 captures both edges (the same timer as MOTION and the DUT report
 * stamps). The level after each edge comes from the capture sequence itself (timebase.c: levels
 * alternate from a known start; an overcapture (CC2OF) or a level that disagrees with the pin
 * marks the edge ovr = 1 and resyncs), never from a later pin read alone.
 *
 * Only measured evidence makes an onset:
 *   - HOME: the line must have been closed (low) for SLIDE_HOME_US before the window opened (the
 *     solenoid gate command). A contact open at the command, one that changed state less than
 *     SLIDE_HOME_US before it, or one whose state is unknown is not at home: any edge in the
 *     window then makes the sample ambiguous.
 *   - BURST: the first opening edge of a burst is the candidate onset. Contact bounce (re-closed
 *     for less than SLIDE_REARM_US, then open again) keeps that FIRST edge.
 *   - A burst that ends in a sustained closure (SLIDE_REARM_US or more) before the slide departed
 *     was not the departure. If it was only a spike (every open period shorter than SLIDE_HOLD_US,
 *     e.g. solenoid switching noise) it is discarded and the next opening starts over. If it was
 *     open for SLIDE_HOLD_US or more (a transient lift-off that came back to the stop), the onset
 *     cannot be told apart from it: ambiguous.
 *   - DEPARTED: once the line has stayed open for SLIDE_DEPART_US in one piece the slide has left
 *     the stop and the candidate is final (the stroke keeps the contact open for milliseconds; the
 *     slide coming back at the end of the pulse and bouncing on the stop changes nothing).
 *   - At evaluation (the matched report, or now on a timeout) an undeparted burst counts only if
 *     the line is open right now and has been for SLIDE_HOLD_US; a closed or freshly opened line
 *     with a candidate is ambiguous.
 *   - Missed edges make the sample ambiguous: an overcapture, a repeated opening edge (a closing
 *     edge was lost: a repeated high is never taken as continuous) or a closing edge with no
 *     opening edge before it.
 * Result: SLIDE_CONTACT (onset in *t), SLIDE_NONE (no edge in the window: J21 not wired, slide did
 * not move; or spikes only) or SLIDE_AMBIGUOUS (contact data unreliable: e2e is not reported for
 * the sample, the MOTION-based result is unaffected). */
#pragma once
#include <stdint.h>

#define SLIDE_HOLD_US 50u     /* an open period this long is not a noise spike */
#define SLIDE_REARM_US 500u   /* closed this long after an opening = the burst ended */
#define SLIDE_HOME_US 2000u   /* closed this long before the command = at home */
#define SLIDE_DEPART_US 1000u /* open this long in one piece = the slide left the stop */

enum { SLIDE_AMBIGUOUS = -1, SLIDE_NONE = 0, SLIDE_CONTACT = 1 };

/* the line between windows (every SLIDE edge, run or not) */
struct slide_line {
    uint8_t known, level;
    uint64_t t_edge; /* time of the last edge (or of the boot read) */
};

void slide_line_init(struct slide_line *l, int level, uint64_t t); /* boot: pin read at t */
void slide_line_edge(struct slide_line *l, uint64_t t, int level, int ovr);

struct slide {
    uint8_t open, home, edges, ambig, cand, hi, burst_long, departed;
    uint64_t t_open, t_pre; /* window start; newest edge before it */
    uint64_t t_cand, t_hi, t_lo;
    uint64_t hold, rearm, home_t, depart; /* in timer ticks */
};

void slide_open(struct slide *s, uint64_t t_open, uint64_t ticks_per_us, const struct slide_line *l);
/* level 1 = contact open (slide moved); ovr = edges were missed before this one */
void slide_edge(struct slide *s, uint64_t t, int level, int ovr);
/* SLIDE_CONTACT and *t = the onset, SLIDE_NONE, or SLIDE_AMBIGUOUS, as of now */
int slide_onset(const struct slide *s, uint64_t now, uint64_t *t);

/* ---- capture of one SLIDE edge (timebase.c TIM2 CC2 interrupt), register access through io so the
 * host test can make the timer change between two reads.
 * Order: read CCR2 (clears CC2IF), then read SR again. CC2OF set in the ISR's SR snapshot OR in that
 * second read = an overcapture (at least one edge lost; CCR2 holds the latest): ambiguous, and the
 * flag is cleared (rc_w0 write of CC2OF only). If a newer capture is already pending after the
 * clear, an overcapture that happened between the second read and the clear would be erased with
 * the flag, so the next edge is ambiguous too (carry). The level is the previous one toggled
 * (both-edge capture alternates); it resyncs to the pin when ambiguous, or when the toggled level
 * disagrees with the pin while no newer capture is pending (an edge went missing without CC2OF). */
#define SLIDE_SR_CC2IF (1u << 2)  /* TIMx_SR bit positions (RM0433), checked against the HAL in timebase.c */
#define SLIDE_SR_CC2OF (1u << 10)
struct slide_cap_io {
    uint32_t (*read_ccr)(void); /* CCR2 */
    uint32_t (*read_sr)(void);
    void (*clear_of)(void);     /* SR = ~CC2OF */
    int (*read_pin)(void);      /* 1 = high (contact open) */
};
struct slide_cap {
    uint8_t level, carry;
};
/* sr0 = SR as the ISR read it; -> 1 when the edge is ambiguous; *ccr, *level for the event */
int slide_capture(struct slide_cap *c, uint32_t sr0, const struct slide_cap_io *io, uint32_t *ccr, uint8_t *level);
