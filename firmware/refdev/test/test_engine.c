/* Engine (stimulus -> report) on a simulated USB controller and host.
 *
 * The simulated controller behaves like the CH32 USBHS endpoint as
 * src/usbd.c drives it: one buffer per IN endpoint, ACK while a report is
 * armed, NAK otherwise; the transfer-complete ISR runs `lat` ticks after the
 * IN, acknowledges the report and arms the next one. The host issues one IN
 * per (micro)frame per endpoint. */
#include <string.h>

#include "check.h"
#include "cheat.h"
#include "engine.h"
#include "led.h"
#include "tclock.h"

static uint64_t rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void)
{
    rng ^= rng >> 12, rng ^= rng << 25, rng ^= rng >> 27;
    return (uint32_t)((rng * 0x2545F4914F6CDD1Dull) >> 32);
}
static uint32_t urange(uint32_t lo, uint32_t hi) { return lo + rnd() % (hi - lo + 1); }

/* ---------- tclock ---------- */

static void t_tclock(void)
{
    CASE("tclock extend / back");
    /* no pending update */
    CHECK_EQ(tclock_extend(5, 0x1234, 0), (5ull << 16) | 0x1234);
    /* wrap happened before the CNT read, ISR not yet run: count it */
    CHECK_EQ(tclock_extend(5, 0x0003, 1), (6ull << 16) | 0x0003);
    /* CNT read just before the wrap, flag set right after: do not count */
    CHECK_EQ(tclock_extend(5, 0xFFFE, 1), (5ull << 16) | 0xFFFE);
    /* capture before a wrap, serviced after it */
    uint64_t now = (7ull << 16) | 0x0010;
    CHECK_EQ(tclock_back(now, 0xFFF0), (6ull << 16) | 0xFFF0);
    CHECK_EQ(tclock_back(now, 0x0010), now);
    CHECK_EQ(tclock_back(now, 0x0008), now - 8);
    CHECK_EQ(tclock_age(now, 0xFFF0), 0x20);
    /* exhaustive: any capture up to one period old comes back exactly */
    for (uint32_t k = 0; k < 200000; k++) {
        uint64_t cap = ((uint64_t)urange(1, 1000000) << 16) | urange(0, 0xFFFF);
        uint64_t n2 = cap + urange(0, 0xFFFF);
        CHECK_EQ(tclock_back(n2, (uint16_t)cap), cap);
    }
    CHECK_EQ(tclock_us32(144ull * 1000), 1000);
    CHECK_EQ(tclock_span32(10, 5), 0);
    CHECK_EQ(tclock_span32(5, 10), 5);
    CHECK_EQ(tclock_span32(0, 1ull << 40), 0xFFFFFFFFu);
}

/* ---------- simulation ---------- */

#define MAXREP 200000
struct rx {
    uint64_t t;    /* IN time */
    uint8_t ep;
    struct ref_vendor v;
    uint8_t pressed; /* decoded from the HID part */
    uint16_t len;
    int16_t dx;      /* mouse X */
};

struct edge_in {
    uint64_t t;
    uint8_t pressed;
};

static struct sim {
    struct ref_engine e;
    uint8_t buf[REF_NEP][REF_REPORT_MAX];
    uint16_t len[REF_NEP];
    uint8_t ack[REF_NEP];
    uint64_t lat;       /* ISR latency, ticks */
    uint64_t period;    /* host IN period, ticks */
    uint64_t phase[REF_NEP];
    uint64_t done_isr[REF_NEP]; /* transfer-complete ISR pending at this time (UINT64_MAX = none) */
    uint64_t next_rel;
    struct edge_in *ed;
    uint32_t ne, ei;    /* edges to inject, next one */
    struct rx rx[MAXREP];
    uint32_t nrx;
    uint32_t naks;
    uint8_t replace_ok; /* hardware finds the SIE free (else the edge waits for the completion) */
} S;

/* src/usbd.c arm(): build, then the arm stamp at the hand-off */
static void arm(uint8_t i, uint64_t now)
{
    S.len[i] = ref_ep_build(&S.e, i, now, S.buf[i]);
    if (S.len[i]) ref_ep_stamp(&S.e, i, S.buf[i], now);
    S.ack[i] = S.len[i] > 0;
}

/* src/usbd.c ep_kick(): replace an armed stream report only when no
 * transfer of this endpoint is in flight or waiting for its ISR */
static void kick(uint8_t i, uint64_t now)
{
    if (!ref_ep_wants_kick(&S.e, i)) return;
    if (S.e.ep[i].armed) {
        if (!S.replace_ok || S.done_isr[i] != UINT64_MAX) return;
        ref_ep_unarm(&S.e, i);
    }
    arm(i, now);
}

static void service(uint64_t now)
{
    ref_release_due(&S.e, now, &S.next_rel);
    for (uint8_t i = 0; i < REF_NEP; i++) kick(i, now);
}

static void sim_init(const struct ref_cfg *cfg, uint64_t period, uint8_t hs)
{
    memset(&S, 0, sizeof S);
    ref_init(&S.e, cfg);
    uint16_t rl[REF_NEP] = {REF_MOUSE_LEN, REF_KBD_LEN};
    ref_bus_reset(&S.e, hs, rl, 1000);
    S.lat = 100; /* 0.7 us */
    S.period = period;
    S.phase[0] = 17, S.phase[1] = 60;
    S.done_isr[0] = S.done_isr[1] = UINT64_MAX;
    S.next_rel = UINT64_MAX;
    S.replace_ok = 1;
    /* SET_CONFIGURATION: first reports armed */
    for (uint8_t i = 0; i < REF_NEP; i++) arm(i, 1000);
}

