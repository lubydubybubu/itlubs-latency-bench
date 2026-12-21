/* Host stand-in for the STM32H7 HAL/CMSIS, just enough for src/guard.c and
 * src/usbh.c (USB OTG HS host section at the end, simulated by test_usbh.c).
 * Registers are plain memory; test_guard.c interprets them (counters,
 * one-pulse mode, TIM1 outputs, BSRR, pin levels) at every synchronisation
 * point: __DSB/__ISB, PRIMASK/BASEPRI changes and each simulated time step. */
#pragma once
#include <stdint.h>

#define IRQ_HOST_TEST 1

typedef enum {
    SysTick_IRQn = -1,
    TIM1_UP_IRQn = 25,
    TIM2_IRQn = 28,
    TIM6_DAC_IRQn = 54,
    TIM7_IRQn = 55,
} IRQn_Type;

typedef struct {
    volatile uint32_t CR1, CR2, SMCR, DIER, SR, EGR, CCMR1, CCMR2, CCER, CNT, PSC, ARR, RCR, CCR1, CCR2, CCR3, CCR4,
        BDTR;
} TIM_TypeDef;
typedef struct {
    volatile uint32_t MODER, OTYPER, OSPEEDR, PUPDR, IDR, ODR, BSRR, LCKR, AFR[2];
} GPIO_TypeDef;
typedef struct {
    volatile uint32_t CTRL, CYCCNT, LAR;
} DWT_Type;
typedef struct {
    volatile uint32_t DEMCR;
} CoreDebug_Type;

extern TIM_TypeDef fake_tim1, fake_tim6, fake_tim7;
extern GPIO_TypeDef fake_gpiod, fake_gpioe;
extern DWT_Type fake_dwt;
extern CoreDebug_Type fake_coredebug;
#define TIM1 (&fake_tim1)
#define TIM6 (&fake_tim6)
#define TIM7 (&fake_tim7)
#define GPIOA ((GPIO_TypeDef *)0)
#define GPIOD (&fake_gpiod)
#define GPIOE (&fake_gpioe)
#define DWT (&fake_dwt)
#define CoreDebug (&fake_coredebug)

#define TIM_CR1_CEN 0x1u
#define TIM_CR1_URS 0x4u
#define TIM_CR1_OPM 0x8u
#define TIM_SR_UIF 0x1u
#define TIM_DIER_UIE 0x1u
#define TIM_EGR_UG 0x1u
#define TIM_CCER_CC1E 0x1u
#define TIM_CCER_CC2E 0x10u
#define TIM_CCER_CC3E 0x100u
#define TIM_BDTR_OSSI (1u << 10)
#define TIM_BDTR_OSSR (1u << 11)
#define TIM_BDTR_MOE (1u << 15)
#define DWT_CTRL_CYCCNTENA_Msk 0x1u
#define CoreDebug_DEMCR_TRCENA_Msk (1u << 24)

#define GPIO_PIN_0 0x0001u
#define GPIO_PIN_1 0x0002u
#define GPIO_PIN_2 0x0004u
#define GPIO_PIN_4 0x0010u
#define GPIO_PIN_5 0x0020u
#define GPIO_PIN_8 0x0100u
#define GPIO_PIN_9 0x0200u
#define GPIO_PIN_10 0x0400u
#define GPIO_PIN_11 0x0800u
#define GPIO_PIN_12 0x1000u
#define GPIO_PIN_13 0x2000u
#define GPIO_PIN_14 0x4000u
#define GPIO_PIN_15 0x8000u

typedef struct {
    uint32_t Pin, Mode, Pull, Speed, Alternate;
} GPIO_InitTypeDef;
#define GPIO_MODE_AF_PP 0x2u
#define GPIO_NOPULL 0u
#define GPIO_SPEED_FREQ_LOW 0u
#define GPIO_AF1_TIM1 1u
void HAL_GPIO_Init(GPIO_TypeDef *port, GPIO_InitTypeDef *init);

#define __HAL_RCC_TIM1_CLK_ENABLE() ((void)0)
#define __HAL_RCC_TIM6_CLK_ENABLE() ((void)0)
#define __HAL_RCC_TIM7_CLK_ENABLE() ((void)0)

