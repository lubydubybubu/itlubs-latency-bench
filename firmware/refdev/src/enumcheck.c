#include "enumcheck.h"

#include <string.h>

#define MAXREQ 20

struct req {
    uint8_t p[8];
    uint8_t optional;   /* may be absent (0xEE) */
    uint8_t any_value;  /* wValue not compared (SET_ADDRESS) */
};

static void mk(struct req *r, uint8_t rt, uint8_t rq, uint16_t val, uint16_t idx, uint16_t len)
{
    r->p[0] = rt, r->p[1] = rq, r->p[2] = (uint8_t)val, r->p[3] = (uint8_t)(val >> 8);
    r->p[4] = (uint8_t)idx, r->p[5] = (uint8_t)(idx >> 8), r->p[6] = (uint8_t)len, r->p[7] = (uint8_t)(len >> 8);
    r->optional = 0, r->any_value = 0;
}

static uint8_t plan(uint8_t profile, const struct ref_desc_set *dset, uint8_t hs, struct req *q)
{
    const struct ref_desc_speed *d = ref_desc_at(dset, hs); /* the report descriptor length depends on the speed */
    uint8_t n = 0;
    if (profile == REF_ENUM_WIN) {
        mk(&q[n++], 0x80, 6, 0x0100, 0, 64);
        mk(&q[n], 0x00, 5, 1, 0, 0), q[n++].any_value = 1;
        mk(&q[n++], 0x80, 6, 0x0100, 0, 18);
        mk(&q[n++], 0x80, 6, 0x0200, 0, 255);
        mk(&q[n], 0x80, 6, 0x03EE, 0, 0x12), q[n++].optional = 1;
        mk(&q[n++], 0x80, 6, 0x0300 | REF_STR_SERIAL, 0x0409, 0xFF);
        mk(&q[n++], 0x80, 6, 0x0300, 0, 0xFF);
        mk(&q[n++], 0x80, 6, 0x0300 | REF_STR_PRODUCT, 0x0409, 0xFF);
        mk(&q[n++], 0x00, 9, 1, 0, 0);
        for (uint8_t i = 0; i < 2; i++) {
            mk(&q[n++], 0x21, 0x0A, 0, i, 0);
            mk(&q[n++], 0x81, 6, 0x2200, i, (uint16_t)(d->rdesc_len[i] + 0x40u));
            if (i == REF_IF_KBD) mk(&q[n++], 0x21, 0x09, 0x0200, i, 1);
        }
    } else {
        mk(&q[n++], 0x80, 6, 0x0100, 0, 8);
        mk(&q[n], 0x00, 5, 1, 0, 0), q[n++].any_value = 1;
        mk(&q[n++], 0x80, 6, 0x0100, 0, 18);
        mk(&q[n++], 0x80, 6, 0x0200, 0, 9);
        mk(&q[n++], 0x80, 6, 0x0200, 0, REF_CFG_LEN);
        mk(&q[n++], 0x00, 9, 1, 0, 0);
        for (uint8_t i = 0; i < 2; i++) {
            mk(&q[n++], 0x21, 0x0A, 0, i, 0);
            mk(&q[n++], 0x21, 0x0B, 1, i, 0);
            mk(&q[n++], 0x81, 6, 0x2200, i, d->rdesc_len[i]);
        }
    }
    return n;
}

static int same(const struct req *q, const uint8_t *p)
{
    if (q->any_value) return p[0] == q->p[0] && p[1] == q->p[1] && p[2] != 0 && !memcmp(p + 3, q->p + 3, 5);
    return !memcmp(p, q->p, 8);
}

/* Match the SETUP entries (indices into l->e) against one profile. */
static void match(uint8_t profile, const struct ref_setuplog *l, const uint16_t *ix, uint16_t ns, const struct ref_desc_set *d,
                  uint8_t hs, struct ref_enumcheck *r)
{
    struct req q[MAXREQ];
    uint8_t nq = plan(profile, d, hs, q);
    memset(r, 0, sizeof *r);
    r->profile = profile;
    r->first_diff = -1;
    r->setups = ns;
    uint16_t s = 0;
    for (uint8_t k = 0; k < nq; k++) {
        if (!q[k].optional) r->expected++;
        if (s >= ns) {
            if (!q[k].optional && r->first_diff < 0) {
                r->first_diff = (int16_t)s;
                memcpy(r->want, q[k].p, 8);
            }
            continue;
        }
        const uint8_t *p = l->e[ix[s]].pkt;
        if (same(&q[k], p)) {
            if (q[k].optional) r->ee = 1;
            else r->matched++;
            s++;
        } else if (!q[k].optional) {
            r->first_diff = (int16_t)s;
            memcpy(r->got, p, 8);
            memcpy(r->want, q[k].p, 8);
            break;
        }
    }
    r->complete = r->matched == r->expected;
}

void ref_enumcheck_run(const struct ref_setuplog *l, const struct ref_desc_set *d, struct ref_enumcheck *r)
{
    uint16_t start = 0;
    for (uint16_t i = 0; i < l->n; i++)
        if (l->e[i].kind == REF_LOG_CONNECT) start = (uint16_t)(i + 1);
    uint16_t ix[REF_SETUPLOG_N];
    uint16_t ns = 0;
    uint8_t resets = 0, speed = REF_SPEED_UNKNOWN;
    for (uint16_t i = start; i < l->n; i++) {
        if (l->e[i].kind == REF_LOG_SETUP) ix[ns++] = i, speed = l->e[i].speed;
        if (l->e[i].kind == REF_LOG_RESET) resets++;
    }

    struct ref_enumcheck w, m;
    match(REF_ENUM_WIN, l, ix, ns, d, speed == REF_SPEED_HS, &w);
    match(REF_ENUM_MIN, l, ix, ns, d, speed == REF_SPEED_HS, &m);
    *r = (m.matched > w.matched) ? m : w;
    if (r->matched == 0) r->profile = REF_ENUM_NONE;
    r->resets = resets;
    r->speed = speed;

    /* resets between the first SETUP and SET_ADDRESS */
    if (ns >= 2) {
        uint16_t a = ix[0], b = l->n;
        for (uint16_t s = 1; s < ns; s++)
            if (l->e[ix[s]].pkt[0] == 0x00 && l->e[ix[s]].pkt[1] == 5) {
                b = ix[s];
                break;
            }
        for (uint16_t i = a; i < b && i < l->n; i++)
            if (l->e[i].kind == REF_LOG_RESET) r->resets_mid++;
    }
    if (r->profile == REF_ENUM_WIN) r->resets_ok = r->resets_mid == (speed == REF_SPEED_HS ? 0 : 1);
    else r->resets_ok = r->resets_mid == 0;

    /* request gaps over the matched part */
    uint16_t upto = r->first_diff >= 0 ? (uint16_t)r->first_diff : ns;
    r->gap_min_us = 0xFFFFFFFFu, r->gap_max_us = 0;
    for (uint16_t s = 1; s < upto; s++) {
        uint32_t g = l->e[ix[s]].t_us - l->e[ix[s - 1]].t_us;
        if (g < r->gap_min_us) r->gap_min_us = g;
        if (g > r->gap_max_us) r->gap_max_us = g;
    }
    if (r->gap_min_us == 0xFFFFFFFFu) r->gap_min_us = 0;
}

const char *ref_enum_profile_name(uint8_t p)
{
    return p == REF_ENUM_WIN ? "win" : p == REF_ENUM_MIN ? "min" : "none";
}
