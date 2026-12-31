/* Host test: src/slide.c slide-start onset (slide.h). Every case starts from measured home (the
 * line closed SLIDE_HOME_US or more before the window) unless it tests home itself. */
#include "slide.h"

#include <stdio.h>
#include <stdlib.h>

#define US 200u /* ticks per microsecond (TIM2 200 MHz) */
static int fails;
static const uint64_t T0 = 1000000ull * US;

static void check(const char *name, int got, uint64_t got_t, int want, uint64_t want_t)
{
    if (got != want || (want == SLIDE_CONTACT && got_t != want_t)) {
        fprintf(stderr, "FAIL %s: got %d t %llu, want %d t %llu\n", name, got, (unsigned long long)got_t, want,
                (unsigned long long)want_t);
        fails++;
    }
}

/* window at T0 with the line closed since T0 - closed_us (closed_us 0: line unknown) */
static void at_home(struct slide *s, uint32_t closed_us)
{
    struct slide_line l = {0};
    if (closed_us) slide_line_init(&l, 0, T0 - (uint64_t)closed_us * US);
    slide_open(s, T0, US, &l);
}

/* the onset is evaluated before its time is compared (argument order is unspecified) */
#define CHECK(name, us, want, want_t)                                                              \
    do {                                                                                           \
        uint64_t t_ = 0;                                                                           \
        int h_ = slide_onset(&s, T0 + (uint64_t)(us)*US, &t_);                                     \
        check(name, h_, t_, want, want_t);                                                         \
    } while (0)

static void ev(struct slide *s, uint32_t us, int level) { slide_edge(s, T0 + (uint64_t)us * US, level, 0); }


/* ---- slide_capture against a fake TIM2: SR (rc_w0 flags), CCR2 (read clears CC2IF), PA1, and a hook
 * that makes the timer act between the CCR2 read and the following SR read */
static uint32_t f_sr, f_ccr, f_reads;
static int f_pin;
static void (*f_after_ccr)(void);
static uint32_t fk_ccr(void)
{
    uint32_t v = f_ccr;
    f_sr &= ~SLIDE_SR_CC2IF;
    if (f_after_ccr) f_after_ccr();
    return v;
}
static uint32_t fk_sr(void) { f_reads++; return f_sr; }
static void fk_clear_of(void) { f_sr &= ~SLIDE_SR_CC2OF; }
static int fk_pin(void) { return f_pin; }
static const struct slide_cap_io fk_io = {fk_ccr, fk_sr, fk_clear_of, fk_pin};
/* two more edges right after the CCR2 read: the first sets CC2IF again, the second overcaptures */
static void edges_after_read(void) { f_sr |= SLIDE_SR_CC2IF | SLIDE_SR_CC2OF; f_ccr += 100; }

/* one more edge right after the CCR2 read: CC2IF again, no overcapture */
static void new_edge_only(void) { f_sr |= SLIDE_SR_CC2IF; f_ccr += 100; }

static void cap_check(const char *name, int got, int want, uint8_t lvl, int want_lvl)
{
    if (got != want || lvl != want_lvl) {
        fprintf(stderr, "FAIL %s: ambiguous %d level %d, want %d level %d\n", name, got, lvl, want, want_lvl);
        fails++;
    }
}

