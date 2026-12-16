/* Low-level glue between the ST USB device library and the H7 PCD driver for
 * both cores: OTG_FS (CONTROL, internal FS PHY) and OTG_HS (HS HID, ULPI). */
#include "usbd_conf.h"
#include "usbd_core.h"
#include "timebase.h"
#include "events.h"

PCD_HandleTypeDef hpcd_fs;
PCD_HandleTypeDef hpcd_hs;

/* ------------------------------------------------------------ MSP */
static void gpio_af(GPIO_TypeDef *port, uint32_t pins, uint32_t af)
{
    GPIO_InitTypeDef g = {0};
    g.Pin = pins;
    g.Mode = GPIO_MODE_AF_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    g.Alternate = af;
    HAL_GPIO_Init(port, &g);
}

/* OTG_HS + ULPI pins, clocks and NVIC, shared by the HS HID device (PCD) and
 * the DUT host (HCD, usbh.c): one OTG_HS core, one role at a time. */
void ulpi_msp_init(uint32_t irq_prio)
{
    /* ULPI: CK PA5, D0 PA3, D1 PB0, D2 PB1, D3 PB10, D4 PB11, D5 PB12,
     * D6 PB13, D7 PB5, STP PC0, DIR PC2_C, NXT PC3_C (AF10) */
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    /* PC2_C / PC3_C reach the digital pads only with the analog switches closed */
    HAL_SYSCFG_AnalogSwitchConfig(SYSCFG_SWITCH_PC2 | SYSCFG_SWITCH_PC3,
                                  SYSCFG_SWITCH_PC2_CLOSE | SYSCFG_SWITCH_PC3_CLOSE);
    gpio_af(GPIOA, GPIO_PIN_3 | GPIO_PIN_5, GPIO_AF10_OTG2_HS);
    gpio_af(GPIOB, GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_5 | GPIO_PIN_10 | GPIO_PIN_11 | GPIO_PIN_12 | GPIO_PIN_13,
            GPIO_AF10_OTG2_HS);
    gpio_af(GPIOC, GPIO_PIN_0 | GPIO_PIN_2 | GPIO_PIN_3, GPIO_AF10_OTG2_HS);
    __HAL_RCC_USB1_OTG_HS_CLK_ENABLE();
    __HAL_RCC_USB1_OTG_HS_ULPI_CLK_ENABLE();
    HAL_NVIC_SetPriority(OTG_HS_IRQn, irq_prio, 0);
    HAL_NVIC_EnableIRQ(OTG_HS_IRQn);
}

void HAL_PCD_MspInit(PCD_HandleTypeDef *hpcd)
{
    if (hpcd->Instance == USB2_OTG_FS) {
        __HAL_RCC_GPIOA_CLK_ENABLE();
        gpio_af(GPIOA, GPIO_PIN_11 | GPIO_PIN_12, GPIO_AF10_OTG1_FS);
        __HAL_RCC_USB2_OTG_FS_CLK_ENABLE();
        HAL_NVIC_SetPriority(OTG_FS_IRQn, 6, 0);
        HAL_NVIC_EnableIRQ(OTG_FS_IRQn);
    } else {
        ulpi_msp_init(5); /* HS HID device; host mode uses IRQ_PRIO_USBH (usbh.c) */
    }
}

/* ------------------------------------------------------------ PCD -> USBD */
void HAL_PCD_SetupStageCallback(PCD_HandleTypeDef *h) { USBD_LL_SetupStage(h->pData, (uint8_t *)h->Setup); }
void HAL_PCD_DataOutStageCallback(PCD_HandleTypeDef *h, uint8_t ep) { USBD_LL_DataOutStage(h->pData, ep, h->OUT_ep[ep].xfer_buff); }
void HAL_PCD_DataInStageCallback(PCD_HandleTypeDef *h, uint8_t ep)
{
    /* Board-generated HID report: the IN transfer just completed, i.e. the
     * PC's host controller has fetched it. This is the reference time for
     * the PC-path (sensor/OS/game) measurements. */
    if (h == &hpcd_hs && ep == 1) {
        struct event e = {0};
        e.t = tb_now();
        e.kind = EV_HID;
        ev_push(&e);
    }
    USBD_LL_DataInStage(h->pData, ep, h->IN_ep[ep].xfer_buff);
}
void HAL_PCD_SOFCallback(PCD_HandleTypeDef *h) { USBD_LL_SOF(h->pData); }
void HAL_PCD_ResetCallback(PCD_HandleTypeDef *h)
{
    USBD_LL_SetSpeed(h->pData, h->Init.speed == PCD_SPEED_HIGH ? USBD_SPEED_HIGH : USBD_SPEED_FULL);
    USBD_LL_Reset(h->pData);
}
void HAL_PCD_SuspendCallback(PCD_HandleTypeDef *h) { USBD_LL_Suspend(h->pData); }
void HAL_PCD_ResumeCallback(PCD_HandleTypeDef *h) { USBD_LL_Resume(h->pData); }
void HAL_PCD_ISOOUTIncompleteCallback(PCD_HandleTypeDef *h, uint8_t ep) { USBD_LL_IsoOUTIncomplete(h->pData, ep); }
void HAL_PCD_ISOINIncompleteCallback(PCD_HandleTypeDef *h, uint8_t ep) { USBD_LL_IsoINIncomplete(h->pData, ep); }
void HAL_PCD_ConnectCallback(PCD_HandleTypeDef *h) { USBD_LL_DevConnected(h->pData); }
void HAL_PCD_DisconnectCallback(PCD_HandleTypeDef *h) { USBD_LL_DevDisconnected(h->pData); }

