/* STM32H743VIT6 pin map for the itlubs-bench v0.9 / v1.0 / v1.1 board (v1.0 adds REF_TRIG, v1.1 SLIDE).
 * Must match MCU_NETS in hardware/kicad/tools/gen_schematic.py. */
#pragma once
#include "stm32h7xx_hal.h"

/* the closer (one channel since v0.9, J7 "클릭·키 직결"): TMUX1101 SEL, or the
 * photoMOS LED on the isolated option */
#define CTRL_PORT GPIOE
#define CTRL_PIN GPIO_PIN_8

/* timestamp inputs (comparator outputs: HIGH = node below threshold)
 *   SENSE1     PA15   TIM2_CH1 hardware capture (32-bit, 200 MHz): closer node A
 *   MOTION     PA2    TIM2_CH3 hardware capture (sensor MOTION, active low)
 *   SLIDE      PA1    TIM2_CH2 hardware capture (v1.1 J21: sensor jig slide-start contact,
 *                     pulled up on the board; low = contact closed = slide on its home stop)
 *   SOL_SENSE  PD15   EXTI15 (TODO: TIM4_CH4): solenoid drain SW / 4.3, low = drive on */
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
/* v1.0 board: trigger for the built-in reference device (J18 pins 5-6 -> its REF_STIM input),
 * a plain GPIO like CTRL; not driven by this firmware yet (firmware/refdev/README.md) */
#define REF_TRIG_PORT GPIOB
#define REF_TRIG_PIN GPIO_PIN_8

/* USB3300 (DUT host PHY, wired straight to the USB-A DUT port) */
#define ULPI_RST_PORT GPIOE
#define ULPI_RST_PIN GPIO_PIN_2 /* USB3300 RESET (active high) */
