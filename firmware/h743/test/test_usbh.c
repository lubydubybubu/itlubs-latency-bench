/* Register-level host test for the DUT host capture: src/usbh.c and
 * src/hidparse.c linked unchanged against fake/stm32h7xx_hal.h.
 * Build and run: make -C firmware/h743/test
 *
 * The simulator below is the OTG_HS core, HAL HCD and the device:
 *   - RX FIFO: a queue of GRXSTSP entries (DATA packet with its bytes, IN
 *     transfer completed marker); GINTSTS.RXFLVL follows the queue. Reading
 *     GRXSTSP (the USBH_GRXSTSP_POP seam) pops an entry, USB_ReadPacket reads
 *     its bytes. Popping the transfer-completed marker raises the channel's
 *     XFRC (GINTSTS.HCINT), as the core does; a test can also raise XFRC
 *     together with the DATA packet (both pending at one IRQ entry).
 *   - HAL_HCD_IRQHandler: the order of the real HAL (stm32h7xx_hal_hcd.c):
 *     SOF, then channel interrupts (XFRC -> URB_DONE callback, then the IN
 *     toggle flips), then RXFLVL if it is unmasked (one entry, HAL's
 *     HCD_RXQLVL_IRQHandler).
 *   - Test points: HAL entry, after SOF, between reading HCINT and each
 *     channel callback, after HCINT, and the USBH_TEST_POINT seams in usbh.c
 *     (after the entry drain, inside the pipe completion, before a pipe is
 *     armed, after HAL returns). The sweep makes a device packet land at
 *     each of them. Physical: the device answers only an armed request (an
 *     IN token was sent and no packet has answered it yet), so a packet
 *     released at a point where nothing is armed lands at the first armed
 *     point after it. Raw: it lands right there, whatever the state.
 *   - TIM2: tb_now() advances 10 ticks per call; a test can make a DATA
 *     packet arrive right after the k-th call (a preemption between the
 *     timer read and the next instruction), which is when "never early"
 *     can break.
 *   - The device: answers the enumeration control transfers from canned
 *     descriptors; SET_PROTOCOL(boot) can be made to STALL.
 *
 *   ./test_usbh                         all groups
 *   ./test_usbh stamp|order|drop|interleave|sweep|boot   one group
 *   TEST_USBH_V=1 ./test_usbh sweep     list every sweep case */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ctl.h"
#include "stm32h7xx_hal.h"
#include "timebase.h"
#include "usbh.h"

extern HCD_HandleTypeDef hhcd;
/* weak: lets this test link against an older usbh.c (to show it fails there) */
__attribute__((weak)) uint32_t usbh_resync(void) { return 0; }

/* ------------------------------------------------------------ test plumbing */
static int n_ok;
static char log_buf[16384];
#define CHECK(cond, ...)                                                                            \
    do {                                                                                            \
        if (!(cond)) {                                                                              \
            fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond);                         \
            fprintf(stderr, __VA_ARGS__);                                                           \
            fprintf(stderr, "\n  log: %s\n", log_buf);                                              \
            exit(1);                                                                                \
        }                                                                                           \
    } while (0)

int out(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (strlen(log_buf) + strlen(line) + 2 < sizeof log_buf) {
        strcat(log_buf, line);
        strcat(log_buf, "|");
    }
    return 0;
}
uint64_t ms_to_ticks(uint32_t ms) { return (uint64_t)ms * (TB_HZ / 1000u); }
void ulpi_msp_init(uint32_t prio) { (void)prio; }
static uint32_t basepri;
uint32_t __get_BASEPRI(void) { return basepri; }
void __set_BASEPRI(uint32_t v) { basepri = v; }
void __set_BASEPRI_MAX(uint32_t v)
{
    if (!basepri || v < basepri) basepri = v;
}
void __ISB(void) {}

/* ------------------------------------------------------------ TIM2 */
static uint64_t clk;
static int tb_calls, arrive_at_call; /* arrive_at_call: k-th tb_now call, 0 = none */
static uint64_t t_arrival;
static void arrive(void);
uint64_t tb_now(void)
{
    uint64_t t = clk;
    clk += 10;
    if (arrive_at_call && ++tb_calls == arrive_at_call) {
        t_arrival = t + 1; /* the packet lands right after this timer read */
        arrive();
    }
    return t;
}

