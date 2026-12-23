#include "engine.h"

#include <string.h>

#include "tclock.h"

#define NOT_YET 0xFFFFFFFFu

static void apply_cheat_cfg(struct ref_engine *e)
{
    ref_cheat_init(&e->cheat, e->cfg.cheat_tol_us ? e->cfg.cheat_tol_us : REF_CHEAT_TOL_DEFAULT_US,
                   e->cfg.cheat_k ? e->cfg.cheat_k : REF_CHEAT_K_DEFAULT);
    e->cheat_fast = 0;
}

void ref_init(struct ref_engine *e, const struct ref_cfg *cfg)
{
    memset(e, 0, sizeof *e);
    e->cfg = *cfg;
    if (e->cfg.delay_us > REF_DELAY_MAX_US) e->cfg.delay_us = REF_DELAY_MAX_US;
    if (e->cfg.cheat_penalty_us > REF_CHEAT_MAX_US) e->cfg.cheat_penalty_us = REF_CHEAT_MAX_US;
    apply_cheat_cfg(e);
    for (uint8_t i = 0; i < REF_NEP; i++) e->ep[i].motion_sign = 1;
    e->report_len[0] = REF_MOUSE_LEN, e->report_len[1] = REF_KBD_LEN;
}

void ref_set_cfg(struct ref_engine *e, const struct ref_cfg *cfg)
{
    uint8_t mode = e->cfg.mode;
    int cheat_changed = cfg->cheat_tol_us != e->cfg.cheat_tol_us || cfg->cheat_k != e->cfg.cheat_k ||
                        cfg->cheat_penalty_us != e->cfg.cheat_penalty_us;
    e->cfg = *cfg;
    e->cfg.mode = mode; /* a mode change goes through re-enumeration (ref_bus_reset) */
    if (e->cfg.delay_us > REF_DELAY_MAX_US) e->cfg.delay_us = REF_DELAY_MAX_US;
    if (e->cfg.cheat_penalty_us > REF_CHEAT_MAX_US) e->cfg.cheat_penalty_us = REF_CHEAT_MAX_US;
    if (cheat_changed) apply_cheat_cfg(e);
}

void ref_bus_reset(struct ref_engine *e, uint8_t hs, const uint16_t report_len[REF_NEP], uint64_t now)
{
    e->hs = hs;
    for (uint8_t i = 0; i < REF_NEP; i++) {
        struct ref_ep *p = &e->ep[i];
        p->armed = p->armed_edge = 0;
        p->boot = 0;
        p->idle_ticks = 0;
        p->last_t = now;
        p->rd = e->rel_wr;            /* edges released while unconfigured are not replayed */
        p->pressed = e->level_pressed; /* first report shows the current stimulus level */
        e->report_len[i] = report_len[i];
    }
}

static struct ref_edgerec *rec_find(struct ref_engine *e, uint16_t edge_seq)
{
    for (uint16_t k = e->rec_rd; k != e->rec_wr; k++) {
        struct ref_edgerec *r = &e->rec[k % REF_EDGEREC];
        if (r->edge_seq == edge_seq) return r;
    }
    return 0;
}

void ref_edge(struct ref_engine *e, uint64_t edge_t, uint8_t pressed, uint8_t flags)
{
    pressed = pressed ? 1 : 0;
    e->edges++;
    if (e->edges > 1 && pressed == e->level_pressed) {
        /* the opposite edge in between was too short to see: count it so the
         * host sees a jump in edge_seq, and mark this edge */
        e->glitches++;
        e->edge_seq++;
        flags |= REF_VF_LATE;
    }
    e->edge_seq++;
    e->level_pressed = pressed;
    if (flags & REF_VF_LATE) e->late++;

    uint32_t delay = e->cfg.delay_us;
    if (pressed) {
        e->presses++;
        int periodic = ref_cheat_press(&e->cheat, edge_t);
        e->cheat_fast = e->cfg.cheat_penalty_us && periodic;
    }
    if (e->cfg.cheat_penalty_us) {
        if (e->cheat_fast) flags |= REF_VF_CHEAT;
        else delay += e->cfg.cheat_penalty_us;
    }
    uint64_t rel = edge_t + tclock_from_us(delay);
    if (rel < e->last_release_t) rel = e->last_release_t; /* never reorder edges */
    e->last_release_t = rel;

    if ((uint8_t)(e->pend_wr - e->pend_rd) >= REF_EVQ) {
        e->pend_overflow++; /* lost; edge_seq already counted it */
        return;
    }
    struct ref_ev *v = &e->pend[e->pend_wr++ % REF_EVQ];
    v->edge_t = edge_t, v->release_t = rel, v->edge_seq = e->edge_seq;
    v->delay_us = delay > 0xFFFFu ? 0xFFFFu : (uint16_t)delay;
    v->pressed = pressed, v->flags = flags;

    if ((uint16_t)(e->rec_wr - e->rec_rd) >= REF_EDGEREC) e->rec_rd++; /* console fell behind: drop the oldest */
    struct ref_edgerec *r = &e->rec[e->rec_wr++ % REF_EDGEREC];
    memset(r, 0, sizeof *r);
    r->valid = 1, r->edge_seq = e->edge_seq, r->pressed = pressed, r->flags = flags, r->delay_us = v->delay_us;
    r->edge_t = edge_t;
    for (uint8_t i = 0; i < REF_NEP; i++) r->arm[i] = r->ack[i] = NOT_YET;
}

