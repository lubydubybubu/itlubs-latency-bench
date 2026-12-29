/* Actuator guard: every write of SOL_IN, EM IN1/IN2, MARKER and (0.11.5) the
 * closer CTRL goes through this file (port_sol, port_em, port_marker,
 * guard_closer, port_guard_pulse).
 *
 * Hardware-guarded: SOL_IN (PE13 = TIM1_CH3), EM IN1 (PE9 = TIM1_CH1),
 * EM IN2 (PE11 = TIM1_CH2). The pins are TIM1 outputs, not GPIO. A channel is
 * driven by putting it in PWM mode 2 (high while CNT >= CCR = 1) while TIM1
 * runs in one-pulse mode from CNT = 0, so only a running counter can drive a
 * pin high; when the counter reaches ARR it wraps to 0 and stops, and the
 * output goes low in the same timer clock, without software.
 * Off is forced-inactive mode. Rules:
 *   - a TIM1 run starts only when TIM1 is stopped and no TIM1 channel is
 *     enabled; its length is the pulse cutoff armed just before
 *     (port_guard_pulse: duration + margin) or CTL_MAX_ON_MS, never more;
 *   - a channel switched on while TIM1 runs joins that run: nothing ever
 *     restarts, reloads or extends a running TIM1, so no output can stay
 *     high longer than CTL_MAX_ON_MS after the run started;
 *   - except SOL_IN (0.11.6): it only ever starts a TIM1 run of its own
 *     (its pulse cutoff); SOL_IN on while TIM1 runs is refused (trip), so
 *     the per-pulse hardware cutoff never depends on another output's run;
 *   - TIM1 is stopped when its last channel is switched off.
 *
 * ISR-guarded: MARKER (PD8, GPIO; no timer channel on that pin), the closer
 * CTRL (PE8, GPIO; its only timer function is TIM1_CH1N, the complement of
 * EM IN1, so it cannot have a cutoff of its own), and a second layer for the
 * three TIM1 pins:
 *   TIM6  pulse cutoff (port_guard_pulse): forces every output off at the
 *         armed deadline; while an output is on it can only move earlier;
 *   TIM7  max-on: CTL_MAX_ON_MS from the moment an output goes on while all
 *         were off; never restarted while any output is on.
 * The guard IRQs (TIM1 update, TIM6, TIM7) have exclusive top priority
 * (irq.h); nothing else masks them except the short PRIMASK sections below.
 *
 * Expiry latch. An expiry is "pending" as soon as the hardware sets UIF,
 * whether or not its ISR has run yet (it cannot run inside a PRIMASK
 * section). Nothing here ever clears a UIF except the timer's own ISR, and
 * nothing re-arms a timer whose UIF is set. A drive or re-arm that finds an
 * expiry pending, or the latch set, forces every output off instead and sets
 * the latch. The latch is cleared only by guard_report(), after the trip has
 * been reported and every output pin reads low at the pad (IDR).
 *
 * PRIMASK sections: each is a fixed sequence of < 30 register accesses with
 * no loops and no calls out of this file; the longest measured one is
 * reported by STATUS (guard_crit_cyc, CPU cycles at 400 MHz).
 *
 * All timers: 200 MHz kernel clock / 2000 = 10 us tick, 16-bit. */
#include "guard.h"

#include "board.h"
#include "ctl.h"
#include "irq.h"

/* Host test seam between the register writes of the TIM1 arm sequence
 * (test_guard injects a core stall there); nothing on target. */
#ifndef GUARD_TEST_POINT
#define GUARD_TEST_POINT() ((void)0)
#endif

/* Host test seam: what a fault handler does after making the board safe
 * (test_guard returns to the test); on target it halts. */
#ifndef GUARD_FAULT_HALT
#define GUARD_FAULT_HALT()                                                                                             \
    for (;;) {                                                                                                         \
    }
#endif

#ifndef IRQ_HOST_TEST
_Static_assert(IRQ_PRIO_GUARD < IRQ_PRIO_CAPTURE, "guard IRQs must have exclusive top priority");
#endif

#define GUARD_TICK_US 10u
#define TICKS_MAX_ON (CTL_MAX_ON_MS * 1000u / GUARD_TICK_US)
#define EM_PINS (EM_IN1_PIN | EM_IN2_PIN)

