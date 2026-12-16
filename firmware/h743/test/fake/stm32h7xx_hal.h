/* Host stand-in for the STM32H7 HAL/CMSIS, just enough for src/guard.c.
 * Registers are plain memory; test_guard.c interprets them (counters,
 * one-pulse mode, TIM1 outputs, BSRR, pin levels) at every synchronisation
 * point: __DSB/__ISB, PRIMASK/BASEPRI changes and each simulated time step. */
#pragma once
#include <stdint.h>

#define IRQ_HOST_TEST 1

typedef enum {
    SysTick_IRQn = -1,
    TIM1_UP_IRQn = 25,
    TIM2_IRQn = 28,
    TIM6_DAC_IRQn = 54,
    TIM7_IRQn = 55,
} IRQn_Type;

typedef struct {
    volatile uint32_t CR1, CR2, SMCR, DIER, SR, EGR, CCMR1, CCMR2, CCER, CNT, PSC, ARR, RCR, CCR1, CCR2, CCR3, CCR4,
        BDTR;
} TIM_TypeDef;
typedef struct {
    volatile uint32_t MODER, OTYPER, OSPEEDR, PUPDR, IDR, ODR, BSRR, LCKR, AFR[2];
} GPIO_TypeDef;
typedef struct {
    volatile uint32_t CTRL, CYCCNT, LAR;
} DWT_Type;
typedef struct {
    volatile uint32_t DEMCR;
} CoreDebug_Type;

extern TIM_TypeDef fake_tim1, fake_tim6, fake_tim7;
extern GPIO_TypeDef fake_gpiod, fake_gpioe;
extern DWT_Type fake_dwt;
extern CoreDebug_Type fake_coredebug;
#define TIM1 (&fake_tim1)
#define TIM6 (&fake_tim6)
#define TIM7 (&fake_tim7)
#define GPIOA ((GPIO_TypeDef *)0)
#define GPIOD (&fake_gpiod)
#define GPIOE (&fake_gpioe)
#define DWT (&fake_dwt)
#define CoreDebug (&fake_coredebug)

#define TIM_CR1_CEN 0x1u
#define TIM_CR1_URS 0x4u
#define TIM_CR1_OPM 0x8u
#define TIM_SR_UIF 0x1u
#define TIM_DIER_UIE 0x1u
#define TIM_EGR_UG 0x1u
#define TIM_CCER_CC1E 0x1u
#define TIM_CCER_CC2E 0x10u
#define TIM_CCER_CC3E 0x100u
#define TIM_BDTR_OSSI (1u << 10)
#define TIM_BDTR_OSSR (1u << 11)
#define TIM_BDTR_MOE (1u << 15)
#define DWT_CTRL_CYCCNTENA_Msk 0x1u
#define CoreDebug_DEMCR_TRCENA_Msk (1u << 24)

#define GPIO_PIN_0 0x0001u
#define GPIO_PIN_1 0x0002u
#define GPIO_PIN_2 0x0004u
#define GPIO_PIN_4 0x0010u
#define GPIO_PIN_5 0x0020u
#define GPIO_PIN_8 0x0100u
#define GPIO_PIN_9 0x0200u
#define GPIO_PIN_10 0x0400u
#define GPIO_PIN_11 0x0800u
#define GPIO_PIN_12 0x1000u
#define GPIO_PIN_13 0x2000u
#define GPIO_PIN_14 0x4000u
#define GPIO_PIN_15 0x8000u

typedef struct {
    uint32_t Pin, Mode, Pull, Speed, Alternate;
} GPIO_InitTypeDef;
#define GPIO_MODE_AF_PP 0x2u
#define GPIO_NOPULL 0u
#define GPIO_SPEED_FREQ_LOW 0u
#define GPIO_AF1_TIM1 1u
void HAL_GPIO_Init(GPIO_TypeDef *port, GPIO_InitTypeDef *init);

#define __HAL_RCC_TIM1_CLK_ENABLE() ((void)0)
#define __HAL_RCC_TIM6_CLK_ENABLE() ((void)0)
#define __HAL_RCC_TIM7_CLK_ENABLE() ((void)0)

void HAL_NVIC_SetPriority(IRQn_Type irq, uint32_t pre, uint32_t sub);
void HAL_NVIC_EnableIRQ(IRQn_Type irq);
uint32_t NVIC_GetEnableIRQ(IRQn_Type irq);
uint32_t NVIC_GetPriority(IRQn_Type irq);

uint32_t __get_PRIMASK(void);
void __set_PRIMASK(uint32_t v);
void __disable_irq(void);
void __enable_irq(void);
uint32_t __get_BASEPRI(void);
void __set_BASEPRI(uint32_t v);
void __set_BASEPRI_MAX(uint32_t v);
void __DSB(void);
/* guard.c test seam between TIM1 arm-sequence register writes */
void fake_test_point(void);
#define GUARD_TEST_POINT() fake_test_point()
void __ISB(void);
