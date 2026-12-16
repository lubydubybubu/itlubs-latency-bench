/* STM32H743VIT6 pin map for the itlubs-bench v0.8 board.
 * Must match MCU_NETS in hardware/kicad/tools/gen_schematic.py. */
#pragma once
#include "stm32h7xx_hal.h"

/* closers (TMUX1101 SEL, or photoMOS LED on the isolated option) */
#define NCLOSER 4
#define CTRL_PORT GPIOE
static const uint16_t CTRL_PIN[NCLOSER] = {GPIO_PIN_8, GPIO_PIN_10, GPIO_PIN_12, GPIO_PIN_15};

/* timestamp inputs (comparator outputs: HIGH = node below threshold)
 *   SENSE1, SENSE2  PA15 / PA1   TIM2_CH1 / CH2 hardware capture (32-bit, 200 MHz)
 *   MOTION          PA2          TIM2_CH3 hardware capture (sensor MOTION, active low)
 *   SENSE3          PA0          EXTI0, stamped with TIM2->CNT (TODO: TIM5_CH1 capture)
 *   SENSE4          PD14         EXTI14 (TODO: TIM4_CH3 capture slaved to TIM2)
 *   CONTACT         PD12         EXTI12 (TODO: TIM4_CH1)
 *   PC_IN           PD13         EXTI13 (TODO: TIM4_CH2)
 *   SOL_SENSE       PD15         EXTI15 (TODO: TIM4_CH4): solenoid drain SW / 4.3, low = drive on */
#define SENSE3_PORT GPIOA
#define SENSE3_PIN GPIO_PIN_0
#define SENSE4_PORT GPIOD
#define SENSE4_PIN GPIO_PIN_14
#define CONTACT_PORT GPIOD
#define CONTACT_PIN GPIO_PIN_12
#define PCIN_PORT GPIOD
#define PCIN_PIN GPIO_PIN_13
#define SOL_SENSE_PORT GPIOD
#define SOL_SENSE_PIN GPIO_PIN_15

/* outputs */
#define MARKER_PORT GPIOD
#define MARKER_PIN GPIO_PIN_8
#define LED_PORT GPIOE
#define LED_PIN GPIO_PIN_1
#define EM_PORT GPIOE /* DRV8871 IN1 = PE9, IN2 = PE11 (TIM1_CH1/CH2 for PWM later) */
#define EM_IN1_PIN GPIO_PIN_9
#define EM_IN2_PIN GPIO_PIN_11
#define SOL_PORT GPIOE /* solenoid gate command SOL_IN = PE13 (TIM1_CH3), high = solenoid on */
#define SOL_IN_PIN GPIO_PIN_13

/* HS port routing (FSUSB42: SEL low = HSD1 = HS HID, high = HSD2 = DUT host; OE active low) */
#define HS_PORT GPIOE
#define HS_SEL_PIN GPIO_PIN_4
#define HS_OE_PIN GPIO_PIN_5
#define ULPI_RST_PIN GPIO_PIN_2 /* GPIOE, USB3300 RESET (active high) */
