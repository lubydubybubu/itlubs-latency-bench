/* ch32v305.h - the CH32V305 registers and bits this firmware uses, nothing else.
 *
 * Written for this project (itlubs-latency-bench) from the published WCH CH32FV2x_V3x reference
 * manual (RCC, GPIO, advanced timer, USART, USBHS device chapters), the CH32V30x datasheet
 * (memory map) and the QingKe V4 processor manual (PFIC). Not copied from WCH's EVT headers or
 * any other SDK; names follow the reference manual's register and bit names so the code reads
 * against the manual. Provenance: firmware/refdev/chip/README.md.
 *
 * Copyright (c) 2026-2027 lubydubybubu
 * SPDX-License-Identifier: GPL-3.0-only
 */
#pragma once
#include <stdint.h>

/* ---- memory map (datasheet) ---- */
#define CH_APB2_BASE 0x40010000u

/* ---- RCC (reference manual: reset and clock control, 0x40021000) ---- */
typedef struct {
    volatile uint32_t CTLR;      /* 0x00 clock control */
    volatile uint32_t CFGR0;     /* 0x04 clock configuration 0 */
    volatile uint32_t INTR;      /* 0x08 clock interrupt */
    volatile uint32_t APB2PRSTR; /* 0x0C */
    volatile uint32_t APB1PRSTR; /* 0x10 */
    volatile uint32_t AHBPCENR;  /* 0x14 AHB peripheral clock enable */
    volatile uint32_t APB2PCENR; /* 0x18 APB2 peripheral clock enable */
    volatile uint32_t APB1PCENR; /* 0x1C */
    volatile uint32_t BDCTLR;    /* 0x20 */
    volatile uint32_t RSTSCKR;   /* 0x24 */
    volatile uint32_t AHBRSTR;   /* 0x28 */
    volatile uint32_t CFGR2;     /* 0x2C clock configuration 2 (PREDIV1, USBHS PHY PLL) */
} ch_rcc_t;
#define RCC ((ch_rcc_t *)0x40021000u)

/* RCC_CTLR */
#define RCC_HSEON (1u << 16)
#define RCC_HSERDY (1u << 17)
#define RCC_PLLON (1u << 24)
#define RCC_PLLRDY (1u << 25)
/* RCC_CFGR0 */
#define RCC_SW (3u << 0)             /* system clock switch */
#define RCC_SW_PLL (2u << 0)
#define RCC_SWS (3u << 2)            /* switch status (0b10 << 2 = PLL) */
#define RCC_PPRE1_DIV2 (4u << 8)     /* PPRE1 = 100: HCLK / 2 */
#define RCC_PLLSRC (1u << 16)
#define RCC_PLLSRC_HSE (1u << 16)    /* PLL input from PREDIV1 (HSE path) */
#define RCC_PLLXTPRE (1u << 17)
#define RCC_PLLMULL (0xFu << 18)
#define RCC_PLLMULL18_EXTEN (0x0u << 18) /* PLLMUL = 0000: x18 on the D8C parts */
/* RCC_AHBPCENR */
#define RCC_USBHSEN (1u << 11)
/* RCC_APB2PCENR */
#define RCC_AFIOEN (1u << 0)
#define RCC_IOPAEN (1u << 2)
#define RCC_IOPBEN (1u << 3)
#define RCC_TIM1EN (1u << 11)
#define RCC_USART1EN (1u << 14)

/* ---- GPIO (reference manual: GPIO and alternate function) ---- */
typedef struct {
    volatile uint32_t CFGLR; /* 0x00 port configuration, pins 0-7 */
    volatile uint32_t CFGHR; /* 0x04 port configuration, pins 8-15 */
    volatile uint32_t INDR;  /* 0x08 input data */
    volatile uint32_t OUTDR; /* 0x0C output data */
    volatile uint32_t BSHR;  /* 0x10 set/reset */
    volatile uint32_t BCR;   /* 0x14 reset */
    volatile uint32_t LCKR;  /* 0x18 */
} ch_gpio_t;
#define GPIOA ((ch_gpio_t *)(CH_APB2_BASE + 0x0800u))
#define GPIOB ((ch_gpio_t *)(CH_APB2_BASE + 0x0C00u))

/* ---- TIM1 (reference manual: advanced-control timer) ----
 * 16-bit registers on a 32-bit stride; the upper half of each word is reserved. */
#define CH_R16(name) \
    volatile uint16_t name; \
    uint16_t _pad_##name