/* output bits: TIM1 channel n is bit n-1 */
#define OUT_EM1 1u    /* TIM1_CH1 PE9 */
#define OUT_EM2 2u    /* TIM1_CH2 PE11 */
#define OUT_SOL 4u    /* TIM1_CH3 PE13 */
#define OUT_TIM1 7u
#define OUT_MARKER 8u
#define OUT_CLOSER 16u /* CTRL PE8, GPIO */

#define R_PULSE 1u
#define R_MAXON 2u

#define CR1_STOP (TIM_CR1_OPM | TIM_CR1_URS)
#define CR1_RUN (TIM_CR1_OPM | TIM_CR1_URS | TIM_CR1_CEN)
#define BDTR_IDLE (TIM_BDTR_OSSI | TIM_BDTR_OSSR)          /* MOE = 0: outputs at idle level (low) */
#define BDTR_RUN (TIM_BDTR_OSSI | TIM_BDTR_OSSR | TIM_BDTR_MOE)

#define OCM_OFF 4u  /* 0100 forced inactive */
#define OCM_PWM2 7u /* 0111 PWM mode 2 */
/* OCxM field of the first (k = 0) or second (k = 1) channel of a CCMR register */
#define OCM(k, m) ((((uint32_t)(m) & 7u) << (4u + 8u * (k))) | ((((uint32_t)(m) >> 3) & 1u) << (16u + 8u * (k))))
#define OCM_MASK(k) OCM(k, 15u)

static volatile uint32_t latched;            /* R_PULSE | R_MAXON, cleared by guard_report */
static volatile uint32_t trips_pulse, trips_maxon;
static uint32_t reported_pulse, reported_maxon;
static uint32_t next_run_ticks = TICKS_MAX_ON; /* length of the TIM1 run the next drive starts */
static volatile uint32_t tim1_reason = R_MAXON;
static uint32_t crit_max_cyc;
static int bad_irq = -1;                     /* guard_audit: an IRQ sharing the guard level */
static int bad_irq_reported;

/* ------------------------------------------------------------ hardware state */
static uint32_t tim1_enabled(void)
{
    uint32_t c1 = TIM1->CCMR1, c2 = TIM1->CCMR2, en = 0;
    if ((c1 & OCM_MASK(0)) == OCM(0, OCM_PWM2)) en |= OUT_EM1;
    if ((c1 & OCM_MASK(1)) == OCM(1, OCM_PWM2)) en |= OUT_EM2;
    if ((c2 & OCM_MASK(0)) == OCM(0, OCM_PWM2)) en |= OUT_SOL;
    return en;
}

static uint32_t outputs_on(void)
{
    return tim1_enabled() | ((MARKER_PORT->ODR & MARKER_PIN) ? OUT_MARKER : 0u) |
           ((CTRL_PORT->ODR & CTRL_PIN) ? OUT_CLOSER : 0u);
}

static void tim1_modes(uint32_t en)
{
    TIM1->CCMR1 = OCM(0, (en & OUT_EM1) ? OCM_PWM2 : OCM_OFF) | OCM(1, (en & OUT_EM2) ? OCM_PWM2 : OCM_OFF);
    TIM1->CCMR2 = OCM(0, (en & OUT_SOL) ? OCM_PWM2 : OCM_OFF);
}

/* Expiries the hardware has flagged and no ISR has handled yet. */
static uint32_t pending(void)
{
    uint32_t r = 0;
    if (TIM6->SR & TIM_SR_UIF) r |= R_PULSE;
    if (TIM7->SR & TIM_SR_UIF) r |= R_MAXON;
    if ((TIM1->SR & TIM_SR_UIF) || (!(TIM1->CR1 & TIM_CR1_CEN) && tim1_enabled())) r |= tim1_reason;
    return r;
}

/* Every write is a plain store (no read-modify-write), so it is safe from
 * any context, HardFault included, and cannot be undone by an interrupted
 * write elsewhere: all other writes of these registers are inside PRIMASK. */
void guard_all_off(void)
{
    TIM1->BDTR = BDTR_IDLE;
    tim1_modes(0);
    TIM1->CR1 = CR1_STOP; /* UIF untouched */
    MARKER_PORT->BSRR = (uint32_t)MARKER_PIN << 16;
    SOL_PORT->BSRR = (uint32_t)(SOL_IN_PIN | EM_PINS) << 16; /* GPIO ODR as well (pins are AF) */
    CTRL_PORT->BSRR = (uint32_t)CTRL_PIN << 16;               /* closer open (TMUX SEL / photoMOS LED low) */
    __DSB();
}

/* Fault path: the same plain stores (guard_all_off opens the closer too
 * since 0.11.5); kept as its own entry for the fault handlers. */