static void in_token(uint8_t i, uint64_t t)
{
    if (!S.ack[i] || S.done_isr[i] != UINT64_MAX) { /* nothing armed, or INT_BUSY auto-NAK */
        S.naks++;
        return;
    }
    CHECK(S.nrx < MAXREP);
    struct rx *r = &S.rx[S.nrx++];
    r->t = t, r->ep = i, r->len = S.len[i];
    r->pressed = i == 0 ? (S.buf[i][0] & 1) : (S.buf[i][2] == REF_KEY_USAGE);
    int boot = S.len[i] == (i == 0 ? 3 : 8);
    if (boot) {
        memset(&r->v, 0, sizeof r->v);
        r->dx = i == 0 ? (int8_t)S.buf[i][1] : 0;
    } else {
        ref_vendor_get(S.buf[i] + (i == 0 ? REF_VF_OFF_MOUSE : REF_VF_OFF_KBD), &r->v);
        r->dx = i == 0 ? (int16_t)(S.buf[i][1] | S.buf[i][2] << 8) : 0;
        CHECK_EQ(!!(r->v.flags & REF_VF_PRESSED), r->pressed);
    }
    S.ack[i] = 0;
    S.done_isr[i] = t + S.lat;
}

static void done_isr(uint8_t i, uint64_t t)
{
    S.done_isr[i] = UINT64_MAX;
    ref_ep_acked(&S.e, i, t);
    arm(i, t);
}

/* Every event in time order up to `until`: host INs, completion ISRs,
 * capture ISRs (edge + latency), compare ISRs (release + latency). */
static void run_until(uint64_t until)
{
    for (;;) {
        uint64_t t = UINT64_MAX;
        int kind = -1, which = 0;
        for (uint8_t i = 0; i < REF_NEP; i++) {
            if (S.phase[i] < t) t = S.phase[i], kind = 0, which = i;
            if (S.done_isr[i] < t) t = S.done_isr[i], kind = 1, which = i;
        }
        if (S.ei < S.ne && S.ed[S.ei].t + S.lat < t) t = S.ed[S.ei].t + S.lat, kind = 2;
        if (S.next_rel != UINT64_MAX && S.next_rel + S.lat < t) t = S.next_rel + S.lat, kind = 3;
        if (t > until) return;
        switch (kind) {
        case 0:
            in_token((uint8_t)which, t);
            S.phase[which] += S.period;
            break;
        case 1: done_isr((uint8_t)which, t); break;
        case 2:
            ref_edge(&S.e, S.ed[S.ei].t, S.ed[S.ei].pressed, 0);
            S.ei++;
            service(t);
            break;
        case 3: service(t); break;
        }
    }
}

static void sim_edges(struct edge_in *ed, uint32_t ne)
{
    S.ed = ed, S.ne = ne, S.ei = 0;
}

/* Every edge exactly once per interface, in order, state right, values right. */
static void verify(const struct edge_in *ed, uint32_t ne, uint32_t delay_us, int stream)
{
    for (uint8_t i = 0; i < REF_NEP; i++) {
        uint32_t k = 0;
        uint16_t last_seq = 0;
        int first = 1;
        uint64_t last_ack_edge_t = 0;
        uint32_t want_prev = 0;
        uint8_t pressed = 0;
        for (uint32_t r = 0; r < S.nrx; r++) {
            const struct rx *x = &S.rx[r];
            if (x->ep != i) continue;
            if (!first) CHECK_EQ((uint16_t)(last_seq + 1), x->v.seq); /* no gaps, no repeats */
            first = 0;
            last_seq = x->v.seq;
            CHECK_EQ(x->v.prev_edge_to_ack_ticks, want_prev);
            if (x->v.flags & REF_VF_NEW_EDGE) {
                CHECK(k < ne);
                CHECK_EQ(x->v.edge_seq, k + 1);
                CHECK_EQ(x->pressed, ed[k].pressed);
                CHECK_EQ(x->v.t_edge_us, tclock_us32(ed[k].t));
                CHECK_EQ(x->v.delay_us, delay_us);
                uint64_t release = ed[k].t + tclock_from_us(delay_us);
                /* never shown before its release */
                CHECK(x->t >= release);
                /* armed at release + ISR latency, or (previous edge still in
                 * flight / buffer busy) at a later completion */
                CHECK(x->v.edge_to_arm_ticks >= tclock_from_us(delay_us) + S.lat);
                uint64_t arm_t = ed[k].t + x->v.edge_to_arm_ticks;
                CHECK(arm_t <= x->t);
                CHECK_EQ(x->v.t_arm_us, tclock_us32(arm_t));
                want_prev = (uint32_t)(x->t + S.lat - ed[k].t);
                last_ack_edge_t = ed[k].t;
                pressed = x->pressed;
                k++;
            } else {
                CHECK(stream);
                CHECK_EQ(x->v.edge_to_arm_ticks, 0);
                CHECK_EQ(x->pressed, pressed);
                CHECK_EQ(x->v.edge_seq, k);
            }
        }
        (void)last_ack_edge_t;
        CHECK_EQ(k, ne);
    }
}