static void capture_tests(void)
{
    struct slide_cap c = {0};
    uint32_t ccr;
    uint8_t lvl;
    int a;

    /* clean edge: closed -> open, level from the sequence */
    f_sr = SLIDE_SR_CC2IF, f_ccr = 1000, f_pin = 1, f_after_ccr = NULL;
    a = slide_capture(&c, f_sr, &fk_io, &ccr, &lvl);
    cap_check("clean edge", a, 0, lvl, 1);
    if (ccr != 1000) fails++, fprintf(stderr, "FAIL clean edge ccr\n");

    /* CC2OF already in the ISR's snapshot: ambiguous, flag cleared, level resynced to the pin */
    c.level = 0;
    f_sr = SLIDE_SR_CC2IF | SLIDE_SR_CC2OF, f_pin = 0;
    a = slide_capture(&c, f_sr, &fk_io, &ccr, &lvl);
    cap_check("OF in snapshot", a, 1, lvl, 0);
    if (f_sr & SLIDE_SR_CC2OF) fails++, fprintf(stderr, "FAIL OF in snapshot not cleared\n");

    /* review round 2: CC2OF set BETWEEN the SR snapshot and the CCR2 read (snapshot clean) */
    c.level = 0;
    uint32_t snap = SLIDE_SR_CC2IF;
    f_sr = snap | SLIDE_SR_CC2OF, f_pin = 1, f_after_ccr = NULL; /* the timer set it after the snapshot */
    a = slide_capture(&c, snap, &fk_io, &ccr, &lvl);
    cap_check("OF between snapshot and CCR2 read", a, 1, lvl, 1);
    if (f_sr & SLIDE_SR_CC2OF) fails++, fprintf(stderr, "FAIL OF before read not cleared\n");

    /* CC2OF set between the CCR2 read and the SR re-read (injected by the hook): ambiguous, cleared,
     * and the next edge (already pending) is ambiguous too */
    c.level = 0, c.carry = 0;
    f_sr = SLIDE_SR_CC2IF, f_pin = 1, f_after_ccr = edges_after_read;
    a = slide_capture(&c, f_sr, &fk_io, &ccr, &lvl);
    cap_check("OF injected after the CCR2 read", a, 1, lvl, 1);
    if (f_sr & SLIDE_SR_CC2OF) fails++, fprintf(stderr, "FAIL injected OF not cleared\n");
    if (!c.carry) fails++, fprintf(stderr, "FAIL injected OF: no carry with a capture pending\n");
    f_after_ccr = NULL;
    f_pin = 0;
    a = slide_capture(&c, f_sr, &fk_io, &ccr, &lvl);
    cap_check("pending edge after a cleared OF", a, 1, lvl, 0);
    f_sr |= SLIDE_SR_CC2IF;
    f_pin = 1;
    a = slide_capture(&c, f_sr, &fk_io, &ccr, &lvl);
    cap_check("carry used once", a, 0, lvl, 1);

    /* the second SR read happens after CCR2 (the old code looked at the snapshot only) */
    c.level = 0, c.carry = 0, f_reads = 0;
    f_sr = SLIDE_SR_CC2IF, f_pin = 1, f_after_ccr = NULL;
    slide_capture(&c, f_sr, &fk_io, &ccr, &lvl);
    if (f_reads < 1) fails++, fprintf(stderr, "FAIL no SR re-read after CCR2\n");

    /* toggled level disagrees with the pin, nothing pending: a lost edge without CC2OF */
    c.level = 1, c.carry = 0;
    f_sr = SLIDE_SR_CC2IF, f_pin = 1;
    a = slide_capture(&c, f_sr, &fk_io, &ccr, &lvl);
    cap_check("parity mismatch", a, 1, lvl, 1);
    /* ... but not when a newer capture is pending (the pin already shows the next edge) */
    c.level = 1, c.carry = 0;
    f_sr = SLIDE_SR_CC2IF, f_pin = 1, f_after_ccr = new_edge_only;
    a = slide_capture(&c, f_sr, &fk_io, &ccr, &lvl);
    cap_check("newer capture pending", a, 0, lvl, 0);
    f_after_ccr = NULL;
}

