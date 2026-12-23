/* CDC interface for the CONTROL port: received bytes go to the command line
 * buffer in main.c, cdc_write() sends text lines. */
#include "usbd_cdc.h"
#include "cdc_if.h"

extern USBD_HandleTypeDef usbd_ctl;
static uint8_t rx_buf[64];
static uint8_t tx_buf[768]; /* >= CTL_LINE_MAX + 2 (ctl.h) */
static volatile uint8_t dtr; /* host DTR (SET_CONTROL_LINE_STATE wValue bit 0): port open */
static USBD_CDC_LineCodingTypeDef coding = {115200, 0, 0, 8};

static int8_t cdc_init(void)
{
    USBD_CDC_SetTxBuffer(&usbd_ctl, tx_buf, 0);
    USBD_CDC_SetRxBuffer(&usbd_ctl, rx_buf);
    return USBD_OK;
}
/* A close is latched here, in the USB interrupt, at the moment it happens
 * (cmd_port_closed -> cmdq_port_closed): main.c samples dtr only once per
 * pass, and a pass blocked on the CDC can miss a drop and reopen entirely. */
static int8_t cdc_deinit(void)
{
    dtr = 0; /* USB reset / unplug / reconfiguration: the port is closed */
    cmd_port_closed(CMD_CLOSED_USB);
    return USBD_OK;
}
static int8_t cdc_control(uint8_t cmd, uint8_t *pbuf, uint16_t length)
{
    (void)length;
    if (cmd == CDC_SET_LINE_CODING) memcpy(&coding, pbuf, 7);       /* baud is ignored */
    else if (cmd == CDC_GET_LINE_CODING) memcpy(pbuf, &coding, 7);
    else if (cmd == CDC_SET_CONTROL_LINE_STATE) { /* pbuf = setup */
        uint8_t d = (uint8_t)(((USBD_SetupReqTypedef *)(void *)pbuf)->wValue & 1u);
        if (dtr && !d) cmd_port_closed(CMD_CLOSED_PORT); /* falling edge, latched before dtr changes */
        dtr = d;
    }
    return USBD_OK;
}
static int8_t cdc_receive(uint8_t *buf, uint32_t *len)
{
    for (uint32_t i = 0; i < *len; i++) cmd_rx_byte(buf[i]);
    USBD_CDC_SetRxBuffer(&usbd_ctl, rx_buf);
    USBD_CDC_ReceivePacket(&usbd_ctl);
    return USBD_OK;
}
static int8_t cdc_tx_done(uint8_t *buf, uint32_t *len, uint8_t ep)
{
    (void)buf; (void)len; (void)ep;
    return USBD_OK;
}

USBD_CDC_ItfTypeDef cdc_fops = {cdc_init, cdc_deinit, cdc_control, cdc_receive, cdc_tx_done};

int cdc_dtr(void) { return dtr; }

int cdc_busy(void)
{
    USBD_CDC_HandleTypeDef *h = usbd_ctl.pClassData;
    return h == NULL || usbd_ctl.dev_state != USBD_STATE_CONFIGURED || h->TxState != 0;
}

int cdc_write(const char *s, uint16_t n, uint32_t max_wait_ms)
{
    USBD_CDC_HandleTypeDef *h = usbd_ctl.pClassData;
    if (h == NULL || usbd_ctl.dev_state != USBD_STATE_CONFIGURED) return -1;
    uint32_t t0 = HAL_GetTick();
    while (h->TxState != 0) {
        /* host not reading: drop (main.c gives each main-loop pass one budget, txpace.h) */
        if (HAL_GetTick() - t0 >= max_wait_ms) return -1;
    }
    if (n > sizeof(tx_buf)) n = sizeof(tx_buf);
    memcpy(tx_buf, s, n);
    USBD_CDC_SetTxBuffer(&usbd_ctl, tx_buf, n);
    return USBD_CDC_TransmitPacket(&usbd_ctl) == USBD_OK ? 0 : -1;
}