/* ------------------------------------------------------------ USBD LL */
USBD_StatusTypeDef USBD_LL_Init(USBD_HandleTypeDef *pdev)
{
    PCD_HandleTypeDef *h = pdev->id == DEVICE_FS ? &hpcd_fs : &hpcd_hs;
    h->pData = pdev;
    pdev->pData = h;
    h->Init.dev_endpoints = 9;
    h->Init.dma_enable = DISABLE;
    h->Init.Sof_enable = DISABLE;
    h->Init.low_power_enable = DISABLE;
    h->Init.lpm_enable = DISABLE;
    h->Init.battery_charging_enable = DISABLE;
    h->Init.vbus_sensing_enable = DISABLE; /* VBUS is not wired to the OTG VBUS pins */
    h->Init.use_dedicated_ep1 = DISABLE;
    if (pdev->id == DEVICE_FS) {
        h->Instance = USB2_OTG_FS;
        h->Init.speed = PCD_SPEED_FULL;
        h->Init.phy_itface = PCD_PHY_EMBEDDED;
        if (HAL_PCD_Init(h) != HAL_OK) return USBD_FAIL;
        HAL_PCDEx_SetRxFiFo(h, 0x80);
        HAL_PCDEx_SetTxFiFo(h, 0, 0x40);
        HAL_PCDEx_SetTxFiFo(h, 1, 0x80); /* CDC data IN */
        HAL_PCDEx_SetTxFiFo(h, 2, 0x10); /* CDC notification */
    } else {
        h->Instance = USB1_OTG_HS;
        h->Init.speed = PCD_SPEED_HIGH;
        h->Init.phy_itface = USB_OTG_ULPI_PHY;
        if (HAL_PCD_Init(h) != HAL_OK) return USBD_FAIL;
        HAL_PCDEx_SetRxFiFo(h, 0x200);
        HAL_PCDEx_SetTxFiFo(h, 0, 0x80);
        HAL_PCDEx_SetTxFiFo(h, 1, 0x40); /* HID IN */
    }
    return USBD_OK;
}

static USBD_StatusTypeDef st(HAL_StatusTypeDef s) { return s == HAL_OK ? USBD_OK : s == HAL_BUSY ? USBD_BUSY : USBD_FAIL; }

USBD_StatusTypeDef USBD_LL_DeInit(USBD_HandleTypeDef *pdev) { return st(HAL_PCD_DeInit(pdev->pData)); }
USBD_StatusTypeDef USBD_LL_Start(USBD_HandleTypeDef *pdev) { return st(HAL_PCD_Start(pdev->pData)); }
USBD_StatusTypeDef USBD_LL_Stop(USBD_HandleTypeDef *pdev) { return st(HAL_PCD_Stop(pdev->pData)); }
USBD_StatusTypeDef USBD_LL_OpenEP(USBD_HandleTypeDef *pdev, uint8_t ep, uint8_t type, uint16_t mps)
{
    return st(HAL_PCD_EP_Open(pdev->pData, ep, mps, type));
}
USBD_StatusTypeDef USBD_LL_CloseEP(USBD_HandleTypeDef *pdev, uint8_t ep) { return st(HAL_PCD_EP_Close(pdev->pData, ep)); }
USBD_StatusTypeDef USBD_LL_FlushEP(USBD_HandleTypeDef *pdev, uint8_t ep) { return st(HAL_PCD_EP_Flush(pdev->pData, ep)); }
USBD_StatusTypeDef USBD_LL_StallEP(USBD_HandleTypeDef *pdev, uint8_t ep) { return st(HAL_PCD_EP_SetStall(pdev->pData, ep)); }
USBD_StatusTypeDef USBD_LL_ClearStallEP(USBD_HandleTypeDef *pdev, uint8_t ep) { return st(HAL_PCD_EP_ClrStall(pdev->pData, ep)); }
uint8_t USBD_LL_IsStallEP(USBD_HandleTypeDef *pdev, uint8_t ep)
{
    PCD_HandleTypeDef *h = pdev->pData;
    return (ep & 0x80) ? h->IN_ep[ep & 0x7F].is_stall : h->OUT_ep[ep & 0x7F].is_stall;
}
USBD_StatusTypeDef USBD_LL_SetUSBAddress(USBD_HandleTypeDef *pdev, uint8_t addr) { return st(HAL_PCD_SetAddress(pdev->pData, addr)); }
USBD_StatusTypeDef USBD_LL_Transmit(USBD_HandleTypeDef *pdev, uint8_t ep, uint8_t *buf, uint32_t len)
{
    return st(HAL_PCD_EP_Transmit(pdev->pData, ep, buf, len));
}
USBD_StatusTypeDef USBD_LL_PrepareReceive(USBD_HandleTypeDef *pdev, uint8_t ep, uint8_t *buf, uint32_t len)
{
    return st(HAL_PCD_EP_Receive(pdev->pData, ep, buf, len));
}
uint32_t USBD_LL_GetRxDataSize(USBD_HandleTypeDef *pdev, uint8_t ep) { return HAL_PCD_EP_GetRxCount(pdev->pData, ep); }
void USBD_LL_Delay(uint32_t ms) { HAL_Delay(ms); }