/* ------------------------------------------------------------ OTG core: RX FIFO, channels */
uint32_t fake_otg_mem[0x800 / 4];
#define HPRT_REG fake_otg_mem[0x440 / 4]
struct rxe {
    uint32_t st;
    uint8_t raise; /* transfer-completed marker: popping it raises XFRC */
    uint8_t d[64];
};
static struct rxe rxq[64];
static int rxq_h, rxq_t;
static struct rxe rx_cur;
static uint32_t rx_cur_off;
static uint32_t xfrc_pending; /* channel bit mask */
static int xfrc_on_marker = 1;

static void gint_update(void)
{
    uint32_t g = USB1_OTG_HS->GINTSTS & ~(USB_OTG_GINTSTS_RXFLVL | USB_OTG_GINTSTS_HCINT);
    if (rxq_h != rxq_t) g |= USB_OTG_GINTSTS_RXFLVL;
    if (xfrc_pending) g |= USB_OTG_GINTSTS_HCINT;
    USB1_OTG_HS->GINTSTS = g;
}

static void rx_push(uint32_t ch, uint32_t pktsts, const uint8_t *d, uint32_t n)
{
    struct rxe *e = &rxq[rxq_h++ % 64];
    e->st = ch | n << 4 | pktsts << 17;
    e->raise = (uint8_t)xfrc_on_marker;
    if (n) memcpy(e->d, d, n);
    gint_update();
}

uint32_t fake_otg_grxstsp_pop(void)
{
    CHECK(rxq_h != rxq_t, "GRXSTSP read with the RX FIFO empty");
    rx_cur = rxq[rxq_t++ % 64];
    rx_cur_off = 0;
    if (((rx_cur.st >> 17) & 0xF) == GRXSTS_PKTSTS_IN_XFER_COMP && rx_cur.raise)
        xfrc_pending |= 1u << (rx_cur.st & 0xF);
    gint_update();
    return rx_cur.st;
}

void *USB_ReadPacket(const USB_OTG_GlobalTypeDef *USBx, uint8_t *dest, uint16_t len)
{
    (void)USBx;
    CHECK(rx_cur_off + len <= ((rx_cur.st >> 4) & 0x7FF), "FIFO over-read");
    memcpy(dest, rx_cur.d + rx_cur_off, len);
    rx_cur_off += len;
    return dest + len;
}

/* ------------------------------------------------------------ HAL HCD */
static uint32_t speed = 0; /* HCD speed of the attached device (0 = HS) */
static int submits[16];
static int armed[16]; /* interrupt IN request out, no packet has answered it yet */
static void tpoint(const char *where);
void fake_usbh_point(const char *name) { tpoint(name); }
static void dev_control(uint8_t ch, uint8_t dir, uint8_t token, uint8_t *buf, uint16_t len);

HAL_StatusTypeDef HAL_HCD_Init(HCD_HandleTypeDef *h)
{
    HAL_HCD_MspInit(h);
    h->State = HAL_HCD_STATE_READY;
    return HAL_OK;
}
HAL_StatusTypeDef HAL_HCD_DeInit(HCD_HandleTypeDef *h)
{
    h->State = HAL_HCD_STATE_RESET;
    return HAL_OK;
}
HAL_StatusTypeDef HAL_HCD_Start(HCD_HandleTypeDef *h)
{
    h->Instance->GINTMSK = USB_OTG_GINTSTS_SOF | USB_OTG_GINTSTS_RXFLVL | USB_OTG_GINTSTS_HCINT | USB_OTG_GINTSTS_HPRTINT;
    return HAL_OK;
}
HAL_StatusTypeDef HAL_HCD_Stop(HCD_HandleTypeDef *h)
{
    h->Instance->GINTMSK = 0;
    return HAL_OK;
}
HAL_StatusTypeDef HAL_HCD_HC_Init(HCD_HandleTypeDef *h, uint8_t ch, uint8_t epnum, uint8_t dev_address, uint8_t spd,
                                  uint8_t ep_type, uint16_t mps)
{
    HCD_HCTypeDef *c = &h->hc[ch];
    memset(c, 0, sizeof *c);
    c->ch_num = ch, c->ep_num = epnum & 0x7F, c->ep_is_in = (epnum & 0x80) != 0;
    c->dev_addr = dev_address, c->speed = spd, c->ep_type = ep_type, c->max_packet = mps;
    return HAL_OK;
}
HAL_StatusTypeDef HAL_HCD_HC_Halt(HCD_HandleTypeDef *h, uint8_t ch)
{
    (void)h, (void)ch;
    return HAL_OK;
}
HAL_StatusTypeDef HAL_HCD_HC_SubmitRequest(HCD_HandleTypeDef *h, uint8_t ch, uint8_t direction, uint8_t ep_type,
                                           uint8_t token, uint8_t *pbuff, uint16_t length, uint8_t do_ping)
{
    (void)do_ping;
    HCD_HCTypeDef *c = &h->hc[ch];
    c->ep_is_in = direction;
    c->xfer_buff = pbuff;
    c->xfer_len = length;
    c->xfer_count = 0;
    c->urb_state = URB_IDLE;
    submits[ch]++;
    if (ep_type == EP_TYPE_INTR) armed[ch] = 1;
    /* one packet per request: PKTCNT 1, so a full packet completes it */
    USB_OTG_HostChannelTypeDef *r =
        (USB_OTG_HostChannelTypeDef *)(USB1_OTG_HS_PERIPH_BASE + USB_OTG_HOST_CHANNEL_BASE + ch * USB_OTG_HOST_CHANNEL_SIZE);
    r->HCTSIZ = 0;
    r->HCCHAR = USB_OTG_HCCHAR_CHENA;
    if (ep_type == EP_TYPE_CTRL) dev_control(ch, direction, token, pbuff, length);
    return HAL_OK;
}
HCD_URBStateTypeDef HAL_HCD_HC_GetURBState(HCD_HandleTypeDef *h, uint8_t ch) { return h->hc[ch].urb_state; }
uint32_t HAL_HCD_HC_GetXferCount(HCD_HandleTypeDef *h, uint8_t ch) { return h->hc[ch].xfer_count; }
uint32_t HAL_HCD_GetCurrentSpeed(HCD_HandleTypeDef *h)
{
    (void)h;
    return speed;
}

