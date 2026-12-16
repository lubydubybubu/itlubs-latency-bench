/* USB descriptors for the two device ports. VID 0x1209 is pid.codes (open
 * hardware); the PIDs below are placeholders until one is requested. */
#include "usbd_desc.h"
#include "usbd_core.h"

#define VID 0x1209
#define PID_CTL 0x0001 /* placeholder */
#define PID_HID 0x0002 /* placeholder */
#define LANGID 0x0409

static uint8_t str_buf[USBD_MAX_STR_DESC_SIZ];

#define DEV_DESC(name, pid, cls)                                                                   \
    static uint8_t name[USB_LEN_DEV_DESC] __attribute__((aligned(4))) = {                         \
        0x12, USB_DESC_TYPE_DEVICE, 0x00, 0x02, cls, 0x00, 0x00, USB_MAX_EP0_SIZE, LOBYTE(VID),    \
        HIBYTE(VID), LOBYTE(pid), HIBYTE(pid), 0x00, 0x01, USBD_IDX_MFC_STR, USBD_IDX_PRODUCT_STR, \
        USBD_IDX_SERIAL_STR, USBD_MAX_NUM_CONFIGURATION}

DEV_DESC(ctl_dev, PID_CTL, 0x02); /* CDC class at device level */
DEV_DESC(hid_dev, PID_HID, 0x00);

static uint8_t langid[USB_LEN_LANGID_STR_DESC] __attribute__((aligned(4))) = {
    USB_LEN_LANGID_STR_DESC, USB_DESC_TYPE_STRING, LOBYTE(LANGID), HIBYTE(LANGID)};

static uint8_t *str(const char *s, uint16_t *len)
{
    USBD_GetString((uint8_t *)s, str_buf, len);
    return str_buf;
}

static uint8_t *ctl_device(USBD_SpeedTypeDef sp, uint16_t *len) { (void)sp; *len = sizeof(ctl_dev); return ctl_dev; }
static uint8_t *hid_device(USBD_SpeedTypeDef sp, uint16_t *len) { (void)sp; *len = sizeof(hid_dev); return hid_dev; }
static uint8_t *lang(USBD_SpeedTypeDef sp, uint16_t *len) { (void)sp; *len = sizeof(langid); return langid; }
static uint8_t *mfr(USBD_SpeedTypeDef sp, uint16_t *len) { (void)sp; return str("itlubs", len); }
static uint8_t *ctl_product(USBD_SpeedTypeDef sp, uint16_t *len) { (void)sp; return str("itlubs-bench v0.8 CONTROL", len); }
static uint8_t *hid_product(USBD_SpeedTypeDef sp, uint16_t *len) { (void)sp; return str("itlubs-bench v0.8 HS HID", len); }
static uint8_t *serial(USBD_SpeedTypeDef sp, uint16_t *len) { (void)sp; return str("0001", len); }
static uint8_t *config(USBD_SpeedTypeDef sp, uint16_t *len) { (void)sp; return str("default", len); }
static uint8_t *iface(USBD_SpeedTypeDef sp, uint16_t *len) { (void)sp; return str("itlubs-bench", len); }

USBD_DescriptorsTypeDef CTL_Desc = {ctl_device, lang, mfr, ctl_product, serial, config, iface};
USBD_DescriptorsTypeDef HID_Desc = {hid_device, lang, mfr, hid_product, serial, config, iface};