static void t_stream(uint8_t hs, uint32_t delay_us)
{
    struct ref_cfg cfg = {.mode = hs ? REF_MODE_HS8K : REF_MODE_FS1K, .stream = 1, .delay_us = delay_us};
    uint64_t period = (hs ? 125u : 1000u) * REF_TICKS_PER_US;
    sim_init(&cfg, period, hs);
    static struct edge_in ed[4000];
    uint32_t ne = 0;
    uint64_t t = 5000 * REF_TICKS_PER_US;
    for (uint32_t c = 0; c < 400; c++) {
        t += urange(3000, 20000) * (uint64_t)REF_TICKS_PER_US + urange(0, 143);
        ed[ne].t = t, ed[ne].pressed = 1, ne++;
        t += urange(1000, 8000) * (uint64_t)REF_TICKS_PER_US + urange(0, 143);
        ed[ne].t = t, ed[ne].pressed = 0, ne++;
    }
    sim_edges(ed, ne);
    run_until(t + 200000ull * REF_TICKS_PER_US);
    verify(ed, ne, delay_us, 1);
    /* delay 0: armed by the capture ISR (edge + latency), or by the
     * completion ISR when the edge hit a transfer in flight (+ <= one more
     * latency); out at the first IN after that */
    if (delay_us == 0) {
        uint32_t direct = 0, k = 0;
        for (uint32_t r = 0; r < S.nrx; r++) {
            if (S.rx[r].ep != 0 || !(S.rx[r].v.flags & REF_VF_NEW_EDGE)) continue;
            uint32_t a = S.rx[r].v.edge_to_arm_ticks;
            CHECK(a >= S.lat && a <= 2 * S.lat);
            direct += a == S.lat;
            CHECK(S.rx[r].t - ed[k].t <= a + period);
            k++;
        }
        CHECK(direct > k * 9 / 10);
    }
    /* stream: every IN of a configured endpoint carried data (seq rate = poll rate) */
    CHECK_EQ(S.naks, 0);
    CHECK(S.e.ep[0].replaced > 0);
    CHECK_EQ(S.e.glitches, 0);
    CHECK_EQ(S.e.pend_overflow, 0);
    /* console records complete */
    struct ref_edgerec rec;
    uint32_t nrec = 0;
    while (ref_edgerec_pop(&S.e, UINT64_MAX / 2, 1, &rec)) {
        nrec++;
        CHECK_EQ(rec.done, 3);
        CHECK(rec.arm[0] != 0xFFFFFFFFu && rec.ack[0] >= rec.arm[0]);
    }
    CHECK_EQ(nrec, REF_EDGEREC); /* the ring keeps the newest 16 when nobody pops */
}

static void t_fast_pairs(void)
{
    CASE("press and release inside one microframe");
    struct ref_cfg cfg = {.mode = REF_MODE_HS8K, .stream = 1};
    sim_init(&cfg, 125u * REF_TICKS_PER_US, 1);
    static struct edge_in ed[400];
    uint32_t ne = 0;
    uint64_t t = 1000 * REF_TICKS_PER_US;
    for (int c = 0; c < 100; c++) {
        t += urange(500, 3000) * (uint64_t)REF_TICKS_PER_US;
        ed[ne].t = t, ed[ne].pressed = 1, ne++;
        t += urange(5, 60) * (uint64_t)REF_TICKS_PER_US;
        ed[ne].t = t, ed[ne].pressed = 0, ne++;
    }
    sim_edges(ed, ne);
    run_until(t + 10000ull * REF_TICKS_PER_US);
    verify(ed, ne, 0, 1); /* the release waits for the press report: both seen, in order */
}

static void t_busy_sie(void)
{
    CASE("SIE busy: edge waits for the completion");
    struct ref_cfg cfg = {.mode = REF_MODE_HS8K, .stream = 1};
    sim_init(&cfg, 125u * REF_TICKS_PER_US, 1);
    S.replace_ok = 0;
    static struct edge_in ed[200];
    uint32_t ne = 0;
    uint64_t t = 1000 * REF_TICKS_PER_US;
    for (int c = 0; c < 50; c++) {
        t += urange(2000, 5000) * (uint64_t)REF_TICKS_PER_US;
        ed[ne].t = t, ed[ne].pressed = 1, ne++;
        t += urange(2000, 5000) * (uint64_t)REF_TICKS_PER_US;
        ed[ne].t = t, ed[ne].pressed = 0, ne++;
    }
    sim_edges(ed, ne);
    run_until(t + 10000ull * REF_TICKS_PER_US);
    verify(ed, ne, 0, 1);
    CHECK_EQ(S.e.ep[0].replaced, 0);
}

static void t_event_mode(void)
{
    CASE("event mode (NAK when idle)");
    struct ref_cfg cfg = {.mode = REF_MODE_FS1K, .stream = 0, .delay_us = 250};
    sim_init(&cfg, 1000u * REF_TICKS_PER_US, 0);
    static struct edge_in ed[200];
    uint32_t ne = 0;
    uint64_t t = 1000 * REF_TICKS_PER_US;
    for (int c = 0; c < 50; c++) {
        t += urange(5000, 9000) * (uint64_t)REF_TICKS_PER_US;
        ed[ne].t = t, ed[ne].pressed = 1, ne++;
        t += urange(2000, 5000) * (uint64_t)REF_TICKS_PER_US;
        ed[ne].t = t, ed[ne].pressed = 0, ne++;
    }
    sim_edges(ed, ne);
    run_until(t + 10000ull * REF_TICKS_PER_US);
    verify(ed, ne, 250, 0);
    CHECK(S.naks > 0);
    CHECK_EQ(S.e.ep[0].seq, ne);
}