/* HAL's HCD_RXQLVL_IRQHandler: one entry */
static void hal_rxqlvl(HCD_HandleTypeDef *h)
{
    uint32_t st = fake_otg_grxstsp_pop();
    uint32_t ch = st & 0xF, bcnt = (st >> 4) & 0x7FF, pktsts = (st >> 17) & 0xF;
    if (pktsts != GRXSTS_PKTSTS_IN || !bcnt || !h->hc[ch].xfer_buff) return;
    if (h->hc[ch].xfer_count + bcnt <= h->hc[ch].xfer_len) {
        USB_ReadPacket(h->Instance, h->hc[ch].xfer_buff, (uint16_t)bcnt);
        h->hc[ch].xfer_buff += bcnt;
        h->hc[ch].xfer_count += bcnt;
    } else {
        h->hc[ch].urb_state = URB_ERROR; /* not notified: HAL leaves it there */
    }
}

/* HAL_HCD_IRQHandler order: SOF, channel interrupts, then RXFLVL */
void HAL_HCD_IRQHandler(HCD_HandleTypeDef *h)
{
    USB_OTG_GlobalTypeDef *g = h->Instance;
    tpoint("hal_entry");
    if (!(g->GINTSTS & g->GINTMSK)) return;
    if (g->GINTSTS & g->GINTMSK & USB_OTG_GINTSTS_SOF) {
        HAL_HCD_SOF_Callback(h);
        g->GINTSTS &= ~USB_OTG_GINTSTS_SOF;
    }
    tpoint("hal_after_sof");
    if (g->GINTSTS & g->GINTMSK & USB_OTG_GINTSTS_HCINT) {
        uint32_t m = xfrc_pending;
        xfrc_pending = 0;
        gint_update();
        for (uint8_t ch = 0; ch < 16; ch++) {
            if (!(m & (1u << ch))) continue;
            tpoint("hal_hcint_read");
            h->hc[ch].urb_state = URB_DONE;
            HAL_HCD_HC_NotifyURBChange_Callback(h, ch, URB_DONE);
            h->hc[ch].toggle_in ^= 1u;
        }
    }
    tpoint("hal_after_hcint");
    if (g->GINTSTS & g->GINTMSK & USB_OTG_GINTSTS_RXFLVL) {
        g->GINTMSK &= ~USB_OTG_GINTSTS_RXFLVL;
        hal_rxqlvl(h);
        g->GINTMSK |= USB_OTG_GINTSTS_RXFLVL;
    }
}

/* the NVIC: the OTG_HS IRQ runs while anything unmasked is pending */
static void irq_run(int max)
{
    for (int i = 0; i < max && (USB1_OTG_HS->GINTSTS & USB1_OTG_HS->GINTMSK); i++) usbh_irq();
}

