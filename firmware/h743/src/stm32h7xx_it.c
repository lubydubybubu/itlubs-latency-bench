#include "stm32h7xx_hal.h"
#include "timebase.h"
#include "events.h"
#include "board.h"
#include "guard.h"

extern PCD_HandleTypeDef hpcd_fs;
extern PCD_HandleTypeDef hpcd_hs;

void SysTick_Handler(void) { HAL_IncTick(); }
void OTG_FS_IRQHandler(void) { HAL_PCD_IRQHandler(&hpcd_fs); }
extern volatile int hs_host; /* main.c */
void usbh_irq(void);
void OTG_HS_IRQHandler(void)
{
    if (hs_host) usbh_irq(); /* DUT host: report timestamps (usbh.c) */
    else HAL_PCD_IRQHandler(&hpcd_hs);
}

void HardFault_Handler(void)
{
    guard_all_off(); /* the guard IRQs cannot preempt a fault; TIM1 outputs also drop by hardware */
    for (;;) {
    }
}

/* SENSE3, SENSE4, CONTACT, PC_IN and SOL_SENSE: EXTI, stamped with the TIM2 counter on
 * entry (sub-microsecond). TODO: TIM5_CH1 / TIM4_CH1-3 hardware capture. */
static void edge(uint8_t kind, uint8_t ch, GPIO_TypeDef *port, uint16_t pin)
{
    struct event e = {0};
    e.t = tb_now();
    e.kind = kind;
    e.ch = ch;
    e.level = HAL_GPIO_ReadPin(port, pin) == GPIO_PIN_SET;
    __HAL_GPIO_EXTI_CLEAR_IT(pin);
    ev_push(&e);
}

void EXTI0_IRQHandler(void)
{
    if (__HAL_GPIO_EXTI_GET_IT(SENSE3_PIN)) edge(EV_SENSE, 2, SENSE3_PORT, SENSE3_PIN);
}

void EXTI15_10_IRQHandler(void)
{
    if (__HAL_GPIO_EXTI_GET_IT(SENSE4_PIN)) edge(EV_SENSE, 3, SENSE4_PORT, SENSE4_PIN);
    if (__HAL_GPIO_EXTI_GET_IT(CONTACT_PIN)) edge(EV_CONTACT, 0, CONTACT_PORT, CONTACT_PIN);
    if (__HAL_GPIO_EXTI_GET_IT(PCIN_PIN)) edge(EV_PCIN, 0, PCIN_PORT, PCIN_PIN);
    if (__HAL_GPIO_EXTI_GET_IT(SOL_SENSE_PIN)) edge(EV_SOLSENSE, 0, SOL_SENSE_PORT, SOL_SENSE_PIN);
}
