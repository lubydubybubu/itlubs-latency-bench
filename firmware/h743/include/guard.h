/* Actuator guard (see guard.c): owns SOL_IN, EM IN1/IN2 and MARKER. It
 * implements port_sol, port_em, port_marker and port_guard_pulse (ctl.h). */
#pragma once
#include "stm32h7xx_hal.h"

void guard_init(void);  /* after gpio_init (pins low): hands PE9/11/13 to TIM1 */
void guard_audit(void); /* after every IRQ is configured: no other IRQ at the guard level */
void guard_all_off(void); /* plain stores only: safe from any context, HardFault included */
/* main loop: ERR;cmd=GUARD;reason=pulse|max_on|prio for each trip, and clears
 * the trip latch once reported and every output pin reads low */
void guard_report(void);
uint32_t guard_latched(void);     /* nonzero: drives are refused until guard_report clears it */
uint32_t guard_crit_cycles(void); /* longest PRIMASK section so far, CPU cycles */