/* ------------------------------------------------------------ the device */
#define CH_INT0 2u /* usbh.c: first interrupt IN channel */
static const uint8_t dev_desc[18] = {18, 1, 0x00, 0x02, 0, 0, 0, 64, 0x34, 0x12, 0x78, 0x56, 0, 1, 0, 0, 0, 1};
/* boot mouse report descriptor (HID 1.11 E.10) */
static const uint8_t rd_mouse[] = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x01, 0xA1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03,
    0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x02, 0x81, 0x06,
    0xC0, 0xC0};
/* vendor-only report descriptor: nothing usable */
static const uint8_t rd_vendor[] = {0x06, 0x00, 0xFF, 0x09, 0x01, 0xA1, 0x01, 0x15, 0x00, 0x26, 0xFF, 0x00,
                                    0x75, 0x08, 0x95, 0x08, 0x09, 0x01, 0x81, 0x02, 0xC0};
/* boot keyboard report descriptor (HID 1.11 E.6) */
static const uint8_t rd_kbd[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x06, 0x75, 0x08,
    0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xC0};

struct dif {
    uint8_t subclass, protocol;
    const uint8_t *rd;
    uint16_t rd_len;
};
static struct dif difs[2];
static int ndif;
static int boot_stall;   /* SET_PROTOCOL(boot) STALLs */
static int boot_set[2];  /* SET_PROTOCOL(boot) accepted, per interface */
static uint8_t cfg_desc[128];
static uint16_t cfg_len;
static uint8_t setup_pkt[8];

static void build_cfg(void)
{
    uint8_t *p = cfg_desc;
    p += 9;
    for (int i = 0; i < ndif; i++) {
        const uint8_t ifd[9] = {9, 4, (uint8_t)i, 0, 1, 3, difs[i].subclass, difs[i].protocol, 0};
        const uint8_t hid[9] = {9, 0x21, 0x11, 0x01, 0, 1, 0x22, (uint8_t)difs[i].rd_len, (uint8_t)(difs[i].rd_len >> 8)};
        const uint8_t ep[7] = {7, 5, (uint8_t)(0x81 + i), 3, 8, 0, 1};
        memcpy(p, ifd, 9), p += 9;
        memcpy(p, hid, 9), p += 9;
        memcpy(p, ep, 7), p += 7;
    }
    cfg_len = (uint16_t)(p - cfg_desc);
    const uint8_t c[9] = {9, 2, (uint8_t)cfg_len, (uint8_t)(cfg_len >> 8), (uint8_t)ndif, 1, 0, 0x80, 50};
    memcpy(cfg_desc, c, 9);
}

static void reply(HCD_HCTypeDef *c, const uint8_t *d, uint16_t n)
{
    if (n > c->xfer_len) n = (uint16_t)c->xfer_len;
    memcpy(c->xfer_buff, d, n);
    c->xfer_count = n;
    c->urb_state = URB_DONE;
}

/* control transfers complete at once (the main loop polls the URB state) */
static void dev_control(uint8_t ch, uint8_t dir, uint8_t token, uint8_t *buf, uint16_t len)
{
    HCD_HCTypeDef *c = &hhcd.hc[ch];
    if (!dir && token == 0) { /* SETUP */
        memcpy(setup_pkt, buf, 8);
        c->urb_state = URB_DONE;
        return;
    }
    uint8_t rt = setup_pkt[0], req = setup_pkt[1];
    uint16_t val = (uint16_t)(setup_pkt[2] | setup_pkt[3] << 8), idx = (uint16_t)(setup_pkt[4] | setup_pkt[5] << 8);
    if (dir && len) { /* IN data stage */
        if (rt == 0x80 && req == 6 && val == 0x0100) reply(c, dev_desc, 18);
        else if (rt == 0x80 && req == 6 && val == 0x0200) reply(c, cfg_desc, cfg_len);
        else if (rt == 0x81 && req == 6 && val == 0x2200 && idx < ndif) reply(c, difs[idx].rd, difs[idx].rd_len);
        else c->urb_state = URB_STALL;
        return;
    }
    /* status stage */
    if (rt == 0x21 && req == 0x0B && val == 0) { /* SET_PROTOCOL boot */
        if (boot_stall) {
            c->urb_state = URB_STALL;
            return;
        }
        if (idx < 2) boot_set[idx] = 1;
    }
    c->urb_state = URB_DONE;
}