typedef struct {
    CH_R16(CTLR1);     /* 0x00 control 1 */
    CH_R16(CTLR2);     /* 0x04 */
    CH_R16(SMCFGR);    /* 0x08 */
    CH_R16(DMAINTENR); /* 0x0C DMA / interrupt enable */
    CH_R16(INTFR);     /* 0x10 interrupt flags (write 0 to clear) */
    CH_R16(SWEVGR);    /* 0x14 software event generation */
    CH_R16(CHCTLR1);   /* 0x18 compare/capture control 1 */
    CH_R16(CHCTLR2);   /* 0x1C */
    CH_R16(CCER);      /* 0x20 compare/capture enable */
    CH_R16(CNT);       /* 0x24 counter */
    CH_R16(PSC);       /* 0x28 prescaler */
    CH_R16(ATRLR);     /* 0x2C auto-reload */
    CH_R16(RPTCR);     /* 0x30 */
    CH_R16(CH1CVR);    /* 0x34 compare/capture 1 */
    CH_R16(CH2CVR);    /* 0x38 compare/capture 2 */
    CH_R16(CH3CVR);    /* 0x3C */
    CH_R16(CH4CVR);    /* 0x40 */
} ch_tim_t;
#define TIM1 ((ch_tim_t *)(CH_APB2_BASE + 0x2C00u))

#define TIM_CEN (1u << 0)   /* CTLR1 */
#define TIM_UIE (1u << 0)   /* DMAINTENR */
#define TIM_CC1IE (1u << 1)
#define TIM_CC2IE (1u << 2)
#define TIM_UIF (1u << 0)   /* INTFR */
#define TIM_CC1IF (1u << 1)
#define TIM_CC2IF (1u << 2)
#define TIM_CC1OF (1u << 9)
#define TIM_CC1E (1u << 0)  /* CCER */
#define TIM_CC1P (1u << 1)
#define TIM_CC1NP (1u << 3)

/* ---- USART1 (reference manual: USART) ---- */
typedef struct {
    CH_R16(STATR); /* 0x00 status */
    CH_R16(DATAR); /* 0x04 data */
    CH_R16(BRR);   /* 0x08 baud rate */
    CH_R16(CTLR1); /* 0x0C control 1 */
    CH_R16(CTLR2); /* 0x10 */
    CH_R16(CTLR3); /* 0x14 */
    CH_R16(GPR);   /* 0x18 */
} ch_usart_t;
#define USART1 ((ch_usart_t *)(CH_APB2_BASE + 0x3800u))

#define USART_STATR_ORE (1u << 3)
#define USART_STATR_RXNE (1u << 5)
#define USART_STATR_TXE (1u << 7)
#define USART_CTLR1_RE (1u << 2)
#define USART_CTLR1_TE (1u << 3)
#define USART_CTLR1_RXNEIE (1u << 5)
#define USART_CTLR1_UE (1u << 13)