uint8_t ref_release_due(struct ref_engine *e, uint64_t now, uint64_t *next)
{
    uint8_t moved = 0;
    while (e->pend_rd != e->pend_wr && e->pend[e->pend_rd % REF_EVQ].release_t <= now) {
        e->rel[e->rel_wr++ % REF_EVQ] = e->pend[e->pend_rd++ % REF_EVQ];
        moved++;
        for (uint8_t i = 0; i < REF_NEP; i++) {
            struct ref_ep *p = &e->ep[i];
            if ((uint8_t)(e->rel_wr - p->rd) > REF_EVQ) { /* this endpoint fell a whole queue behind */
                p->rd = (uint8_t)(e->rel_wr - REF_EVQ);
                p->ev_lost++;
            }
        }
    }
    if (next) *next = e->pend_rd != e->pend_wr ? e->pend[e->pend_rd % REF_EVQ].release_t : UINT64_MAX;
    return moved;
}

int ref_ep_has_event(const struct ref_engine *e, uint8_t i) { return e->ep[i].rd != e->rel_wr; }

void ref_ep_unarm(struct ref_engine *e, uint8_t i)
{
    struct ref_ep *p = &e->ep[i];
    if (!p->armed || p->armed_edge) return;
    p->armed = 0;
    p->seq--;
    p->reports--;
    p->replaced++;
    if (p->armed_dx) p->motion_sign = (int8_t)-p->motion_sign;
}

int ref_ep_idle_due(const struct ref_engine *e, uint8_t i, uint64_t now)
{
    const struct ref_ep *p = &e->ep[i];
    return !e->cfg.stream && p->idle_ticks && !p->armed && now >= p->last_t + p->idle_ticks;
}

void ref_ep_set_idle(struct ref_engine *e, uint8_t i, uint8_t rate4ms)
{
    e->ep[i].idle_ticks = (uint32_t)rate4ms * 4000u * REF_TICKS_PER_US;
}

static uint16_t render(struct ref_engine *e, uint8_t i, uint8_t *buf)
{
    const struct ref_ep *p = &e->ep[i];
    if (i == 0) return ref_report_mouse(buf, e->report_len[0], p->boot, p->pressed, p->armed_dx, &p->av);
    return ref_report_kbd(buf, p->boot, p->pressed, &p->av);
}

uint16_t ref_ep_build(struct ref_engine *e, uint8_t i, uint64_t now, uint8_t *buf)
{
    struct ref_ep *p = &e->ep[i];
    if (p->armed) return 0;
    struct ref_vendor *v = &p->av;
    memset(v, 0, sizeof *v);
    int idle = 0;
    if (ref_ep_has_event(e, i)) {
        const struct ref_ev *ev = &e->rel[p->rd++ % REF_EVQ];
        p->pressed = ev->pressed;
        p->armed_edge = 1;
        p->edge_valid = 1;
        p->armed_edge_t = ev->edge_t;
        p->armed_edge_seq = ev->edge_seq;
        v->flags |= (uint8_t)(REF_VF_NEW_EDGE | ev->flags);
        v->delay_us = ev->delay_us;
    } else if (!e->cfg.stream) {
        if (!ref_ep_idle_due(e, i, now)) return 0;
        idle = 1; /* the unchanged report (no motion) */
        p->idle_reports++;
    }
    /* edge_seq / t_edge: the latest edge this interface has reported
     * (edge_seq counts modulo 2^16: 0 follows 65535) */
    v->edge_seq = p->armed_edge_seq;
    v->t_edge_us = p->edge_valid ? tclock_us32(p->armed_edge_t) : 0;
    v->seq = ++p->seq;
    v->flags |= (uint8_t)(e->cfg.mode & REF_VF_MODE_MASK);
    if (e->hs) v->flags |= REF_VF_HS;
    if (p->pressed) v->flags |= REF_VF_PRESSED;
    if (ref_mode_is_experimental(e->cfg.mode)) v->flags |= REF_VF_EXPERIMENTAL;
    v->prev_edge_to_ack_ticks = p->prev_edge_to_ack;
    /* t_arm_us and edge_to_arm_ticks: ref_ep_stamp() at the hand-off */

    p->armed_dx = 0;
    if (i == 0 && e->cfg.motion && !idle) {
        p->armed_dx = (int16_t)(p->motion_sign * (int16_t)e->cfg.motion);
        p->motion_sign = (int8_t)-p->motion_sign;
    }
    p->armed = 1;
    p->reports++;
    return render(e, i, buf);
}