/* ------------------------------------------------------------ device packets released at test points */
struct dpkt {
    uint8_t d[8];
    uint32_t n;
};
static struct dpkt dq[8]; /* the device's next packets for CH_INT0, in order */
static int dq_n, dq_released;
static int tp_n, tp_inject_at, tp_physical, tp_early;
static const char *tp_inject_where;
static char tp_hit[64]; /* where the release happened */
static uint32_t resync0;

static void tp_reset(void)
{
    dq_n = dq_released = 0;
    tp_n = tp_inject_at = 0;
    tp_physical = tp_early = 1;
    tp_inject_where = 0;
    tp_hit[0] = 0;
    resync0 = usbh_resync();
}

/* a packet answers the request: DATA, then the transfer-completed marker;
 * early: XFRC is pending at once (both seen by the next IRQ entry) */
static void deliver(uint32_t ch, const struct dpkt *k)
{
    int keep = xfrc_on_marker;
    xfrc_on_marker = !tp_early;
    rx_push(ch, GRXSTS_PKTSTS_IN, k->d, k->n);
    rx_push(ch, GRXSTS_PKTSTS_IN_XFER_COMP, 0, 0);
    xfrc_on_marker = keep;
    if (tp_early) {
        xfrc_pending |= 1u << ch;
        gint_update();
    }
    armed[ch] = 0;
}

static void dev_service(void)
{
    while (dq_released && dq_n && (!tp_physical || armed[CH_INT0])) {
        deliver(CH_INT0, &dq[0]);
        memmove(dq, dq + 1, (size_t)--dq_n * sizeof dq[0]);
        dq_released--;
    }
}

static void tpoint(const char *where)
{
    tp_n++;
    if (dq_n > dq_released &&
        ((tp_inject_at && tp_n == tp_inject_at) || (tp_inject_where && !strcmp(where, tp_inject_where)))) {
        dq_released = dq_n;
        tp_inject_at = 0;
        tp_inject_where = 0;
        snprintf(tp_hit, sizeof tp_hit, "%s#%d", where, tp_n);
    }
    dev_service();
}

static void dev_queue(uint8_t id)
{
    struct dpkt *k = &dq[dq_n++];
    k->n = 3; /* 3-byte boot mouse report: buttons, X, Y */
    k->d[0] = id, k->d[1] = (uint8_t)(id + 1), k->d[2] = (uint8_t)(id + 2);
}

/* ------------------------------------------------------------ scenario helpers */
static uint64_t now_ms;
static uint32_t lost0; /* usbh_lost() is cumulative */
#define LOST() (usbh_lost() - lost0)
static void reset_all(void)
{
    lost0 = usbh_lost();
    memset(fake_otg_mem, 0, sizeof fake_otg_mem);
    rxq_h = rxq_t = 0;
    xfrc_pending = 0;
    xfrc_on_marker = 1;
    clk = 1000;
    tb_calls = arrive_at_call = 0;
    t_arrival = 0;
    log_buf[0] = 0;
    boot_stall = 0;
    memset(boot_set, 0, sizeof boot_set);
    memset(submits, 0, sizeof submits);
    memset(armed, 0, sizeof armed);
    tp_reset();
    speed = 0;
    now_ms = 0;
    struct usbh_rpt r;
    while (usbh_pop(&r)) {
    }
}

/* attach and run the main loop until the state machine settles */
static void attach(void)
{
    build_cfg();
    usbh_stop();
    usbh_start();
    HAL_HCD_Connect_Callback(&hhcd);
    int was_reset = 0;
    for (int i = 0; i < 2000; i++) {
        now_ms++;
        usbh_poll(ms_to_ticks((uint32_t)now_ms));
        if (HPRT_REG & USB_OTG_HPRT_PRST) was_reset = 1;
        else if (was_reset) {
            was_reset = 0;
            HAL_HCD_PortEnabled_Callback(&hhcd);
        }
        const struct usbh_info *in = usbh_info();
        if (in->state == USBH_RUN || in->state == USBH_ERROR) break;
    }
}

static uint8_t pkt[8];
static int pkt_ch = CH_INT0;
static int pkt_xfrc_early;
/* a report arrives at the core: DATA packet, then the transfer-completed marker */
static void arrive(void)
{
    rx_push((uint32_t)pkt_ch, GRXSTS_PKTSTS_IN, pkt, sizeof pkt);
    rx_push((uint32_t)pkt_ch, GRXSTS_PKTSTS_IN_XFER_COMP, 0, 0);
    if (pkt_xfrc_early) {
        xfrc_on_marker = 0;
        xfrc_pending |= 1u << pkt_ch;
        gint_update();
    }
}