/* ---- USBHS device controller (reference manual: USB high-speed controller, device mode) ---- */
typedef struct {
    volatile uint8_t CONTROL;     /* 0x00 R8_USB_CTRL */
    volatile uint8_t HOST_CTRL;   /* 0x01 R8_UHOST_CTRL (PHY suspend control, also in device mode) */
    volatile uint8_t INT_EN;      /* 0x02 R8_USB_INT_EN */
    volatile uint8_t DEV_AD;      /* 0x03 R8_USB_DEV_AD */
    volatile uint16_t FRAME_NO;   /* 0x04 */
    volatile uint8_t SUSPEND;     /* 0x06 */
    uint8_t _res07;
    volatile uint8_t SPEED_TYPE;  /* 0x08 R8_USB_SPEED_TYPE */
    volatile uint8_t MIS_ST;      /* 0x09 R8_USB_MIS_ST */
    volatile uint8_t INT_FG;      /* 0x0A R8_USB_INT_FG (write 1 to clear) */
    volatile uint8_t INT_ST;      /* 0x0B R8_USB_INT_ST */
    volatile uint16_t RX_LEN;     /* 0x0C R16_USB_RX_LEN */
    uint16_t _res0e;
    volatile uint32_t ENDP_CONFIG; /* 0x10 R32_UEP_CONFIG: Tx enables bits 0-15, Rx enables 16-31 */
    volatile uint32_t ENDP_TYPE;  /* 0x14 */
    volatile uint32_t BUF_MODE;   /* 0x18 R32_UEP_BUF_MOD */
    volatile uint32_t UEP0_DMA;   /* 0x1C R32_UEP0_DMA */
    volatile uint32_t UEP_RX_DMA[15]; /* 0x20-0x58 R32_UEPn_RX_DMA, n = 1..15 */
    volatile uint32_t UEP1_TX_DMA; /* 0x5C R32_UEP1_TX_DMA */
    volatile uint32_t UEP2_TX_DMA; /* 0x60 R32_UEP2_TX_DMA */
    volatile uint32_t UEP_TX_DMA_3_15[13]; /* 0x64-0x94 */
    volatile uint16_t UEP0_MAX_LEN; /* 0x98 R16_UEP0_MAX_LEN */
    uint16_t _res9a;
    volatile uint16_t UEP1_MAX_LEN; /* 0x9C R16_UEP1_MAX_LEN */
    uint16_t _res9e;
    volatile uint16_t UEP2_MAX_LEN; /* 0xA0 R16_UEP2_MAX_LEN */
    uint16_t _resa2;
    volatile uint32_t UEP_MAX_LEN_3_15[13]; /* 0xA4-0xD4 */
    volatile uint16_t UEP0_TX_LEN;  /* 0xD8 R16_UEP0_T_LEN */
    volatile uint8_t UEP0_TX_CTRL;  /* 0xDA R8_UEP0_TX_CTRL */
    volatile uint8_t UEP0_RX_CTRL;  /* 0xDB R8_UEP0_RX_CTRL */
    volatile uint16_t UEP1_TX_LEN;  /* 0xDC R16_UEP1_T_LEN */
    volatile uint8_t UEP1_TX_CTRL;  /* 0xDE R8_UEP1_TX_CTRL */
    volatile uint8_t UEP1_RX_CTRL;  /* 0xDF */
    volatile uint16_t UEP2_TX_LEN;  /* 0xE0 R16_UEP2_T_LEN */
    volatile uint8_t UEP2_TX_CTRL;  /* 0xE2 R8_UEP2_TX_CTRL */
    volatile uint8_t UEP2_RX_CTRL;  /* 0xE3 */
} ch_usbhsd_t;
#define USBHSD ((ch_usbhsd_t *)0x40023400u)

/* R8_USB_CTRL */
#define USBHS_UC_DMA_EN (1u << 0)
#define USBHS_UC_CLR_ALL (1u << 1)
#define USBHS_UC_RESET_SIE (1u << 2)
#define USBHS_UC_INT_BUSY (1u << 3) /* auto-NAK while an interrupt flag is pending */
#define USBHS_UC_DEV_PU_EN (1u << 4)
#define USBHS_UC_SPEED_FULL (0u << 5)
#define USBHS_UC_SPEED_HIGH (1u << 5)
/* R8_UHOST_CTRL */
#define USBHS_UH_PHY_SUSPENDM (1u << 4)
/* R8_USB_INT_EN / R8_USB_INT_FG */
#define USBHS_UIE_DETECT (1u << 0) /* bus reset in device mode */
#define USBHS_UIE_TRANSFER (1u << 1)
#define USBHS_UIE_SUSPEND (1u << 2)
#define USBHS_UIE_SETUP_ACT (1u << 5)
#define USBHS_UIF_BUS_RST (1u << 0)
#define USBHS_UIF_TRANSFER (1u << 1)
#define USBHS_UIF_SUSPEND (1u << 2)
#define USBHS_UIF_SETUP_ACT (1u << 5)
/* R8_USB_SPEED_TYPE */
#define USBHS_USB_SPEED_TYPE 0x03u
#define USBHS_USB_SPEED_FULL 0x00u
#define USBHS_USB_SPEED_HIGH 0x01u
#define USBHS_USB_SPEED_LOW 0x02u
/* R8_USB_MIS_ST */
#define USBHS_UMS_SUSPEND (1u << 2)
#define USBHS_UMS_SIE_FREE (1u << 5)
/* R8_USB_INT_ST */
#define USBHS_UIS_ENDP_MASK 0x0Fu
#define USBHS_UIS_TOKEN_MASK 0x30u
#define USBHS_UIS_TOKEN_OUT 0x00u
#define USBHS_UIS_TOKEN_IN 0x20u
#define USBHS_UIS_TOG_OK (1u << 6)
/* R32_UEP_CONFIG */
#define USBHS_UEP0_T_EN (1u << 0)
#define USBHS_UEP1_T_EN (1u << 1)
#define USBHS_UEP2_T_EN (1u << 2)
#define USBHS_UEP0_R_EN (1u << 16)
/* R8_UEPn_TX_CTRL / R8_UEPn_RX_CTRL: response [1:0], toggle [4:3] */
#define USBHS_UEP_T_RES_MASK 0x03u
#define USBHS_UEP_T_RES_ACK 0x00u
#define USBHS_UEP_T_RES_NAK 0x02u
#define USBHS_UEP_T_RES_STALL 0x03u
#define USBHS_UEP_T_TOG_MASK 0x18u
#define USBHS_UEP_T_TOG_DATA0 0x00u
#define USBHS_UEP_T_TOG_DATA1 0x08u
#define USBHS_UEP_R_RES_ACK 0x00u
#define USBHS_UEP_R_RES_NAK 0x02u
#define USBHS_UEP_R_RES_STALL 0x03u
#define USBHS_UEP_R_TOG_DATA1 0x08u

