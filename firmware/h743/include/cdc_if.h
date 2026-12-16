#pragma once
#include <stdint.h>
#include "usbd_cdc.h"
extern USBD_CDC_ItfTypeDef cdc_fops;
int cdc_write(const char *s, uint16_t n);
void cmd_rx_byte(uint8_t c); /* main.c */