/* a SOF interrupt: the pipe's next request goes out when it is due */
static void sof(void)
{
    USB1_OTG_HS->GINTSTS |= USB_OTG_GINTSTS_SOF;
    irq_run(8);
}

static void start_mouse(void)
{
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse};
    attach();
    CHECK(usbh_info()->state == USBH_RUN, "mouse not configured");
    CHECK(submits[CH_INT0] == 1, "interrupt IN not submitted (%d)", submits[CH_INT0]);
}

/* ------------------------------------------------------------ groups */

/* #1: the report stamp is never earlier than the DATA packet, wherever the
 * packet lands relative to the timer reads of the handler (k = after the
 * k-th tb_now call of an IRQ that was raised by SOF) */
static void stamp(void)
{
    for (int k = 1; k <= 6; k++) {
        start_mouse();
        pkt[0] = 1, pkt[1] = 5, pkt[2] = 0xFB;
        pkt_xfrc_early = 0;
        tb_calls = 0;
        arrive_at_call = k;
        USB1_OTG_HS->GINTSTS |= USB_OTG_GINTSTS_SOF; /* the IRQ is raised for a SOF */
        usbh_irq();
        if (!t_arrival) { /* the handler read the timer fewer than k times: packet after it */
            arrive_at_call = 0;
            t_arrival = clk;
            arrive();
        }
        arrive_at_call = 0;
        irq_run(8);
        struct usbh_rpt r;
        CHECK(usbh_pop(&r), "k=%d: no report", k);
        CHECK(r.len == 8 && r.data[1] == 5 && !r.gap, "k=%d: report len %u gap %u", k, r.len, r.gap);
        CHECK(r.t >= t_arrival, "k=%d: stamp %llu earlier than the packet %llu", k, (unsigned long long)r.t,
              (unsigned long long)t_arrival);
        CHECK(r.t - t_arrival <= 200, "k=%d: stamp %llu ticks after the packet", k,
              (unsigned long long)(r.t - t_arrival));
        CHECK(LOST() == 0, "k=%d: lost %lu", k, (unsigned long)LOST());
        n_ok++;
    }
}

/* #2: XFRC and RXFLVL pending at the same IRQ entry: the report is kept */
static void order(void)
{
    start_mouse();
    pkt[0] = 2, pkt[1] = 0x10, pkt[2] = 0x20;
    pkt_xfrc_early = 1;
    t_arrival = clk;
    arrive();
    CHECK((USB1_OTG_HS->GINTSTS & (USB_OTG_GINTSTS_HCINT | USB_OTG_GINTSTS_RXFLVL)) ==
              (USB_OTG_GINTSTS_HCINT | USB_OTG_GINTSTS_RXFLVL),
          "setup: both pending");
    irq_run(8);
    struct usbh_rpt r;
    CHECK(usbh_pop(&r), "report dropped when XFRC and RXFLVL were pending together");
    CHECK(r.len == 8 && r.data[0] == 2 && r.data[1] == 0x10 && r.data[2] == 0x20 && r.t >= t_arrival,
          "report len %u data %02x %02x %02x", r.len, r.data[0], r.data[1], r.data[2]);
    CHECK(!usbh_pop(&r), "extra report");
    CHECK(LOST() == 0, "lost %lu", (unsigned long)LOST());
    sof();
    CHECK(submits[CH_INT0] == 2, "not resubmitted (%d)", submits[CH_INT0]);
    /* and the next report on the resubmitted request is normal */
    pkt_xfrc_early = 0;
    xfrc_on_marker = 1;
    pkt[1] = 0x11;
    arrive();
    irq_run(8);
    CHECK(usbh_pop(&r) && r.data[1] == 0x11 && !r.gap, "second report");
    n_ok++;
}

/* #2: a DATA packet no request waited for (babble / a stale request) is
 * its own report, never merged into the request's report, and counted as
 * out of step; a packet the host cannot keep (its channel has no pipe) is
 * counted as a loss (flag 4 via the gap of the next report), never dropped
 * silently */