/* ---- interrupt numbers (index in the vector table, startup.S) ---- */
typedef enum {
    TIM1_UP_IRQn = 41,
    TIM1_CC_IRQn = 43,
    USART1_IRQn = 53,
    USBHS_IRQn = 85,
} IRQn_Type;

/* ---- PFIC, the QingKe interrupt controller (processor manual, 0xE000E000) ---- */
typedef struct {
    volatile uint32_t ISR[8];     /* 0x000 */
    volatile uint32_t IPR[8];     /* 0x020 */
    volatile uint32_t ITHRESDR;   /* 0x040 */
    uint32_t _res044[47];
    volatile uint32_t IENR[8];    /* 0x100 interrupt enable set */
    uint32_t _res120[24];
    volatile uint32_t IRER[8];    /* 0x180 interrupt enable clear */
    uint32_t _res1a0[24];
    volatile uint32_t IPSR[8];    /* 0x200 */
    uint32_t _res220[24];
    volatile uint32_t IPRR[8];    /* 0x280 */
    uint32_t _res2a0[24];
    volatile uint32_t IACTR[8];   /* 0x300 */
    uint32_t _res320[56];
    volatile uint8_t IPRIOR[256]; /* 0x400 priority, one byte per interrupt */
} ch_pfic_t;
#define PFIC ((ch_pfic_t *)0xE000E000u)

static inline __attribute__((always_inline)) void NVIC_EnableIRQ(IRQn_Type n)
{
    PFIC->IENR[(uint32_t)n >> 5] = 1u << ((uint32_t)n & 31u);
}

/* The processor manual asks for a fence.i after clearing an enable so that the
 * disable is in effect before the following instructions run. */
static inline __attribute__((always_inline)) void NVIC_DisableIRQ(IRQn_Type n)
{
    PFIC->IRER[(uint32_t)n >> 5] = 1u << ((uint32_t)n & 31u);
    __asm volatile("fence.i");
}

static inline __attribute__((always_inline)) void NVIC_SetPriority(IRQn_Type n, uint8_t prio)
{
    PFIC->IPRIOR[(uint32_t)n] = prio;
}

/* static checks of the layouts above against the reference manual offsets */
_Static_assert(__builtin_offsetof(ch_rcc_t, CFGR2) == 0x2C, "RCC");
_Static_assert(__builtin_offsetof(ch_tim_t, CH2CVR) == 0x38, "TIM");
_Static_assert(__builtin_offsetof(ch_usart_t, CTLR1) == 0x0C, "USART");
_Static_assert(__builtin_offsetof(ch_usbhsd_t, UEP0_DMA) == 0x1C, "USBHS");
_Static_assert(__builtin_offsetof(ch_usbhsd_t, UEP1_TX_DMA) == 0x5C, "USBHS");
_Static_assert(__builtin_offsetof(ch_usbhsd_t, UEP0_MAX_LEN) == 0x98, "USBHS");
_Static_assert(__builtin_offsetof(ch_usbhsd_t, UEP2_TX_CTRL) == 0xE2, "USBHS");
_Static_assert(__builtin_offsetof(ch_pfic_t, IENR) == 0x100, "PFIC");
_Static_assert(__builtin_offsetof(ch_pfic_t, IRER) == 0x180, "PFIC");
_Static_assert(__builtin_offsetof(ch_pfic_t, IPRIOR) == 0x400, "PFIC");