void ref_ep_stamp(struct ref_engine *e, uint8_t i, uint8_t *buf, uint64_t t_arm)
{
    struct ref_ep *p = &e->ep[i];
    if (!p->armed) return;
    p->armed_t = t_arm;
    p->av.t_arm_us = tclock_us32(t_arm);
    p->av.edge_to_arm_ticks = p->armed_edge ? tclock_span32(p->armed_edge_t, t_arm) : 0;
    if (!p->boot) ref_vendor_put_timing(buf + (i == 0 ? REF_VF_OFF_MOUSE : REF_VF_OFF_KBD), &p->av);
    if (p->armed_edge) {
        struct ref_edgerec *r = rec_find(e, p->armed_edge_seq);
        if (r) r->arm[i] = p->av.edge_to_arm_ticks;
    }
}

int ref_ep_set_boot(struct ref_engine *e, uint8_t i, uint8_t boot)
{
    struct ref_ep *p = &e->ep[i];
    boot = boot ? 1 : 0;
    if (p->boot == boot) return 0;
    p->boot = boot;
    return p->armed;
}

uint16_t ref_ep_rebuild(struct ref_engine *e, uint8_t i, uint8_t *buf)
{
    struct ref_ep *p = &e->ep[i];
    if (!p->armed) return 0;
    p->rebuilt++;
    return render(e, i, buf);
}

void ref_ep_acked(struct ref_engine *e, uint8_t i, uint64_t now)
{
    struct ref_ep *p = &e->ep[i];
    if (!p->armed) return;
    if (p->armed_edge) {
        p->prev_edge_to_ack = tclock_span32(p->armed_edge_t, now);
        p->edge_reports++;
        struct ref_edgerec *r = rec_find(e, p->armed_edge_seq);
        if (r) {
            r->ack[i] = p->prev_edge_to_ack;
            r->done |= (uint8_t)(1u << i);
        }
        p->armed_edge = 0;
    }
    p->armed = 0;
    p->last_t = now;
}

int ref_edgerec_pop(struct ref_engine *e, uint64_t now, uint64_t max_age, struct ref_edgerec *out)
{
    if (e->rec_rd == e->rec_wr) return 0;
    struct ref_edgerec *r = &e->rec[e->rec_rd % REF_EDGEREC];
    if (r->done != (1u << REF_NEP) - 1u && now < r->edge_t + max_age) return 0;
    *out = *r;
    e->rec_rd++;
    return 1;
}

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, (uint16_t)v), put16(p + 2, (uint16_t)(v >> 16)); }

void ref_status_pack(const struct ref_engine *e, uint8_t configured, uint8_t *o)
{
    memset(o, 0, REF_STATUS_WIRE);
    o[0] = 1; /* layout */
    o[1] = e->cfg.mode;
    o[2] = e->hs;
    o[3] = configured;
    put16(o + 4, e->edge_seq);
    put32(o + 6, e->edges);
    put32(o + 10, e->glitches);
    put32(o + 14, e->cfg.delay_us);
    put32(o + 18, e->cfg.cheat_penalty_us);
    put16(o + 22, e->ep[0].seq);
    put16(o + 24, e->ep[1].seq);
    put16(o + 26, (uint16_t)(e->pend_overflow > 0xFFFFu ? 0xFFFFu : e->pend_overflow));
    o[28] = e->cfg.stream;
    o[29] = e->cfg.motion;
    o[30] = e->level_pressed;
    o[31] = e->cheat_fast;
}