static void t_delay_exact(void)
{
    CASE("added delay: edge -> arm = delay + ISR latency");
    for (uint32_t d = 1; d <= 100000; d *= 7) {
        struct ref_cfg cfg = {.mode = REF_MODE_HS8K, .stream = 1, .delay_us = d};
        sim_init(&cfg, 125u * REF_TICKS_PER_US, 1);
        static struct edge_in one[1];
        uint64_t t = 1000 * REF_TICKS_PER_US + 37;
        one[0].t = t, one[0].pressed = 1;
        sim_edges(one, 1);
        run_until(t + tclock_from_us(d) + 1000ull * REF_TICKS_PER_US);
        int seen = 0;
        for (uint32_t r = 0; r < S.nrx; r++)
            if (S.rx[r].v.flags & REF_VF_NEW_EDGE) {
                CHECK_EQ(S.rx[r].v.edge_to_arm_ticks, tclock_from_us(d) + S.lat);
                CHECK_EQ(S.rx[r].v.delay_us, d > 0xFFFF ? 0xFFFF : d);
                seen++;
            }
        CHECK_EQ(seen, 2);
    }
}

static void t_glitch_overflow(void)
{
    CASE("missed opposite edge, queue overflow");
    struct ref_cfg cfg = {.mode = REF_MODE_HS8K, .stream = 1};
    sim_init(&cfg, 125u * REF_TICKS_PER_US, 1);
    static struct edge_in two[2] = {{1000000, 1}, {2000000, 1}}; /* the release in between was not seen */
    sim_edges(two, 2);
    run_until(3000000);
    CHECK_EQ(S.e.glitches, 1);
    CHECK_EQ(S.e.edge_seq, 3);
    int k = 0;
    for (uint32_t r = 0; r < S.nrx; r++)
        if (S.rx[r].ep == 0 && (S.rx[r].v.flags & REF_VF_NEW_EDGE)) {
            CHECK_EQ(S.rx[r].v.edge_seq, k == 0 ? 1 : 3); /* jump of 2 = missed edge */
            if (k == 1) CHECK(S.rx[r].v.flags & REF_VF_LATE);
            k++;
        }
    CHECK_EQ(k, 2);

    /* 20 edges inside a 50 ms delay: 16 fit the queue */
    cfg.delay_us = 50000;
    sim_init(&cfg, 125u * REF_TICKS_PER_US, 1);
    for (int i = 0; i < 20; i++) ref_edge(&S.e, 1000000 + (uint64_t)i * 1000, (uint8_t)(i % 2 == 0), 0);
    CHECK_EQ(S.e.pend_overflow, 4);
    CHECK_EQ(S.e.edge_seq, 20);
}

static void t_cheat(void)
{
    CASE("cheat detector");
    struct ref_cheat c;
    ref_cheat_init(&c, 1500, 4);
    uint64_t t = 0;
    int fast = 0;
    for (int i = 0; i < 10; i++) {
        t += tclock_from_us(100000 + urange(0, 999));
        fast += ref_cheat_press(&c, t);
    }
    CHECK_EQ(fast, 10 - 4); /* periodic once 4 intervals are known */
    /* random 60..140 ms: essentially never periodic */
    fast = 0;
    for (int i = 0; i < 20000; i++) {
        t += tclock_from_us(urange(60000, 140000));
        fast += ref_cheat_press(&c, t);
    }
    CHECK(fast < 5);
    /* a long pause starts over */
    t += tclock_from_us(20000000);
    CHECK_EQ(ref_cheat_press(&c, t), 0);
    CHECK_EQ(c.n, 0);

    CASE("cheat mode end to end (STIM AB-like blocks)");
    struct ref_cfg cfg = {.mode = REF_MODE_HS8K, .stream = 0, .cheat_penalty_us = 3000}; /* event mode: edge reports only */
    sim_init(&cfg, 125u * REF_TICKS_PER_US, 1);
    static struct edge_in ce[8 * 40 * 2];
    uint8_t is_a[8 * 40];
    uint32_t ne = 0;
    uint64_t tt = 1000 * REF_TICKS_PER_US;
    for (int blk = 0; blk < 8; blk++) {
        int a = blk % 2 == 0;
        for (int cyc = 0; cyc < 40; cyc++) {
            uint32_t iv = a ? 100000 + urange(0, 999) : urange(60000, 140000);
            uint32_t hold = a ? 40000 : urange(20000, 60000);
            tt += tclock_from_us(iv);
            is_a[ne / 2] = (uint8_t)a;
            ce[ne].t = tt, ce[ne].pressed = 1, ne++;
            ce[ne].t = tt + tclock_from_us(hold), ce[ne].pressed = 0, ne++;
        }
    }
    sim_edges(ce, ne);
    run_until(tt + 300000ull * REF_TICKS_PER_US);
    double sum[2] = {0, 0};
    uint32_t cnt[2] = {0, 0};
    uint32_t k = 0;
    for (uint32_t r = 0; r < S.nrx; r++) {
        if (S.rx[r].ep != 0 || !(S.rx[r].v.flags & REF_VF_NEW_EDGE)) continue;
        uint32_t ei = k++;
        if (!S.rx[r].pressed) continue;
        uint32_t c = ei / 2;
        if (c % 40 < 20) continue; /* transition (page: W = min(20, block / 10)) */
        int a = is_a[c];
        sum[a] += (double)(S.rx[r].t - ce[ei].t) / REF_TICKS_PER_US;
        cnt[a]++;
        CHECK_EQ(!!(S.rx[r].v.flags & REF_VF_CHEAT), a);
    }
    CHECK_EQ(k, ne);
    double ma = sum[1] / cnt[1], mb = sum[0] / cnt[0];
    CHECK(mb - ma > 2900 && mb - ma < 3100); /* A (fixed) faster by the penalty */
}


