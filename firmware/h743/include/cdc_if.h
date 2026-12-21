#pragma once
#include <stdint.h>
#include "usbd_cdc.h"
extern USBD_CDC_ItfTypeDef cdc_fops;
int cdc_write(const char *s, uint16_t n, uint32_t max_wait_ms); /* waits at most max_wait_ms for a busy CDC */
int cdc_busy(void); /* a line now would wait (or the port is not configured) */
void cmd_rx_byte(uint8_t c); /* main.c */