static void drop(void)
{
    start_mouse();
    pkt_xfrc_early = 0;
    pkt[1] = 1;
    arrive();
    irq_run(8);
    struct usbh_rpt r;
    CHECK(usbh_pop(&r) && !r.gap && r.data[1] == 1, "first report");
    sof();
    CHECK(submits[CH_INT0] == 2, "not resubmitted (%d)", submits[CH_INT0]);
    /* two packets for one request */
    pkt[1] = 2;
    rx_push(CH_INT0, GRXSTS_PKTSTS_IN, pkt, sizeof pkt);
    pkt[1] = 3;
    arrive();
    irq_run(8);
    CHECK(usbh_pop(&r) && r.len == 8 && r.data[1] == 2 && !r.gap, "packet of the request: len %u", r.len);
    CHECK(usbh_pop(&r) && r.len == 8 && r.data[1] == 3 && !r.gap, "second packet: its own report, len %u", r.len);
    CHECK(!usbh_pop(&r), "extra report");
    CHECK(LOST() == 0 && usbh_resync() - resync0 == 1, "lost %lu resync %lu", (unsigned long)LOST(),
          (unsigned long)(usbh_resync() - resync0));
    /* a packet on a channel with no pipe (interface 1 does not exist) */
    sof();
    rx_push(CH_INT0 + 1, GRXSTS_PKTSTS_IN, pkt, sizeof pkt);
    irq_run(8);
    CHECK(LOST() == 1, "dropped packet not counted (lost %lu)", (unsigned long)LOST());
    CHECK(rxq_h == rxq_t, "RX FIFO not emptied");
    CHECK(!usbh_pop(&r), "packet without a pipe reported");
    pkt[1] = 4;
    arrive();
    irq_run(8);
    CHECK(usbh_pop(&r) && r.data[1] == 4 && r.gap, "next report must carry the gap (flag 4)");
    n_ok++;
}

/* the main loop side: frames go by, the device answers armed requests */
static void frames(int n)
{
    for (int i = 0; i < n; i++) {
        dev_service();
        sof();
        dev_service();
        irq_run(16);
    }
}

/* every packet is exactly one report, in order, with its own bytes */
static void expect_reports(const char *ctx, const uint8_t *ids, int n)
{
    struct usbh_rpt r;
    for (int i = 0; i < n; i++) {
        CHECK(usbh_pop(&r), "%s: report %d of %d missing (lost %lu)", ctx, i + 1, n, (unsigned long)LOST());
        CHECK(r.len == 3 && r.data[0] == ids[i] && r.data[1] == (uint8_t)(ids[i] + 1) &&
                  r.data[2] == (uint8_t)(ids[i] + 2) && !r.gap,
              "%s: report %d: len %u data %02x %02x %02x gap %u (want 3 bytes %02x..)", ctx, i + 1, r.len, r.data[0],
              r.data[1], r.data[2], r.gap, ids[i]);
    }
    CHECK(!usbh_pop(&r), "%s: extra report len %u data %02x", ctx, r.len, r.data[0]);
    CHECK(LOST() == 0, "%s: lost %lu", ctx, (unsigned long)LOST());
}

/* #2: a DATA packet and its XFRC land after the entry drain, at HAL entry,
 * in an IRQ raised by SOF (bInterval 1, MPS 8). HAL must not complete the
 * request with 0 bytes and re-arm the pipe while the packet is in the FIFO:
 * the next 3-byte packet would be merged into one 6-byte report. */
static void interleave(void)
{
    for (int early = 1; early >= 0; early--) {
        start_mouse();
        tp_early = early;
        dev_queue(0x10);
        tp_inject_where = "hal_entry";
        USB1_OTG_HS->GINTSTS |= USB_OTG_GINTSTS_SOF;
        irq_run(16);
        CHECK(tp_hit[0], "packet not injected");
        frames(4);
        dev_queue(0x40);
        dq_released = dq_n;
        frames(4);
        const uint8_t ids[] = {0x10, 0x40};
        expect_reports(early ? "interleave(xfrc early)" : "interleave(xfrc on marker)", ids, 2);
        CHECK(usbh_resync() == resync0, "resync %lu", (unsigned long)(usbh_resync() - resync0));
        n_ok++;
    }
}

/* #2: packet B released at the k-th test point of the handler(s) of an IRQ
 * raised by SOF and of the next two SOF IRQs, packet C later, with packet A pending at IRQ entry (DATA
 * and its XFRC: a completion is handled in that IRQ) or without (the pipe is
 * waiting): always one 3-byte report per packet, in order, no gap, no loss.
 * Physical device (resync 0) and raw injection at the point whatever the
 * channel state (resync allowed: an out of step packet is still its own
 * report). XFRC together with the DATA or on the marker pop. */
