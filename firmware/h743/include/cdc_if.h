#pragma once
#include <stdint.h>
#include "usbd_cdc.h"
extern USBD_CDC_ItfTypeDef cdc_fops;
int cdc_write(const char *s, uint16_t n, uint32_t max_wait_ms); /* waits at most max_wait_ms for a busy CDC */
int cdc_busy(void);
int cdc_dtr(void);  /* host DTR: 1 while the host has the port open (Web Serial, terminals) */ /* a line now would wait (or the port is not configured) */
void cmd_rx_byte(uint8_t c); /* main.c */
/* main.c: the host closed the port (USB interrupt context, = cmdq_port_closed) */
#define CMD_CLOSED_PORT 1u /* = CMDQ_WHY_PORT: DTR fell */
#define CMD_CLOSED_USB 2u  /* = CMDQ_WHY_USB: CDC de-initialized (reset, unplug, reconfiguration) */
void cmd_port_closed(uint8_t why);