static void t_stream_from_idle(void)
{
    CASE("TX STREAM + MOTION from idle event mode (no edge, no reconfiguration)");
    struct ref_cfg cfg = {.mode = REF_MODE_HS8K, .stream = 0};
    uint64_t period = 125u * REF_TICKS_PER_US;
    sim_init(&cfg, period, 1);
    run_until(5000ull * REF_TICKS_PER_US);
    CHECK_EQ(S.nrx, 0); /* event mode, nothing happened: both endpoints NAK */
    CHECK(S.naks > 0);
    CHECK(!S.e.ep[0].armed && !S.e.ep[1].armed);
    /* the console command: ref_set_cfg, then usbd_kick_all() */
    uint64_t t = 5000ull * REF_TICKS_PER_US;
    cfg.stream = 1, cfg.motion = 1;
    ref_set_cfg(&S.e, &cfg);
    for (uint8_t i = 0; i < REF_NEP; i++) CHECK(ref_ep_wants_kick(&S.e, i));
    for (uint8_t i = 0; i < REF_NEP; i++) kick(i, t);
    for (uint8_t i = 0; i < REF_NEP; i++) CHECK(S.e.ep[i].armed);
    uint32_t naks = S.naks;
    run_until(t + 5000ull * REF_TICKS_PER_US);
    CHECK_EQ(S.naks, naks); /* from now on every IN gets a report */
    uint32_t n[REF_NEP] = {0, 0};
    int16_t last_dx = 0;
    for (uint32_t r = 0; r < S.nrx; r++) {
        const struct rx *x = &S.rx[r];
        n[x->ep]++;
        CHECK_EQ(x->v.seq, n[x->ep]);
        CHECK(!(x->v.flags & REF_VF_NEW_EDGE));
        if (x->ep == 0) {
            CHECK(x->dx == 1 || x->dx == -1);
            if (n[0] > 1) CHECK_EQ(x->dx, -last_dx); /* +1 / -1: net zero */
            last_dx = x->dx;
        }
    }
    CHECK(n[0] >= 39 && n[1] >= 39); /* 5 ms at 125 us */
    /* back to event mode: the armed stream report goes out, then NAK */
    cfg.stream = 0, cfg.motion = 0;
    ref_set_cfg(&S.e, &cfg);
    for (uint8_t i = 0; i < REF_NEP; i++) CHECK(!ref_ep_wants_kick(&S.e, i));
    uint32_t nrx = S.nrx;
    run_until(t + 7000ull * REF_TICKS_PER_US);
    CHECK_EQ(S.nrx, nrx + 2);
}

static void t_arm_stamp(void)
{
    CASE("arm time = hand-off after construction");
    struct ref_cfg cfg = {.mode = REF_MODE_HS8K, .stream = 0};
    struct ref_engine e;
    ref_init(&e, &cfg);
    uint16_t rl[REF_NEP] = {REF_MOUSE_LEN, REF_KBD_LEN};
    ref_bus_reset(&e, 1, rl, 0);
    uint64_t edge = 1000000;
    ref_edge(&e, edge, 1, 0);
    ref_release_due(&e, edge + 100, 0);
    uint8_t b[REF_REPORT_MAX];
    uint64_t t_build = edge + 100, t_handoff = edge + 400;
    CHECK_EQ(ref_ep_build(&e, 0, t_build, b), REF_MOUSE_LEN);
    struct ref_vendor v;
    ref_vendor_get(b + REF_VF_OFF_MOUSE, &v);
    CHECK_EQ(v.t_arm_us, 0); /* not yet: only at the hand-off */
    CHECK_EQ(v.edge_to_arm_ticks, 0);
    CHECK(v.flags & REF_VF_NEW_EDGE);
    ref_ep_stamp(&e, 0, b, t_handoff);
    struct ref_vendor w;
    ref_vendor_get(b + REF_VF_OFF_MOUSE, &w);
    CHECK_EQ(w.edge_to_arm_ticks, t_handoff - edge);
    CHECK_EQ(w.t_arm_us, tclock_us32(t_handoff));
    CHECK_EQ(w.seq, v.seq);
    CHECK_EQ(w.edge_seq, v.edge_seq);
    CHECK_EQ(w.t_edge_us, v.t_edge_us);
    CHECK_EQ(w.flags, v.flags);
    CHECK_EQ(e.rec[0].arm[0], t_handoff - edge);
    CHECK_EQ(e.ep[0].armed_t, t_handoff);
    /* a plain report: edge_to_arm stays 0, t_arm is the hand-off */
    ref_ep_acked(&e, 0, t_handoff + 1000);
    cfg.stream = 1;
    ref_set_cfg(&e, &cfg);
    CHECK_EQ(ref_ep_build(&e, 0, t_handoff + 1000, b), REF_MOUSE_LEN);
    ref_ep_stamp(&e, 0, b, t_handoff + 1500);
    ref_vendor_get(b + REF_VF_OFF_MOUSE, &w);
    CHECK_EQ(w.edge_to_arm_ticks, 0);
    CHECK_EQ(w.t_arm_us, tclock_us32(t_handoff + 1500));
    CHECK_EQ(w.prev_edge_to_ack_ticks, t_handoff + 1000 - edge);
}