static void sweep(void)
{
    static const char *const mode[] = {"physical", "raw"};
    for (int raw = 0; raw < 2; raw++)
        for (int prior = 1; prior >= 0; prior--)
            for (int early = 1; early >= 0; early--) {
                int npoints = 0;
                for (int k = 1;; k++) {
                    start_mouse();
                    tp_physical = !raw;
                    tp_early = early;
                    if (prior) {
                        dev_queue(0x10);
                        dq_released = dq_n;
                        dev_service(); /* A: in the FIFO (and XFRC if early) before the IRQ */
                    }
                    dev_queue(0x40);
                    tp_n = 0;
                    tp_inject_at = k;
                    USB1_OTG_HS->GINTSTS |= USB_OTG_GINTSTS_SOF;
                    irq_run(16);
                    frames(2); /* the next (micro)frames: points of the SOF IRQs too */
                    int points = tp_n, hit = tp_hit[0] != 0;
                    if (!hit) dq_released = dq_n; /* past the last point */
                    frames(4);
                    dev_queue(0x70);
                    dq_released = dq_n;
                    frames(4);
                    char ctx[160];
                    snprintf(ctx, sizeof ctx, "sweep %s, %s, xfrc %s, B at point %d (%s)", mode[raw],
                             prior ? "A pending" : "no A", early ? "early" : "on marker", k,
                             hit ? tp_hit : "after the last point");
                    const uint8_t ids[] = {0x10, 0x40, 0x70};
                    expect_reports(ctx, prior ? ids : ids + 1, prior ? 3 : 2);
                    if (!raw)
                        CHECK(usbh_resync() == resync0, "%s: resync %lu", ctx,
                              (unsigned long)(usbh_resync() - resync0));
                    if (getenv("TEST_USBH_V")) printf("ok: %s\n", ctx);
                    n_ok++;
                    if (!hit) break;
                    npoints = points;
                }
                CHECK(npoints >= 8, "only %d points", npoints);
            }
}

/* #3: SET_PROTOCOL(boot) refused */
static void boot(void)
{
    /* boot mouse whose report descriptor is vendor-only: boot protocol is the
     * only way to read it; accepted -> boot layout */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_vendor, sizeof rd_vendor};
    attach();
    CHECK(usbh_info()->state == USBH_RUN && boot_set[0], "boot accepted: not running");
    CHECK(strstr(log_buf, "DUTIF;if=0;") && strstr(log_buf, ";proto=boot;polled=1;xy=1;buttons=1;"), "boot layout");
    n_ok++;

    /* refused, nothing else usable: the interface is not used and the DUT
     * is reported as an error (not configured with a wrong layout) */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_vendor, sizeof rd_vendor};
    boot_stall = 1;
    attach();
    const struct usbh_info *in = usbh_info();
    CHECK(!in->ifc[0].boot && !in->ifc[0].polled, "refused boot protocol accepted (boot %u polled %u)", in->ifc[0].boot,
          in->ifc[0].polled);
    CHECK(strstr(log_buf, ";proto=none;polled=0;") && strstr(log_buf, ";err=set_protocol"), "DUTIF err");
    CHECK(in->state == USBH_ERROR && strstr(log_buf, "DUT;state=error;step=start;reason=no_usable_iface"),
          "state %d", in->state);
    CHECK(submits[CH_INT0] == 0, "unusable interface polled");
    n_ok++;

    /* refused on one interface, another one usable (report protocol): runs,
     * polls only the usable one */
    reset_all();
    ndif = 2;
    difs[0] = (struct dif){1, 2, rd_vendor, sizeof rd_vendor};
    difs[1] = (struct dif){1, 1, rd_kbd, sizeof rd_kbd};
    boot_stall = 1;
    attach();
    in = usbh_info();
    CHECK(in->state == USBH_RUN, "state %d", in->state);
    CHECK(!in->ifc[0].polled && in->ifc[0].unusable && in->ifc[1].polled && !in->ifc[1].boot, "interfaces");
    CHECK(strstr(log_buf, "DUTIF;if=1;") && strstr(log_buf, ";proto=report;polled=1;xy=0;buttons=0;keys=1;"),
          "keyboard interface");
    n_ok++;
}

int main(int argc, char **argv)
{
    const char *g = argc > 1 ? argv[1] : "all";
    int all = !strcmp(g, "all");
    if (all || !strcmp(g, "stamp")) stamp();
    if (all || !strcmp(g, "order")) order();
    if (all || !strcmp(g, "drop")) drop();
    if (all || !strcmp(g, "interleave")) interleave();
    if (all || !strcmp(g, "sweep")) sweep();
    if (all || !strcmp(g, "boot")) boot();
    printf("test_usbh: %d cases passed (%s)\n", n_ok, g);
    return 0;
}