void guard_fault_off(void)
{
    guard_all_off();
    __DSB();
}

/* Every fault vector (the configurable ones escalate to HardFault unless
 * enabled, NMI does not): the guard IRQs cannot preempt a fault, so the
 * outputs are dropped here; the TIM1 outputs also drop by hardware. */
static void fault(void)
{
    guard_fault_off();
    GUARD_FAULT_HALT();
}
void NMI_Handler(void) { fault(); }
void HardFault_Handler(void) { fault(); }
void MemManage_Handler(void) { fault(); }
void BusFault_Handler(void) { fault(); }
void UsageFault_Handler(void) { fault(); }

/* ------------------------------------------------------------ PRIMASK sections */
static uint32_t crit_enter(uint32_t *t0)
{
    uint32_t m = __get_PRIMASK();
    __disable_irq();
    *t0 = DWT->CYCCNT;
    return m;
}

static void crit_exit(uint32_t m, uint32_t t0)
{
    uint32_t d = DWT->CYCCNT - t0;
    if (d > crit_max_cyc) crit_max_cyc = d;
    __set_PRIMASK(m);
}

/* PRIMASK held. Stops t; if an expiry is pending leaves it for the ISR and
 * returns 0, else starts a one-shot of `ticks`. Never clears UIF. */
static int restart(TIM_TypeDef *t, uint32_t ticks)
{
    t->CR1 = CR1_STOP;
    __DSB();
    if (t->SR & TIM_SR_UIF) return 0;
    t->CNT = 0;
    t->ARR = ticks - 1; /* ARPE = 0: update after `ticks` ticks (the first may be partial: never later) */
    t->CR1 = CR1_RUN;
    return 1;
}

/* PRIMASK held: a drive or arm found the latch or an expiry pending. */
static void refuse(uint32_t r)
{
    uint32_t nw = r & ~latched;
    if (nw & R_PULSE) trips_pulse++;
    if (nw & R_MAXON) trips_maxon++;
    latched |= r;
    guard_all_off();
}

static void set_outputs(uint32_t want, uint32_t mask)
{
    uint32_t t0, m = crit_enter(&t0);
    uint32_t cur = outputs_on();
    uint32_t next = (cur & ~mask) | (want & mask);
    uint32_t up = next & ~cur, down = cur & ~next;
    uint32_t r = latched | pending();

    if (up && r) {
        refuse(r);
        goto done;
    }
    /* off first: FWD -> REV never shorts IN1 and IN2 high together */
    if (down & OUT_MARKER) MARKER_PORT->BSRR = (uint32_t)MARKER_PIN << 16;
    if (down & OUT_CLOSER) CTRL_PORT->BSRR = (uint32_t)CTRL_PIN << 16;
    if (down & OUT_TIM1) {
        tim1_modes(next & OUT_TIM1);
        if (!(next & OUT_TIM1)) TIM1->CR1 = CR1_STOP;
    }
    if (!next) {
        TIM6->CR1 = CR1_STOP;
        TIM7->CR1 = CR1_STOP;
        next_run_ticks = TICKS_MAX_ON;
    }
    if (up) {
        if (!cur) {
            if (!restart(TIM7, TICKS_MAX_ON)) {
                refuse(R_MAXON);
                goto done;
            }
        } else if (!(TIM7->CR1 & TIM_CR1_CEN)) { /* on without a running max-on: cannot happen */
            refuse(R_MAXON);
            goto done;
        }
        if (up & OUT_TIM1) {
            if ((up & OUT_SOL) && (TIM1->CR1 & TIM_CR1_CEN)) {
                /* 0.11.6: SOL_IN never joins a running TIM1 run. That run
                 * (e.g. an EMOUT drive, up to CTL_MAX_ON_MS) was not sized
                 * by this pulse's cutoff, so joining it would leave SOL
                 * bounded only by the ISR-based TIM6. ctl.c never asks for
                 * it (EMOUT is refused during a sensor run and a run starts
                 * with every actuator off); if it ever does, fail safe. */
                refuse(R_PULSE);
                goto done;
            }
            if (TIM1->CR1 & TIM_CR1_CEN) {
                tim1_modes(next & OUT_TIM1); /* join: the run's end does not move */
            } else {
                /* CNT = 0 < CCR = 1: no output can go high until the
                 * counter itself ticks to 1, so a stall between any two of
                 * these writes leaves every pin low (counter stopped) or
                 * the run already counting (CEN is written last). The run
                 * ends where it did when it started at CNT = 1 with
                 * ARR = ticks: a partial first tick (CNT = 0, low) plus
                 * ticks - 1 high (CNT = 1..ARR), never longer. ticks >= 2. */
                TIM1->CNT = 0;
                GUARD_TEST_POINT();
                TIM1->ARR = next_run_ticks - 1;
                GUARD_TEST_POINT();
                tim1_reason = next_run_ticks < TICKS_MAX_ON ? R_PULSE : R_MAXON;
                next_run_ticks = TICKS_MAX_ON;
                TIM1->BDTR = BDTR_RUN;
                GUARD_TEST_POINT();
                TIM1->CCMR1 = OCM(0, (next & OUT_EM1) ? OCM_PWM2 : OCM_OFF) | OCM(1, (next & OUT_EM2) ? OCM_PWM2 : OCM_OFF);
                GUARD_TEST_POINT();
                TIM1->CCMR2 = OCM(0, (next & OUT_SOL) ? OCM_PWM2 : OCM_OFF); /* = tim1_modes(), one write at a time */
                GUARD_TEST_POINT();
                TIM1->CR1 = CR1_RUN; /* high within one tick, low again at most ticks from now, in hardware */
                GUARD_TEST_POINT();
            }
        }
        if (up & OUT_MARKER) MARKER_PORT->BSRR = MARKER_PIN;
        if (up & OUT_CLOSER) CTRL_PORT->BSRR = CTRL_PIN;
    }
done:
    __DSB();
    crit_exit(m, t0);
}