/* SET_PROTOCOL as src/usbd.c handles it: rebuild the armed report before
 * the status stage when the host has not taken it yet */
static void set_protocol(uint8_t i, uint8_t boot, uint64_t now)
{
    if (!ref_ep_set_boot(&S.e, i, boot)) return;
    if (S.done_isr[i] != UINT64_MAX) return; /* already taken: its completion builds the next one */
    S.len[i] = ref_ep_rebuild(&S.e, i, S.buf[i]);
    ref_ep_stamp(&S.e, i, S.buf[i], now);
}

static void t_protocol_switch(void)
{
    CASE("SET_PROTOCOL rebuilds the armed report (no lost edge)");
    for (int stream = 0; stream <= 1; stream++) {
        struct ref_cfg cfg = {.mode = REF_MODE_HS8K, .stream = (uint8_t)stream};
        uint64_t period = 125u * REF_TICKS_PER_US;
        sim_init(&cfg, period, 1);
        S.phase[0] = S.phase[1] = 1000ull * REF_TICKS_PER_US; /* host polls from 1 ms */
        /* an edge armed but not yet taken when SET_PROTOCOL(boot) arrives */
        static struct edge_in ed[2];
        ed[0].t = 500ull * REF_TICKS_PER_US, ed[0].pressed = 1;
        ed[1].t = 3000ull * REF_TICKS_PER_US, ed[1].pressed = 0;
        sim_edges(ed, 2);
        run_until(900ull * REF_TICKS_PER_US);
        CHECK(S.e.ep[0].armed_edge);
        CHECK_EQ(S.len[0], REF_MOUSE_LEN);
        uint16_t seq = S.e.ep[0].seq;
        uint32_t reports = S.e.ep[0].reports;
        set_protocol(0, 1, 900ull * REF_TICKS_PER_US);
        CHECK_EQ(S.len[0], 3); /* boot format now, same report */
        CHECK_EQ(S.buf[0][0], 1);
        CHECK(S.e.ep[0].armed_edge);
        CHECK_EQ(S.e.ep[0].seq, seq);
        CHECK_EQ(S.e.ep[0].reports, reports);
        CHECK_EQ(S.e.ep[0].rebuilt, 1);
        set_protocol(0, 1, 900ull * REF_TICKS_PER_US); /* same protocol again: nothing to do */
        CHECK_EQ(S.e.ep[0].rebuilt, 1);
        run_until(5000ull * REF_TICKS_PER_US + 200); /* between INs, no completion pending */
        /* every mouse report after the switch is a 3-byte boot report; press and release both seen */
        int press = 0, release = 0, prev = 0;
        for (uint32_t r = 0; r < S.nrx; r++) {
            if (S.rx[r].ep != 0) continue;
            CHECK_EQ(S.rx[r].len, 3);
            if (S.rx[r].pressed && !prev) press++;
            if (!S.rx[r].pressed && prev) release++;
            prev = S.rx[r].pressed;
        }
        CHECK_EQ(press, 1);
        CHECK_EQ(release, 1);
        CHECK_EQ(S.e.ep[0].edge_reports, 2);
        /* the keyboard kept the report protocol */
        for (uint32_t r = 0; r < S.nrx; r++)
            if (S.rx[r].ep == 1) CHECK_EQ(S.rx[r].len, REF_KBD_LEN);
        /* back to report protocol: the armed report (stream) is rebuilt with its vendor field */
        uint32_t nrx = S.nrx;
        set_protocol(0, 0, 5000ull * REF_TICKS_PER_US + 200);
        if (stream) {
            CHECK_EQ(S.len[0], REF_MOUSE_LEN);
            struct ref_vendor v;
            ref_vendor_get(S.buf[0] + REF_VF_OFF_MOUSE, &v);
            CHECK_EQ(v.edge_seq, 2);
            CHECK_EQ(v.t_edge_us, tclock_us32(ed[1].t));
            CHECK_EQ(v.seq, S.e.ep[0].seq);
        }
        run_until(6000ull * REF_TICKS_PER_US);
        for (uint32_t r = nrx; r < S.nrx; r++)
            if (S.rx[r].ep == 0) CHECK_EQ(S.rx[r].len, REF_MOUSE_LEN);
    }

    CASE("SET_PROTOCOL after the host took the old report");
    struct ref_cfg cfg = {.mode = REF_MODE_HS8K, .stream = 1};
    sim_init(&cfg, 125u * REF_TICKS_PER_US, 1);
    run_until(17); /* the first IN of the mouse: its completion ISR is pending */
    CHECK(S.done_isr[0] != UINT64_MAX);
    set_protocol(0, 1, 18);
    CHECK_EQ(S.e.ep[0].rebuilt, 0);
    run_until(2000ull * REF_TICKS_PER_US);
    for (uint32_t r = 1; r < S.nrx; r++)
        if (S.rx[r].ep == 0) CHECK_EQ(S.rx[r].len, 3);
}

