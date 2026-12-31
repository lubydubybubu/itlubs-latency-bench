/* Slide-start onset. No HAL: see slide.h. */
#include "slide.h"

#include <string.h>

void slide_line_init(struct slide_line *l, int level, uint64_t t)
{
    l->known = 1;
    l->level = (uint8_t)(level != 0);
    l->t_edge = t;
}

void slide_line_edge(struct slide_line *l, uint64_t t, int level, int ovr)
{
    (void)ovr; /* the level is resynced from the pin and t is the latest edge either way */
    if (l->known && t < l->t_edge) return;
    slide_line_init(l, level, t);
}

static void home_from(struct slide *s, int known, int level, uint64_t t_edge)
{
    s->home = known && !level && t_edge <= s->t_open && s->t_open - t_edge >= s->home_t;
}

void slide_open(struct slide *s, uint64_t t_open, uint64_t ticks_per_us, const struct slide_line *l)
{
    memset(s, 0, sizeof(*s));
    s->open = 1;
    s->t_open = t_open;
    s->hold = (uint64_t)SLIDE_HOLD_US * ticks_per_us;
    s->rearm = (uint64_t)SLIDE_REARM_US * ticks_per_us;
    s->home_t = (uint64_t)SLIDE_HOME_US * ticks_per_us;
    s->depart = (uint64_t)SLIDE_DEPART_US * ticks_per_us;
    s->t_pre = l->known ? l->t_edge : 0;
    home_from(s, l->known, l->level, s->t_pre);
}

void slide_edge(struct slide *s, uint64_t t, int level, int ovr)
{
    if (!s->open) return;
    if (t < s->t_open) {
        /* an edge before the window handed in late: it is the newest evidence about home */
        if (t >= s->t_pre) {
            s->t_pre = t;
            home_from(s, !ovr, level, t);
        }
        return;
    }
    if (s->departed) return; /* the slide left the stop: the return and its chatter do not count */
    s->edges = 1;
    if (ovr) s->ambig = 1; /* edges were missed: the burst cannot be reconstructed */
    if (level) {
        if (s->hi) {
            s->ambig = 1; /* a repeated opening edge: the closing edge between was lost */
            return;
        }
        if (!s->cand || t - s->t_lo >= s->rearm) {
            /* a new burst; the previous one ended in a sustained closure before departing */
            if (s->cand && s->burst_long) s->ambig = 1;
            s->t_cand = t;
            s->cand = 1;
            s->burst_long = 0;
        }
        s->hi = 1;
        s->t_hi = t;
    } else {
        if (!s->hi) {
            s->ambig = 1; /* closing with no opening edge before it: an opening edge was lost */
            return;
        }
        uint64_t len = t - s->t_hi;
        if (len >= s->depart) s->departed = 1;
        if (len >= s->hold) s->burst_long = 1;
        s->hi = 0;
        s->t_lo = t;
    }
}

int slide_onset(const struct slide *s, uint64_t now, uint64_t *t)
{
    if (!s->open || !s->edges) return SLIDE_NONE;
    if (!s->home || s->ambig || !s->cand) return SLIDE_AMBIGUOUS;
    int ok = s->departed || (s->hi && now >= s->t_hi && now - s->t_hi >= s->hold);
    if (!ok) {
        /* closed now and never departed: spikes only (none) or a transient (ambiguous); open but
         * too fresh to tell from a spike: ambiguous */
        if (!s->hi && !s->burst_long && now >= s->t_lo && now - s->t_lo >= s->rearm) return SLIDE_NONE;
        return SLIDE_AMBIGUOUS;
    }
    *t = s->t_cand;
    return SLIDE_CONTACT;
}

int slide_capture(struct slide_cap *c, uint32_t sr0, const struct slide_cap_io *io, uint32_t *ccr, uint8_t *level)
{
    *ccr = io->read_ccr(); /* clears CC2IF; CC2OF may be set until here */
    uint32_t sr1 = io->read_sr();
    int of = ((sr0 | sr1) & SLIDE_SR_CC2OF) != 0;
    int ovr = of || c->carry;
    c->carry = 0;
    if (of) {
        io->clear_of();
        if (io->read_sr() & SLIDE_SR_CC2IF) c->carry = 1;
    }
    int pin = io->read_pin() != 0;
    uint8_t lvl = (uint8_t)!c->level;
    if (ovr || (lvl != pin && !(io->read_sr() & SLIDE_SR_CC2IF))) {
        ovr = 1;
        lvl = (uint8_t)pin;
    }
    c->level = lvl;
    *level = lvl;
    return ovr;
}