static uint32_t us_to_ticks(uint32_t us)
{
    uint32_t ticks = (us + GUARD_TICK_US - 1) / GUARD_TICK_US;
    if (ticks < 2) ticks = 2;
    if (ticks > TICKS_MAX_ON) ticks = TICKS_MAX_ON;
    return ticks;
}

/* Arms the pulse cutoff for the drive that follows. While an output is on it
 * only ever moves the TIM6 deadline earlier, and it never touches TIM1 or
 * TIM7: a repeated EMOUT cannot extend anything. */
void port_guard_pulse(uint32_t us)
{
    uint32_t ticks = us_to_ticks(us);
    uint32_t t0, m = crit_enter(&t0);
    uint32_t r = latched | pending();
    if (r) {
        refuse(r);
    } else {
        next_run_ticks = ticks;
        if ((TIM6->CR1 & TIM_CR1_CEN) && outputs_on()) {
            uint32_t remaining = TIM6->ARR - TIM6->CNT; /* +1 below: CNT may tick before the stop */
            if (ticks + 1 < remaining && !restart(TIM6, ticks)) refuse(R_PULSE);
        } else if (!restart(TIM6, ticks)) {
            refuse(R_PULSE);
        }
    }
    __DSB();
    crit_exit(m, t0);
}

void port_sol(int on) { set_outputs(on ? OUT_SOL : 0, OUT_SOL); }
/* DRV8871: IN1=1, IN2=0 forward; IN1=0, IN2=1 reverse; both 0 = coast */
void port_em(int in1, int in2) { set_outputs((in1 ? OUT_EM1 : 0) | (in2 ? OUT_EM2 : 0), OUT_EM1 | OUT_EM2); }
void port_marker(int on) { set_outputs(on ? OUT_MARKER : 0, OUT_MARKER); }
/* the closer and its MARKER mirror, in one guarded write */
void guard_closer(int on) { set_outputs(on ? OUT_CLOSER | OUT_MARKER : 0, OUT_CLOSER | OUT_MARKER); }

/* ------------------------------------------------------------ ISRs */
static void trip(uint32_t reason)
{
    if (outputs_on()) {
        latched |= reason;
        if (reason & R_PULSE) trips_pulse++;
        else trips_maxon++;
    }
    guard_all_off();
}

void TIM1_UP_IRQHandler(void)
{
    if (TIM1->SR & TIM_SR_UIF) {
        TIM1->SR = ~TIM_SR_UIF;
        trip(tim1_reason);
    }
}

void TIM6_DAC_IRQHandler(void)
{
    if (TIM6->SR & TIM_SR_UIF) {
        TIM6->SR = ~TIM_SR_UIF;
        trip(R_PULSE);
    }
}

void TIM7_IRQHandler(void)
{
    if (TIM7->SR & TIM_SR_UIF) {
        TIM7->SR = ~TIM_SR_UIF;
        trip(R_MAXON);
    }
}

