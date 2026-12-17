#pragma once
#include <stdint.h>

enum ev_kind {
    EV_SENSE,   /* closer node A edge (SENSE1) */
    EV_MOTION,  /* mouse sensor MOTION line edge (jig) */
    EV_ACT,     /* closer command edge */
    EV_SOL,     /* solenoid gate command edge (sensor jig) */
    EV_SOLSENSE, /* solenoid drain (SW) edge: level 0 = SW low = drive started */
};

struct event {
    uint64_t t;
    uint8_t kind;
    uint8_t ch;
    uint8_t level; /* pin level after the edge, or on/off */
    uint8_t len;
    uint8_t data[8];
};

void ev_push(const struct event *e); /* ISR-safe */
int ev_pop(struct event *e);
int ev_peek(struct event *e); /* oldest event without removing it */
uint32_t ev_drops(void);