void HAL_NVIC_SetPriority(IRQn_Type irq, uint32_t pre, uint32_t sub);
void HAL_NVIC_EnableIRQ(IRQn_Type irq);
uint32_t NVIC_GetEnableIRQ(IRQn_Type irq);
uint32_t NVIC_GetPriority(IRQn_Type irq);

uint32_t __get_PRIMASK(void);
void __set_PRIMASK(uint32_t v);
void __disable_irq(void);
void __enable_irq(void);
uint32_t __get_BASEPRI(void);
void __set_BASEPRI(uint32_t v);
void __set_BASEPRI_MAX(uint32_t v);
void __DSB(void);
/* guard.c test seam between TIM1 arm-sequence register writes */
void fake_test_point(void);
#define GUARD_TEST_POINT() fake_test_point()
/* guard.c test seam: a fault handler returns to the test instead of halting */
void fake_fault_halt(void) __attribute__((noreturn));
#define GUARD_FAULT_HALT() fake_fault_halt()
void __ISB(void);

/* ---------------------------------------------------------------- USB OTG HS host (usbh.c, test_usbh.c)
 * Register blocks are plain memory at their real offsets inside
 * fake_otg_mem; the HCD functions, USB_ReadPacket and the GRXSTSP pop are
 * implemented by test_usbh.c (the simulated core and device). */
#define __IO volatile
#define __DMB() ((void)0)
typedef enum { HAL_OK = 0, HAL_ERROR = 1 } HAL_StatusTypeDef;
#define DISABLE 0u
#define ENABLE 1u

typedef struct {
    __IO uint32_t GOTGCTL, GOTGINT, GAHBCFG, GUSBCFG, GRSTCTL, GINTSTS, GINTMSK, GRXSTSR, GRXSTSP;
    __IO uint32_t GRXFSIZ, DIEPTXF0_HNPTXFSIZ;
    uint32_t Reserved2C[(0x100 - 0x2C) / 4];
    __IO uint32_t HPTXFSIZ;
} USB_OTG_GlobalTypeDef;
typedef struct {
    __IO uint32_t HCCHAR, HCSPLT, HCINT, HCINTMSK, HCTSIZ, HCDMA, Reserved[2];
} USB_OTG_HostChannelTypeDef;
extern uint32_t fake_otg_mem[0x800 / 4];
#define USB1_OTG_HS_PERIPH_BASE ((uintptr_t)fake_otg_mem)
#define USB1_OTG_HS ((USB_OTG_GlobalTypeDef *)fake_otg_mem)
#define USB_OTG_HOST_PORT_BASE 0x440u
#define USB_OTG_HOST_CHANNEL_BASE 0x500u
#define USB_OTG_HOST_CHANNEL_SIZE 0x20u

#define USB_OTG_GINTSTS_SOF (1u << 3)
#define USB_OTG_GINTSTS_RXFLVL (1u << 4)
#define USB_OTG_GINTSTS_HPRTINT (1u << 24)
#define USB_OTG_GINTSTS_HCINT (1u << 25)
#define USB_OTG_GRXSTSP_EPNUM 0xFu
#define USB_OTG_GRXSTSP_BCNT (0x7FFu << 4)
#define USB_OTG_GRXSTSP_PKTSTS (0xFu << 17)
#define USB_OTG_GRXSTSP_DPID_Pos 15u
#define USB_OTG_GRXSTSP_DPID (0x3u << 15)
#define GRXSTS_PKTSTS_IN 2u
#define GRXSTS_PKTSTS_IN_XFER_COMP 3u
#define GRXSTS_PKTSTS_DATA_TOGGLE_ERR 5u
#define GRXSTS_PKTSTS_CH_HALTED 7u
#define USB_OTG_HCTSIZ_PKTCNT (0x3FFu << 19)
#define USB_OTG_HCCHAR_MC_Pos 20u
#define USB_OTG_HCCHAR_MC (0x3u << 20)
#define USB_OTG_HCCHAR_MC_0 (0x1u << 20)
#define USB_OTG_HCCHAR_CHDIS (1u << 30)
#define USB_OTG_HCCHAR_CHENA (1u << 31)
#define USB_OTG_HPRT_PCDET (1u << 1)
#define USB_OTG_HPRT_PENA (1u << 2)
#define USB_OTG_HPRT_PENCHNG (1u << 3)
#define USB_OTG_HPRT_POCCHNG (1u << 5)
#define USB_OTG_HPRT_PRST (1u << 8)
#define USB_OTG_ULPI_PHY 1u
#define HCD_SPEED_HIGH 0u
#define EP_TYPE_CTRL 0u
#define EP_TYPE_INTR 3u