int main(void)
{
    capture_tests();
    struct slide s;

    /* clean opening: open and held at evaluation */
    at_home(&s, 10000);
    ev(&s, 8000, 1);
    CHECK("not yet held", 8049, SLIDE_AMBIGUOUS, 0);
    CHECK("held", 8050, SLIDE_CONTACT, T0 + 8000 * US);
    /* departed (open >= SLIDE_DEPART_US): the return to the stop and a later bounce change nothing */
    ev(&s, 60000, 0);
    ev(&s, 70000, 1);
    ev(&s, 70100, 1);
    CHECK("departed stays", 80000, SLIDE_CONTACT, T0 + 8000 * US);

    /* genuine bounce: the FIRST opening edge of the burst */
    at_home(&s, 10000);
    ev(&s, 100, 1);
    ev(&s, 102, 0);
    ev(&s, 110, 1);
    ev(&s, 111, 0);
    ev(&s, 400, 1); /* closed 289 us < rearm: the same burst */
    CHECK("bounce", 1000, SLIDE_CONTACT, T0 + 100 * US);

    /* short spike (< hold), closed >= rearm, then the real opening: the spike is discarded */
    at_home(&s, 10000);
    ev(&s, 2, 1);
    ev(&s, 3, 0);
    CHECK("spike alone", 600, SLIDE_NONE, 0);
    ev(&s, 503, 1);
    CHECK("after spike", 1000, SLIDE_CONTACT, T0 + 503 * US);

    /* review trace 1: a 60 us lift-off at +100, closed 2840 us, departure at +3000: not +100 */
    at_home(&s, 10000);
    ev(&s, 100, 1);
    ev(&s, 160, 0);
    CHECK("transient alone", 2000, SLIDE_AMBIGUOUS, 0);
    ev(&s, 3000, 1);
    CHECK("transient then departure", 4000, SLIDE_AMBIGUOUS, 0);
    ev(&s, 9000, 0);
    CHECK("transient then departure, later", 90000, SLIDE_AMBIGUOUS, 0);

    /* review trace 2: contact already open at the command (never home), bounces closed and reopens */
    {
        struct slide_line l;
        slide_line_init(&l, 1, T0 - 50000 * US);
        slide_open(&s, T0, US, &l);
        ev(&s, 200, 0);
        ev(&s, 1000, 1);
        CHECK("open at command", 5000, SLIDE_AMBIGUOUS, 0);
        /* and with no edge at all (J21 not wired: idles high): none */
        slide_open(&s, T0, US, &l);
        CHECK("idle high, no edge", 100000, SLIDE_NONE, 0);
    }

    /* home not proven: closed only 1 ms before the command, or state unknown */
    at_home(&s, 1000);
    ev(&s, 3000, 1);
    CHECK("home too recent", 5000, SLIDE_AMBIGUOUS, 0);
    at_home(&s, 0);
    ev(&s, 3000, 1);
    CHECK("home unknown", 5000, SLIDE_AMBIGUOUS, 0);
    /* a pre-window edge handed in late (after the window opened) is the newest home evidence */
    at_home(&s, 10000);
    slide_edge(&s, T0 - 300 * US, 1, 0);
    slide_edge(&s, T0 - 200 * US, 0, 0);
    ev(&s, 3000, 1);
    CHECK("late pre-window edge", 5000, SLIDE_AMBIGUOUS, 0);
    at_home(&s, 10000);
    slide_edge(&s, T0 - 5000 * US, 0, 0); /* closed long enough: still home */
    ev(&s, 3000, 1);
    CHECK("old pre-window edge", 5000, SLIDE_CONTACT, T0 + 3000 * US);

    /* overcapture: the departure edge came with CC2OF (edges lost) */
    at_home(&s, 10000);
    slide_edge(&s, T0 + 3000 * US, 1, 1);
    CHECK("overcapture", 5000, SLIDE_AMBIGUOUS, 0);
    /* overcapture after the slide departed does not matter */
    at_home(&s, 10000);
    ev(&s, 3000, 1);
    ev(&s, 5000, 0);
    slide_edge(&s, T0 + 5100 * US, 1, 1);
    CHECK("overcapture after departure", 9000, SLIDE_CONTACT, T0 + 3000 * US);

    /* a repeated opening edge (a closing edge lost) is never taken as continuously open */
    at_home(&s, 10000);
    ev(&s, 100, 1);
    ev(&s, 120, 1);
    CHECK("double open", 1000, SLIDE_AMBIGUOUS, 0);
    /* a closing edge with no opening edge (an opening edge lost) */
    at_home(&s, 10000);
    ev(&s, 100, 0);
    ev(&s, 3000, 1);
    CHECK("close first", 5000, SLIDE_AMBIGUOUS, 0);

    /* timeout evaluation long after the slide returned: departed, onset kept */
    at_home(&s, 10000);
    ev(&s, 7000, 1);
    ev(&s, 70000, 0);
    CHECK("returned", 300000, SLIDE_CONTACT, T0 + 7000 * US);
    /* closed at evaluation, never departed, bouncing: ambiguous */
    at_home(&s, 10000);
    ev(&s, 3000, 1);
    ev(&s, 3200, 0);
    CHECK("closed, not departed", 3300, SLIDE_AMBIGUOUS, 0);

    /* edges before the window from the previous cycle do not count as onset */
    at_home(&s, 10000);
    CHECK("no edge", 100000, SLIDE_NONE, 0);

    /* only short spikes that never stay open: none */
    at_home(&s, 10000);
    for (int i = 0; i < 20; i++) {
        ev(&s, (uint32_t)(1000 * i), 1);
        ev(&s, (uint32_t)(1000 * i + 5), 0);
    }
    CHECK("spikes only", 30000, SLIDE_NONE, 0);

    /* the line tracker: edges in time order, an older edge is ignored */
    {
        struct slide_line l = {0};
        slide_line_edge(&l, 100, 1, 0);
        slide_line_edge(&l, 50, 0, 0);
        if (!l.known || l.level != 1 || l.t_edge != 100) {
            fprintf(stderr, "FAIL line order\n");
            fails++;
        }
    }

    if (fails) return 1;
    printf("test_slide: ok\n");
    return 0;
}
