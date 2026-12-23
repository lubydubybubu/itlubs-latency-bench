/* TIM1: free-running 144 MHz time base extended to 64 bits, CH1 input
 * capture of REF_STIM (both edges, PA8), CH2 output compare (no pin) for
 * the added delay. TIM1_UP and TIM1_CC share one service routine that
 * handles captures before the update, so a capture is always resolved
 * against a consistent "now" (tclock.h). */
#include "app.h"
#include "ch32v30x.h"
#include "tclock.h"

static volatile uint32_t ovf;
volatile uint32_t g_last_edge_ms;
volatile uint8_t g_any_edge;

#define MARGIN_TICKS (2u * REF_TICKS_PER_US) /* closer than this: busy-wait instead of a compare */

uint64_t ticks_now_isr(void)
{
    uint32_t o = ovf;
    uint16_t c = TIM1->CNT;
    int uif = (TIM1->INTFR & TIM_UIF) != 0;
    return tclock_extend(o, c, uif);
}

uint64_t ticks_now(void)
{
    irq_off();
    uint64_t t = ticks_now_isr();
    irq_on();
    return t;
}

static void schedule(uint64_t next)
{
    TIM1->DMAINTENR &= (uint16_t)~TIM_CC2IE;
    if (next == UINT64_MAX) return;
    TIM1->CH2CVR = (uint16_t)next; /* matches every wrap until it is due; stim_release re-checks */
    TIM1->INTFR = (uint16_t)~TIM_CC2IF;
    TIM1->DMAINTENR |= TIM_CC2IE;
}

void stim_release(uint64_t now)
{
    for (;;) {
        uint64_t next;
        ref_release_due(&g_eng, now, &next);
        for (uint8_t i = 0; i < REF_NEP; i++) usbd_kick(i);
        if (next == UINT64_MAX) {
            schedule(next);
            return;
        }
        now = ticks_now_isr();
        if (next > now + MARGIN_TICKS) {
            schedule(next);
            return;
        }
        while ((now = ticks_now_isr()) < next) { /* due within 2 us: wait for it exactly */
        }
    }
}

static void tim1_service(void)
{
    uint16_t sr = TIM1->INTFR;
    if (sr & (TIM_CC1IF | TIM_CC1OF)) {
        uint16_t ccr = TIM1->CH1CVR; /* clears CC1IF */
        uint8_t flags = 0;
        if (TIM1->INTFR & TIM_CC1OF) { /* a capture was overwritten: an edge pair went by unseen */
            TIM1->INTFR = (uint16_t)~TIM_CC1OF;
            flags |= REF_VF_LATE;
        }
        uint64_t now = ticks_now_isr();
        if (tclock_age(now, ccr) > 0x8000u) flags |= REF_VF_LATE;
        uint8_t pressed = !(GPIOA->INDR & (1u << PIN_STIM));
        ref_edge(&g_eng, tclock_back(now, ccr), pressed, flags);
        g_last_edge_ms = (uint32_t)(now / (REF_TICKS_PER_US * 1000u));
        g_any_edge = 1;
        stim_release(now);
    }
    if (sr & TIM_CC2IF) {
        TIM1->INTFR = (uint16_t)~TIM_CC2IF;
        stim_release(ticks_now_isr());
    }
    if (sr & TIM_UIF) {
        TIM1->INTFR = (uint16_t)~TIM_UIF;
        ovf++;
    }
}

void TIM1_UP_IRQHandler(void) __attribute__((interrupt));
void TIM1_CC_IRQHandler(void) __attribute__((interrupt));
void TIM1_UP_IRQHandler(void) { tim1_service(); }
void TIM1_CC_IRQHandler(void) { tim1_service(); }

void stim_init(void)
{
    RCC->APB2PCENR |= RCC_TIM1EN | RCC_IOPAEN;
    /* PA8: floating input (10k pull-up on the board) */
    GPIOA->CFGHR = (GPIOA->CFGHR & ~(0xFu << ((PIN_STIM - 8u) * 4u))) | (0x4u << ((PIN_STIM - 8u) * 4u));

    TIM1->CTLR1 = 0;
    TIM1->PSC = 0;          /* 144 MHz */
    TIM1->ATRLR = 0xFFFF;
    /* CH1: input on TI1, filter fCK_INT N=8 (56 ns of glitch rejection; a
     * constant 8-tick delay in every stamp); CH2: frozen output compare */
    TIM1->CHCTLR1 = (uint16_t)(0x0001u | (0x3u << 4));
    TIM1->CCER = TIM_CC1E | TIM_CC1P | TIM_CC1NP; /* both edges (TIM_ICPolarity_BothEdge) */
    TIM1->SWEVGR = 1;       /* load PSC */
    TIM1->INTFR = 0;
    TIM1->DMAINTENR = TIM_UIE | TIM_CC1IE;
    NVIC_SetPriority(TIM1_UP_IRQn, IRQ_PRIO);
    NVIC_SetPriority(TIM1_CC_IRQn, IRQ_PRIO);
    NVIC_EnableIRQ(TIM1_UP_IRQn);
    NVIC_EnableIRQ(TIM1_CC_IRQn);
    TIM1->CTLR1 = TIM_CEN;
}