typedef enum { URB_IDLE = 0, URB_DONE, URB_NOTREADY, URB_NYET, URB_ERROR, URB_STALL } HCD_URBStateTypeDef;
typedef struct {
    uint8_t dev_addr, ch_num, ep_num, ep_is_in, speed, ep_type;
    uint16_t max_packet;
    uint8_t *xfer_buff;
    uint32_t xfer_len, xfer_count;
    uint8_t toggle_in, toggle_out;
    HCD_URBStateTypeDef urb_state;
} HCD_HCTypeDef;
typedef struct {
    uint32_t Host_channels, speed, dma_enable, phy_itface, Sof_enable, low_power_enable, vbus_sensing_enable,
        use_external_vbus;
} HCD_InitTypeDef;
typedef enum { HAL_HCD_STATE_RESET = 0, HAL_HCD_STATE_READY = 1 } HCD_StateTypeDef;
typedef struct {
    USB_OTG_GlobalTypeDef *Instance;
    HCD_InitTypeDef Init;
    HCD_HCTypeDef hc[16];
    volatile HCD_StateTypeDef State;
} HCD_HandleTypeDef;

HAL_StatusTypeDef HAL_HCD_Init(HCD_HandleTypeDef *h);
HAL_StatusTypeDef HAL_HCD_DeInit(HCD_HandleTypeDef *h);
HAL_StatusTypeDef HAL_HCD_Start(HCD_HandleTypeDef *h);
HAL_StatusTypeDef HAL_HCD_Stop(HCD_HandleTypeDef *h);
void HAL_HCD_IRQHandler(HCD_HandleTypeDef *h);
HAL_StatusTypeDef HAL_HCD_HC_Init(HCD_HandleTypeDef *h, uint8_t ch, uint8_t epnum, uint8_t dev_address, uint8_t speed,
                                  uint8_t ep_type, uint16_t mps);
HAL_StatusTypeDef HAL_HCD_HC_Halt(HCD_HandleTypeDef *h, uint8_t ch);
HAL_StatusTypeDef HAL_HCD_HC_SubmitRequest(HCD_HandleTypeDef *h, uint8_t ch, uint8_t direction, uint8_t ep_type,
                                           uint8_t token, uint8_t *pbuff, uint16_t length, uint8_t do_ping);
HCD_URBStateTypeDef HAL_HCD_HC_GetURBState(HCD_HandleTypeDef *h, uint8_t ch);
uint32_t HAL_HCD_HC_GetXferCount(HCD_HandleTypeDef *h, uint8_t ch);
uint32_t HAL_HCD_GetCurrentSpeed(HCD_HandleTypeDef *h);
void HAL_HCD_SOF_Callback(HCD_HandleTypeDef *h);
void HAL_HCD_Connect_Callback(HCD_HandleTypeDef *h);
void HAL_HCD_Disconnect_Callback(HCD_HandleTypeDef *h);
void HAL_HCD_PortEnabled_Callback(HCD_HandleTypeDef *h);
void HAL_HCD_PortDisabled_Callback(HCD_HandleTypeDef *h);
void HAL_HCD_HC_NotifyURBChange_Callback(HCD_HandleTypeDef *h, uint8_t ch, HCD_URBStateTypeDef u);
void HAL_HCD_MspInit(HCD_HandleTypeDef *h);
HAL_StatusTypeDef USB_HC_Halt(const USB_OTG_GlobalTypeDef *USBx, uint8_t hc_num);
HAL_StatusTypeDef USB_FlushTxFifo(USB_OTG_GlobalTypeDef *USBx, uint32_t num);
HAL_StatusTypeDef USB_FlushRxFifo(USB_OTG_GlobalTypeDef *USBx);
void *USB_ReadPacket(const USB_OTG_GlobalTypeDef *USBx, uint8_t *dest, uint16_t len);
/* usbh.c test seam: reading GRXSTSP pops the RX FIFO entry */
uint32_t fake_otg_grxstsp_pop(void);
#define USBH_GRXSTSP_POP() fake_otg_grxstsp_pop()
/* usbh.c test seam: points where test_usbh can make a packet land */
void fake_usbh_point(const char *name);
#define USBH_TEST_POINT(name) fake_usbh_point(name)
