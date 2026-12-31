/* SystemInit for the v1.0 board: HSE 24 MHz -> PREDIV1 /3 = 8 MHz -> PLL x18
 * = 144 MHz SYSCLK, HCLK = PCLK2 = 144 MHz (TIM1, USART1), PCLK1 = 72 MHz.
 * USBHS PHY PLL reference from HSE: 24 MHz / 6 = 4 MHz (CKREF 4 MHz).
 * Check both dividers against the CH32FV2x_V3x reference manual (RCC_CFGR2)
 * at bring-up (hardware/README.md 2.9.5 step 1); 24 / 3 = 8 MHz with CKREF
 * 8 MHz is the other legal USBHS choice. */
#include "ch32v305.h"
#include "clock.h"

uint32_t SystemCoreClock = 8000000u;
volatile uint8_t ref_clock_ok;

#define CFGR2_PREDIV1_DIV3 0x00000002u  /* PREDIV1[3:0] = 2: /3, PREDIV1SRC = 0: HSE */
#define CFGR2_USBHS_DIV6 (5u << 24)     /* USBHSDIV[26:24] = 5: /6 */
#define CFGR2_USBHS_SRC_HSE (0u << 27)
#define CFGR2_USBHS_CKREF_4M (1u << 28)
#define CFGR2_USBHS_PLL_ALIVE (1u << 30)
#define CFGR2_USB48M_PHY (1u << 31)

void SystemInit(void)
{
    /* plain RISC-V interrupt entry: no hardware prologue (HPE) and no
     * nesting. The handlers use GCC's standard interrupt attribute (the
     * xPack / upstream GCC has no "WCH-Interrupt-fast"), and all ISRs share
     * one priority so they never preempt each other (engine.h). */
    __asm volatile("csrw 0x804, %0" ::"r"(0));

    /* back to the RCC reset state (reference manual reset values) */
    RCC->CTLR |= 0x00000001u;
    RCC->CFGR0 &= 0xF0FF0000u;
    RCC->CTLR &= 0xFEF6FFFFu;
    RCC->CTLR &= 0xFFFBFFFFu;
    RCC->CFGR0 &= 0xFF00FFFFu;
    RCC->CTLR &= 0xEBFFFFFFu;
    RCC->INTR = 0x00FF0000u;
    RCC->CFGR2 = 0x00000000u;

    RCC->CTLR |= RCC_HSEON;
    uint32_t n = 0;
    while (!(RCC->CTLR & RCC_HSERDY) && ++n < 0x10000u) {
    }
    if (!(RCC->CTLR & RCC_HSERDY)) return; /* stays on HSI 8 MHz; main() reports it */

    RCC->CFGR0 |= RCC_PPRE1_DIV2; /* HPRE = PPRE2 = /1 */
    RCC->CFGR2 = CFGR2_PREDIV1_DIV3 | CFGR2_USBHS_DIV6 | CFGR2_USBHS_SRC_HSE | CFGR2_USBHS_CKREF_4M |
                 CFGR2_USBHS_PLL_ALIVE | CFGR2_USB48M_PHY;
    RCC->CFGR0 &= ~(RCC_PLLSRC | RCC_PLLXTPRE | RCC_PLLMULL);
    RCC->CFGR0 |= RCC_PLLSRC_HSE | RCC_PLLMULL18_EXTEN; /* PREDIV1 output x 18 */
    RCC->CTLR |= RCC_PLLON;
    while (!(RCC->CTLR & RCC_PLLRDY)) {
    }
    RCC->CFGR0 = (RCC->CFGR0 & ~RCC_SW) | RCC_SW_PLL;
    while ((RCC->CFGR0 & RCC_SWS) != 0x08u) {
    }
    SystemCoreClock = 144000000u;
    ref_clock_ok = 1;
}
