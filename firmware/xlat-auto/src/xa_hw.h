/*
 * xa_hw: board glue of the xlat-itlubs-auto variant (STM32F746G-DISCO / XLAT).
 *
 * Copyright (c) 2027 lubydubybubu
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Pins (Arduino header of the DISCO board):
 *   D5 = PI0 = TIM5_CH4  trigger output, output compare, always open drain: straight onto the
 *                        switch line or pulling a low-side optocoupler LED; low = pressed,
 *                        released = Hi-Z. There is no push-pull mode. A run stops when the
 *                        host is silent for host_timeout_ms (default 3 s).
 *   D6 = PH6             NC hold for SPDT switches (open drain, nc_d6=1, runs only)
 *   A0 = PA0 = TIM5_CH1  sense input, input capture on both edges (hardware timestamp)
 *   D12 = PB14           legacy XLAT sense input (EXTI), still stamped as a fallback
 *   D11 = PB15           legacy XLAT open-drain trigger, mirrored from the CC4 interrupt
 * TIM5 runs at 100 MHz (10 ns) and stamps everything: output edges (by construction),
 * sense edges (capture), USB report completions and SOFs (in the OTG_HS interrupt).
 */
#ifndef XA_HW_H
#define XA_HW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void xa_hw_init(void);                 /* after MX_GPIO_Init: TIM5, D5/A0 alternate functions */
uint32_t xa_now(void);                 /* TIM5 counter */

/* interrupt hooks */
void xa_tim5_irq(void);                /* TIM5_IRQHandler */
void xa_on_sof(void);                  /* HAL_HCD_SOF_Callback */
void xa_urb_arm(uint8_t ch);           /* before an interrupt IN transfer is submitted */
void xa_on_urb_done(uint8_t ch);       /* HAL_HCD_HC_NotifyURBChange_Callback, URB_DONE */
void xa_on_exti(void);                 /* top of HAL_GPIO_EXTI_Callback */

/* stamps of the last completed IN transfer on channel ch: TIM5 ticks and TIM2 microseconds */
uint32_t xa_urb_ts_hr(uint8_t ch);
uint32_t xa_urb_ts_us(uint8_t ch);
/* set by the HID class right before USBH_HID_EventCallback (USB host thread) */
extern volatile uint32_t xa_report_ts_hr;

/* xlat task: every change of the decoded button bit, with the report's TIM5 stamp */
void xa_on_button(uint32_t ts_hr, uint8_t pressed);
bool xa_active(void);                  /* auto run or self test in progress */
/* xlat task, a button change while no run is active: measured from the A0 capture of the hand
 * press (printed and added to the statistics) -> true; false leaves it to the legacy D12 path */
bool xa_manual_edge(uint32_t ts_hr, uint8_t pressed);
/* fault handlers: D5, D6, D11 to high impedance, no HAL/RTOS calls */
void xa_hw_safe_outputs(void);

/* the command task: reads the VCP, handles the auto commands, hands the rest to `legacy`
 * (returns only on reset) */
void xa_task(void (*legacy)(const char *line));
/* ";fw=...;auto=...;<config>;cal..." for the STATE line */
int xa_status_fields(char *buf, size_t n);

#endif /* XA_HW_H */
