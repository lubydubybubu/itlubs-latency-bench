/* USART1 baud rate setting. Portable (test_cmd checks it).
 *
 * BRR holds 16 x USARTDIV (mantissa << 4 | 4-bit fraction), so for 16x
 * oversampling BRR = PCLK2 / baud, rounded (CH32FV2x_V3x RM, USART baud
 * rate generation). 921600 at PCLK2 = 144 MHz: BRR 156 (0x009C), 923077
 * baud (+0.16 %). If HSE fails the chip stays on HSI 8 MHz, where 921600
 * cannot be made (BRR 9 = 888889, -3.5 %); the console then runs at
 * 115200 (BRR 69 = 115942, +0.64 %) and the boot line says so. */
#pragma once
#include <stdint.h>

#define REF_UART_BAUD 921600u
#define REF_UART_BAUD_FALLBACK 115200u
#define REF_UART_MAX_ERR_PPM 20000u /* 2 %: above this the baud rate is not usable */

static inline uint16_t ref_uart_brr(uint32_t pclk, uint32_t baud) { return (uint16_t)((pclk + baud / 2u) / baud); }

/* actual baud rate of a BRR value, and its error in ppm (absolute) */
static inline uint32_t ref_uart_actual(uint32_t pclk, uint16_t brr) { return brr ? (pclk + brr / 2u) / brr : 0; }
static inline uint32_t ref_uart_err_ppm(uint32_t pclk, uint32_t baud)
{
    uint32_t a = ref_uart_actual(pclk, ref_uart_brr(pclk, baud));
    uint32_t d = a > baud ? a - baud : baud - a;
    return (uint32_t)((uint64_t)d * 1000000u / baud);
}

/* the console rate for this PCLK2: 921600 when it is within tolerance, else 115200 */
static inline uint32_t ref_uart_baud_for(uint32_t pclk)
{
    return ref_uart_err_ppm(pclk, REF_UART_BAUD) <= REF_UART_MAX_ERR_PPM ? REF_UART_BAUD : REF_UART_BAUD_FALLBACK;
}
