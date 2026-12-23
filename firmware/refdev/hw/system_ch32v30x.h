/* Clock setup for the v1.0 board (HSE 24 MHz, Y3). Replaces WCH's
 * system_ch32v30x.c, which assumes an 8 MHz crystal. */
#pragma once
#include <stdint.h>

extern uint32_t SystemCoreClock;
void SystemInit(void);
/* 1 = running from the PLL on HSE (144 MHz), 0 = HSE failed (HSI 8 MHz, USB and timing invalid) */
extern volatile uint8_t ref_clock_ok;
