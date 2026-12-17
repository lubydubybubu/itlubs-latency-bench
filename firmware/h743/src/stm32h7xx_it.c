#include "stm32h7xx_hal.h"
#include "timebase.h"
#include "events.h"
#include "board.h"
#include "guard.h"

extern PCD_HandleTypeDef hpcd_fs;

void SysTick_Handler(void) { HAL_IncTick(); }
void OTG_FS_IRQHandler(void) { HAL_PCD_IRQHandler(&hpcd_fs); }
void usbh_irq(void);
void OTG_HS_IRQHandler(void) { usbh_irq(); } /* DUT host only: report timestamps (usbh.c) */

/* NMI and fault handlers: guard.c (every actuator output and closer off, then halt) */

/* SOL_SENSE: EXTI, stamped with the TIM2 counter on entry (sub-microsecond).
 * TODO: TIM4_CH4 hardware capture. */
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

void EXTI15_10_IRQHandler(void)
{
    if (__HAL_GPIO_EXTI_GET_IT(SOL_SENSE_PIN)) edge(EV_SOLSENSE, 0, SOL_SENSE_PORT, SOL_SENSE_PIN);
}
