/* Interrupt priorities and the critical section used everywhere outside
 * guard.c. One place, so the guard's exclusive top level cannot drift.
 *
 *   0  IRQ_PRIO_GUARD    TIM1 update, TIM6, TIM7 (guard.c). Nothing else.
 *   1  IRQ_PRIO_CAPTURE  TIM2 (timestamp capture, epoch)
 *   2  IRQ_PRIO_EXTI     EXTI0, EXTI15_10 (edge timestamps)
 *   3  IRQ_PRIO_USBH     OTG_HS in DUT host mode (report timestamps, usbh.c):
 *                        below EXTI so a long USB handler never delays an
 *                        edge stamp; EXTI handlers are a few hundred ns
 *   5  OTG_HS in HS HID device mode, 6 OTG_FS (usbd_conf.c), 15 SysTick
 *
 * NVIC_PRIORITYGROUP_4 (HAL_Init): all four bits are preemption priority, so
 * a guard IRQ preempts any handler and any code under irq_mask_save().
 *
 * irq_mask_save() raises BASEPRI to IRQ_PRIO_CAPTURE: it masks capture, EXTI,
 * USB and SysTick (every producer of shared data), never the guard. Only
 * guard.c uses PRIMASK, for a few register accesses (see guard.c). */
#pragma once
#include <stdint.h>

#ifndef IRQ_PRIO_GUARD
#define IRQ_PRIO_GUARD 0u
#endif
#ifndef IRQ_PRIO_CAPTURE
#define IRQ_PRIO_CAPTURE 1u
#endif
#define IRQ_PRIO_EXTI 2u
#define IRQ_PRIO_USBH 3u

#ifndef IRQ_NVIC_PRIO_BITS
#define IRQ_NVIC_PRIO_BITS 4u /* __NVIC_PRIO_BITS on the STM32H7 */
#endif
/* BASEPRI value that masks every priority >= IRQ_PRIO_CAPTURE */
#define IRQ_BASEPRI_MASK (IRQ_PRIO_CAPTURE << (8u - IRQ_NVIC_PRIO_BITS))

#if !defined(IRQ_HOST_TEST) && defined(__arm__)
#include "stm32h7xx.h"
#endif

/* Nests: BASEPRI_MAX only ever raises the mask; restore puts the old one back. */
static inline uint32_t irq_mask_save(void)
{
    uint32_t old = __get_BASEPRI();
    __set_BASEPRI_MAX(IRQ_BASEPRI_MASK);
    __ISB();
    return old;
}

static inline void irq_mask_restore(uint32_t old) { __set_BASEPRI(old); }
