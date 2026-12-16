/* ST USB device library configuration for two device instances:
 * CONTROL = OTG_FS (CDC), HS HID = OTG_HS via ULPI (HID). */
#pragma once
#include "stm32h7xx_hal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define USBD_MAX_NUM_INTERFACES 2U
#define USBD_MAX_NUM_CONFIGURATION 1U
#define USBD_MAX_STR_DESC_SIZ 0x100U
#define USBD_SELF_POWERED 0U
#define USBD_DEBUG_LEVEL 0U
#define USBD_LPM_ENABLED 0U

/* HID on the HS port: 125 us interval (8 kHz) */
#define HID_HS_BINTERVAL 0x01U

#define DEVICE_FS 0
#define DEVICE_HS 1

#define USBD_malloc malloc
#define USBD_free free
#define USBD_memset memset
#define USBD_memcpy memcpy
#define USBD_Delay HAL_Delay

#define USBD_UsrLog(...)
#define USBD_ErrLog(...)
#define USBD_DbgLog(...)
