/* TIM2: free-running 32-bit counter at 200 MHz, extended to 64 bits, with
 * input capture on CH1 (SENSE1), CH2 (SLIDE, board v1.1) and CH3 (MOTION), both edges. Capture latches the
 * counter in hardware at the edge, so interrupt latency does not matter. */
#include "timebase.h"
#include "events.h"
#include "stm32h7xx_hal.h"
#include "irq.h"
#include "slide.h"

_Static_assert(SLIDE_SR_CC2IF == TIM_SR_CC2IF && SLIDE_SR_CC2OF == TIM_SR_CC2OF, "TIMx_SR bits (slide.h)");

static TIM_HandleTypeDef htim2;
static volatile uint32_t hi;
/* SLIDE level after the last captured edge, from the capture sequence (both edges alternate),
 * seeded by a pin read before the channel starts (tb_slide_level); slide_capture() keeps it */
static struct slide_cap slide_cap;

/* A captured or read value belongs to the next epoch when an overflow is
 * pending and the value is from the lower half (taken after the wrap). */
static uint64_t extend_locked(uint32_t v)
{
    uint32_t h = hi;
    if ((TIM2->SR & TIM_SR_UIF) && v < 0x80000000u) h++;
    return ((uint64_t)h << 32) | v;
}

uint64_t tb_extend(uint32_t v)
{
    uint32_t m = irq_mask_save(); /* masks TIM2 (epoch), not the guard */
    uint64_t r = extend_locked(v);
    irq_mask_restore(m);
    return r;
}

uint64_t tb_now(void)
{
    uint32_t m = irq_mask_save();
    uint64_t r = extend_locked(TIM2->CNT);
    irq_mask_restore(m);
    return r;
}

void tb_init(void)
{
    GPIO_InitTypeDef g = {0};
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_TIM2_CLK_ENABLE();
    g.Pin = GPIO_PIN_15 | GPIO_PIN_1 | GPIO_PIN_2; /* TIM2_CH1 SENSE1, CH2 SLIDE (v1.1), CH3 MOTION */
    g.Mode = GPIO_MODE_AF_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    g.Alternate = GPIO_AF1_TIM2;
    HAL_GPIO_Init(GPIOA, &g);

    htim2.Instance = TIM2;
    htim2.Init.Prescaler = 0; /* timer kernel clock 200 MHz (APB1 100 MHz x2) */
    htim2.Init.CounterMode = TIM_COUNTERMODE_UP;
    htim2.Init.Period = 0xFFFFFFFFu;
    htim2.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
    htim2.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
    HAL_TIM_IC_Init(&htim2);

    TIM_IC_InitTypeDef ic = {0};
    ic.ICPolarity = TIM_INPUTCHANNELPOLARITY_BOTHEDGE;
    ic.ICSelection = TIM_ICSELECTION_DIRECTTI;
    ic.ICPrescaler = TIM_ICPSC_DIV1;
    ic.ICFilter = 0; /* comparator output is clean; add filtering only if needed */
    HAL_TIM_IC_ConfigChannel(&htim2, &ic, TIM_CHANNEL_1);
    HAL_TIM_IC_ConfigChannel(&htim2, &ic, TIM_CHANNEL_2); /* SLIDE: contact bounce is filtered in slide.c */
    HAL_TIM_IC_ConfigChannel(&htim2, &ic, TIM_CHANNEL_3);

    /* below the guard only: capture latches in hardware, and the epoch only
     * needs the handler within half a wrap (10.7 s) */
    HAL_NVIC_SetPriority(TIM2_IRQn, IRQ_PRIO_CAPTURE, 0);
    HAL_NVIC_EnableIRQ(TIM2_IRQn);
    __HAL_TIM_ENABLE_IT(&htim2, TIM_IT_UPDATE);
    HAL_TIM_IC_Start_IT(&htim2, TIM_CHANNEL_1);
    slide_cap.level = HAL_GPIO_ReadPin(GPIOA, GPIO_PIN_1) == GPIO_PIN_SET;
    slide_cap.carry = 0;
    TIM2->SR = ~TIM_SR_CC2OF;
    HAL_TIM_IC_Start_IT(&htim2, TIM_CHANNEL_2);
    HAL_TIM_IC_Start_IT(&htim2, TIM_CHANNEL_3);
}

static void capture(uint8_t kind, uint8_t ch, uint32_t ccr, uint16_t pin)
{
    struct event e = {0};
    e.t = extend_locked(ccr);
    e.kind = kind;
    e.ch = ch;
    e.level = HAL_GPIO_ReadPin(GPIOA, pin) == GPIO_PIN_SET; /* HIGH = node below threshold */
    ev_push(&e);
}

int tb_slide_level(void) { return slide_cap.level; }

static uint32_t cap_ccr2(void) { return TIM2->CCR2; }
static uint32_t cap_sr(void) { return TIM2->SR; }
static void cap_clear_of(void) { TIM2->SR = ~TIM_SR_CC2OF; }
static int cap_pin(void) { return HAL_GPIO_ReadPin(GPIOA, GPIO_PIN_1) == GPIO_PIN_SET; }
static const struct slide_cap_io cap_io = {cap_ccr2, cap_sr, cap_clear_of, cap_pin};

/* SLIDE (sensor jig slide-start contact): slide_capture() (slide.h) reads CCR2, then SR again, and
 * marks the edge ambiguous (event ch = 1) on CC2OF in either SR read, on a carried overcapture, or
 * on a level that disagrees with the pin with no newer capture pending. Host test: test_slide. */
static void capture_slide(uint32_t sr)
{
    struct event e = {0};
    uint32_t ccr;
    uint8_t lvl;
    int ovr = slide_capture(&slide_cap, sr, &cap_io, &ccr, &lvl);
    e.t = extend_locked(ccr);
    e.kind = EV_SLIDE;
    e.ch = (uint8_t)ovr;
    e.level = lvl;
    ev_push(&e);
}

/* Register-level handler: the HAL dispatcher would add latency and clear
 * flags in an order that loses the overflow/capture relation. */
void TIM2_IRQHandler(void)
{
    uint32_t sr = TIM2->SR;
    if (sr & TIM_SR_CC1IF) capture(EV_SENSE, 0, TIM2->CCR1, GPIO_PIN_15);
    if (sr & TIM_SR_CC2IF) capture_slide(sr);
    if (sr & TIM_SR_CC3IF) capture(EV_MOTION, 0, TIM2->CCR3, GPIO_PIN_2);
    if (sr & TIM_SR_UIF) {
        TIM2->SR = ~TIM_SR_UIF;
        hi++;
    }
}