/* src/main.c calls usbd_idle_poll() from the main loop */
static void run_polled(uint64_t until, uint64_t step)
{
    for (uint64_t t = S.phase[0] < step ? step : S.phase[0] - S.phase[0] % step; t <= until; t += step) {
        run_until(t);
        for (uint8_t i = 0; i < REF_NEP; i++)
            if (ref_ep_idle_due(&S.e, i, t)) arm(i, t);
    }
}

static void t_idle(void)
{
    CASE("SET_IDLE in event mode: unchanged report every idle duration");
    struct ref_cfg cfg = {.mode = REF_MODE_FS1K, .stream = 0};
    uint64_t period = 1000u * REF_TICKS_PER_US, step = 50u * REF_TICKS_PER_US;
    sim_init(&cfg, period, 0);
    ref_ep_set_idle(&S.e, 1, 2); /* keyboard: 8 ms */
    static struct edge_in ed[1];
    ed[0].t = 30000ull * REF_TICKS_PER_US + 7, ed[0].pressed = 1;
    sim_edges(ed, 1);
    run_polled(60000ull * REF_TICKS_PER_US, step);
    uint64_t prev = 1000; /* configured at tick 1000 */
    uint32_t nk = 0, edges = 0;
    uint16_t seq = 0;
    for (uint32_t r = 0; r < S.nrx; r++) {
        const struct rx *x = &S.rx[r];
        if (x->t > ed[0].t) break;
        CHECK_EQ(x->ep, 1); /* the mouse (idle 0) stays silent until the edge */
        CHECK(!(x->v.flags & REF_VF_NEW_EDGE));
        CHECK(!x->pressed);
        CHECK_EQ(x->v.seq, (uint16_t)(seq + 1));
        seq = x->v.seq;
        /* due 8 ms after the previous completion, armed at the next poll, out at the next IN */
        uint64_t gap = x->t - prev;
        CHECK(gap >= 8000ull * REF_TICKS_PER_US && gap <= 8000ull * REF_TICKS_PER_US + step + period + S.lat);
        prev = x->t + S.lat;
        nk++;
    }
    CHECK(nk >= 3);
    for (uint32_t r = 0; r < S.nrx; r++) {
        const struct rx *x = &S.rx[r];
        if (x->t <= ed[0].t) continue;
        if (x->ep == 0) CHECK(x->v.flags & REF_VF_NEW_EDGE); /* the mouse only reports the edge */
        if (x->ep == 1 && (x->v.flags & REF_VF_NEW_EDGE)) edges++;
        if (x->ep == 1 && !(x->v.flags & REF_VF_NEW_EDGE)) CHECK(x->pressed); /* unchanged = still pressed */
    }
    CHECK_EQ(edges, 1);
    CHECK(S.e.ep[1].idle_reports >= 5);
    CHECK_EQ(S.e.ep[0].idle_reports, 0);

    CASE("SET_IDLE shorter than the time already elapsed: report now");
    sim_init(&cfg, period, 0);
    run_polled(50000ull * REF_TICKS_PER_US, step);
    CHECK_EQ(S.nrx, 0);
    ref_ep_set_idle(&S.e, 0, 1);
    CHECK(ref_ep_idle_due(&S.e, 0, 50000ull * REF_TICKS_PER_US));
    ref_ep_set_idle(&S.e, 0, 0);
    CHECK(!ref_ep_idle_due(&S.e, 0, 50000ull * REF_TICKS_PER_US)); /* 0 = indefinite */

    CASE("idle report replaced by an edge");
    sim_init(&cfg, period, 0);
    S.phase[1] = 20000ull * REF_TICKS_PER_US; /* the host does not poll the keyboard before 20 ms */
    ref_ep_set_idle(&S.e, 1, 1);
    run_polled(6000ull * REF_TICKS_PER_US, step);
    CHECK(S.e.ep[1].armed && !S.e.ep[1].armed_edge); /* idle report waiting */
    ref_edge(&S.e, 6000ull * REF_TICKS_PER_US, 1, 0);
    service(6000ull * REF_TICKS_PER_US + S.lat);
    CHECK(S.e.ep[1].armed_edge);
    CHECK_EQ(S.e.ep[1].seq, 1); /* the idle report's seq reused */
    CHECK_EQ(S.e.ep[1].replaced, 1);

    CASE("stream mode ignores the idle duration");
    cfg.stream = 1;
    sim_init(&cfg, period, 0);
    ref_ep_set_idle(&S.e, 1, 1);
    CHECK(!ref_ep_idle_due(&S.e, 1, 1ull << 40));
}