/* ------------------------------------------------------------ init, report */
static void timer_init(TIM_TypeDef *t, IRQn_Type irq)
{
    t->CR1 = CR1_STOP;
    t->PSC = 200000000u / 1000000u * GUARD_TICK_US - 1; /* 1999 */
    t->ARR = 0xFFFF;
    t->EGR = TIM_EGR_UG; /* load PSC; URS: no interrupt from UG */
    t->SR = 0;
    t->DIER = TIM_DIER_UIE;
    HAL_NVIC_SetPriority(irq, IRQ_PRIO_GUARD, 0);
    HAL_NVIC_EnableIRQ(irq);
}

void guard_init(void)
{
    latched = trips_pulse = trips_maxon = reported_pulse = reported_maxon = 0;
    next_run_ticks = TICKS_MAX_ON;
    tim1_reason = R_MAXON;
    crit_max_cyc = 0;
    bad_irq = -1;
    bad_irq_reported = 0;

    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->LAR = 0xC5ACCE55u;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    __HAL_RCC_TIM1_CLK_ENABLE();
    __HAL_RCC_TIM6_CLK_ENABLE();
    __HAL_RCC_TIM7_CLK_ENABLE();
    timer_init(TIM6, TIM6_DAC_IRQn);
    timer_init(TIM7, TIM7_IRQn);

    /* TIM1: outputs low (forced inactive, MOE = 0 -> idle level 0) before the
     * pins are handed over; CH1N..CH3N stay disabled (PE8 is the closer),
     * no break input. */
    TIM1->CR2 = 0; /* OISx = 0: idle level low */
    TIM1->CCR1 = TIM1->CCR2 = TIM1->CCR3 = 1;
    tim1_modes(0);
    TIM1->CCER = TIM_CCER_CC1E | TIM_CCER_CC2E | TIM_CCER_CC3E; /* active high */
    TIM1->BDTR = BDTR_IDLE;
    timer_init(TIM1, TIM1_UP_IRQn);

    /* PE9/11/13 were GPIO outputs driven low (gpio_init): switch to TIM1 */
    GPIO_InitTypeDef g = {0};
    g.Pin = SOL_IN_PIN | EM_PINS;
    g.Mode = GPIO_MODE_AF_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    g.Alternate = GPIO_AF1_TIM1;
    HAL_GPIO_Init(SOL_PORT, &g);
}

/* Any enabled IRQ other than the guard's at the guard level (or above)? */
void guard_audit(void)
{
    for (int i = 0; i < 150; i++) {
        if (i == TIM1_UP_IRQn || i == TIM6_DAC_IRQn || i == TIM7_IRQn) continue;
        if (NVIC_GetEnableIRQ((IRQn_Type)i) && NVIC_GetPriority((IRQn_Type)i) <= IRQ_PRIO_GUARD) {
            bad_irq = i;
            return;
        }
    }
    if (NVIC_GetPriority(SysTick_IRQn) <= IRQ_PRIO_GUARD) bad_irq = SysTick_IRQn;
}

static int confirmed_low(void)
{
    return !outputs_on() && !pending() && !(TIM1->CR1 & TIM_CR1_CEN) && !(SOL_PORT->IDR & (SOL_IN_PIN | EM_PINS)) &&
           !(MARKER_PORT->IDR & MARKER_PIN) && !(CTRL_PORT->IDR & CTRL_PIN);
}

void guard_report(void)
{
    uint32_t p = trips_pulse, x = trips_maxon;
    if (p != reported_pulse && out("ERR;cmd=GUARD;reason=pulse;trips=%lu", (unsigned long)p) == 0) reported_pulse = p;
    if (x != reported_maxon && out("ERR;cmd=GUARD;reason=max_on;trips=%lu", (unsigned long)x) == 0) reported_maxon = x;
    if (bad_irq >= 0 && !bad_irq_reported && out("ERR;cmd=GUARD;reason=prio;irq=%d", bad_irq) == 0) bad_irq_reported = 1;
    if (latched && reported_pulse == p && reported_maxon == x) {
        uint32_t t0, m = crit_enter(&t0);
        if (trips_pulse == p && trips_maxon == x && confirmed_low()) latched = 0;
        crit_exit(m, t0);
    }
}

uint32_t guard_latched(void) { return latched; }
uint32_t port_guard_latched(void) { return latched; }
uint32_t port_guard_trips(void) { return trips_pulse + trips_maxon; }
uint32_t guard_crit_cycles(void) { return crit_max_cyc; }