static void t_seq_wrap(void)
{
    CASE("edge_seq and seq across 0xffff -> 0");
    struct ref_cfg cfg = {.mode = REF_MODE_HS8K, .stream = 0};
    struct ref_engine *e = &S.e;
    memset(&S, 0, sizeof S);
    ref_init(e, &cfg);
    uint16_t rl[REF_NEP] = {REF_MOUSE_LEN, REF_KBD_LEN};
    ref_bus_reset(e, 1, rl, 0);
    uint8_t b[REF_REPORT_MAX];
    uint64_t t = 1000ull * REF_TICKS_PER_US;
    for (uint32_t k = 1; k <= 65540; k++) {
        t += 300u * REF_TICKS_PER_US + (k % 7);
        ref_edge(e, t, (uint8_t)(k & 1), 0);
        ref_release_due(e, t, 0);
        for (uint8_t i = 0; i < REF_NEP; i++) {
            CHECK(ref_ep_build(e, i, t + 50, b) > 0);
            ref_ep_stamp(e, i, b, t + 60);
            struct ref_vendor v;
            ref_vendor_get(b + (i == 0 ? REF_VF_OFF_MOUSE : REF_VF_OFF_KBD), &v);
            CHECK_EQ(v.edge_seq, (uint16_t)k);
            CHECK_EQ(v.seq, (uint16_t)k);
            CHECK(v.flags & REF_VF_NEW_EDGE);
            CHECK_EQ(v.t_edge_us, tclock_us32(t)); /* also for edge 65536 (edge_seq 0) */
            CHECK_EQ(v.edge_to_arm_ticks, 60);
            ref_ep_acked(e, i, t + 100);
        }
    }
    /* a plain report after the wrap still names the latest edge and its time */
    cfg.stream = 1;
    ref_set_cfg(e, &cfg);
    CHECK(ref_ep_build(e, 0, t + 200, b) > 0);
    ref_ep_stamp(e, 0, b, t + 200);
    struct ref_vendor v;
    ref_vendor_get(b + REF_VF_OFF_MOUSE, &v);
    CHECK_EQ(v.edge_seq, 4);
    CHECK_EQ(v.t_edge_us, tclock_us32(t));
    CHECK(!(v.flags & REF_VF_NEW_EDGE));

    /* exactly at the wrap: edge 65536 has edge_seq 0 and a real t_edge */
    memset(&S, 0, sizeof S);
    cfg.stream = 0;
    ref_init(e, &cfg);
    ref_bus_reset(e, 1, rl, 0);
    e->edge_seq = 0xFFFF;
    e->edges = 0xFFFF;
    e->level_pressed = 1;
    ref_edge(e, 5000, 0, 0);
    ref_release_due(e, 5000, 0);
    CHECK(ref_ep_build(e, 0, 5000, b) > 0);
    ref_ep_stamp(e, 0, b, 5100);
    ref_vendor_get(b + REF_VF_OFF_MOUSE, &v);
    CHECK_EQ(v.edge_seq, 0);
    CHECK_EQ(v.t_edge_us, tclock_us32(5000));
    CHECK(v.t_edge_us != 0);
    CHECK_EQ(e->rec[e->rec_rd % REF_EDGEREC].arm[0], 100);
    /* before any edge: both 0 */
    ref_init(e, &cfg);
    ref_bus_reset(e, 1, rl, 0);
    cfg.stream = 1;
    ref_set_cfg(e, &cfg);
    CHECK(ref_ep_build(e, 0, 5000, b) > 0);
    ref_vendor_get(b + REF_VF_OFF_MOUSE, &v);
    CHECK_EQ(v.edge_seq, 0);
    CHECK_EQ(v.t_edge_us, 0);
}

static void t_led(void)
{
    CASE("LED pattern");
    CHECK_EQ(ref_led(0, 0, 0, 10, 0, 0), 1);
    CHECK_EQ(ref_led(0, 0, 0, 60, 0, 0), 0);
    CHECK_EQ(ref_led(1, 0, 0, 100, 0, 0), 1);
    CHECK_EQ(ref_led(1, 0, 0, 300, 0, 0), 0);
    for (uint8_t m = 0; m < REF_MODE_COUNT; m++) {
        int gaps = 0, prev = 1;
        for (uint32_t t = 0; t < 3000; t++) {
            int on = ref_led(1, 1, m, t, 0, 0);
            if (prev && !on) gaps++;
            prev = on;
        }
        CHECK_EQ(gaps, m + 1);
    }
    CHECK_EQ(ref_led(1, 1, 1, 2000, 1, 1990), 0); /* edge flash inverts */
    CHECK_EQ(ref_led(1, 1, 1, 2000, 1, 1960), 1);
}

int main(void)
{
    t_tclock();
    CASE("stream hs8k delay 0");
    t_stream(1, 0);
    CASE("stream fs1k delay 0");
    t_stream(0, 0);
    CASE("stream hs8k delay 1234");
    t_stream(1, 1234);
    t_fast_pairs();
    t_busy_sie();
    t_event_mode();
    t_delay_exact();
    t_glitch_overflow();
    t_cheat();
    t_stream_from_idle();
    t_arm_stamp();
    t_protocol_switch();
    t_idle();
    t_seq_wrap();
    t_led();
    printf("test_engine: ok (tclock race, stream/event delivery at 1k/8k, delay, replacement, overflow, cheat A/B, "
           "stream start from idle, arm stamp at hand-off, SET_PROTOCOL rebuild, SET_IDLE, seq wrap, LED)\n");
    return 0;
}
