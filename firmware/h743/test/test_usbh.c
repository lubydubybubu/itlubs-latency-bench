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
 *     descriptors (device, configuration, report, strings, BOS, MS OS 0xEE);
 *     SET_PROTOCOL(boot) can be made to STALL, every optional request too,
 *     or 0xEE never answered. Every SETUP, port reset and interrupt OUT is
 *     logged in order (enum group: the expected Windows-like and minimal
 *     sequences).
 *
 *   ./test_usbh                         all groups
 *   ./test_usbh stamp|order|drop|interleave|sweep|boot|hb|rate|chh|zlp|stall|enum   one group
 *   TEST_USBH_V=1 ./test_usbh sweep     list every sweep case */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ctl.h"
#include "stm32h7xx_hal.h"
#include "timebase.h"
#include "txpace.h"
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
    uint8_t d[1024];
};
static struct rxe rxq[64]; /* 64 x 1 KB */
static int rxq_h, rxq_t;
static struct rxe rx_cur;
static uint32_t rx_cur_off;
static uint32_t xfrc_pending; /* channel bit mask */
static uint32_t nak_pending;  /* channel bit mask: NAK -> halt -> URB_NOTREADY */
static uint32_t chh_pending;  /* channel bit mask: channel halted (after a halt request) */
static int chh_hold;          /* halt requests wait for the test to release their CHH */
static int halt_req[16];      /* CHDIS written, no CHH yet */
static int xfrc_state[16];    /* HAL hc state HC_XFRC (CHH then reports URB_DONE again) */
static int ch_live[16];       /* the core still owns the channel (enabled, not halted) */
static int xfrc_on_marker = 1;
static uint32_t rx_pid; /* DPID of the next DATA entry pushed: 0 DATA0, 2 DATA1, 1 DATA2, 3 MDATA */

static void gint_update(void)
{
    uint32_t g = USB1_OTG_HS->GINTSTS & ~(USB_OTG_GINTSTS_RXFLVL | USB_OTG_GINTSTS_HCINT);
    if (rxq_h != rxq_t) g |= USB_OTG_GINTSTS_RXFLVL;
    if (xfrc_pending | nak_pending | chh_pending) g |= USB_OTG_GINTSTS_HCINT;
    USB1_OTG_HS->GINTSTS = g;
}

static void rx_push(uint32_t ch, uint32_t pktsts, const uint8_t *d, uint32_t n)
{
    struct rxe *e = &rxq[rxq_h++ % 64];
    e->st = ch | n << 4 | pktsts << 17 | (pktsts == GRXSTS_PKTSTS_IN ? rx_pid << 15 : 0u);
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
static int armed[16]; /* interrupt IN request out: transactions it may still take (HCCHAR.MC) */
static uint32_t sub_mc[16], sub_toggle[16], sub_len[16]; /* at the last submit */
static int flushes;
HAL_StatusTypeDef USB_FlushTxFifo(USB_OTG_GlobalTypeDef *USBx, uint32_t num)
{
    (void)USBx, (void)num;
    flushes++;
    return HAL_OK;
}
HAL_StatusTypeDef USB_FlushRxFifo(USB_OTG_GlobalTypeDef *USBx)
{
    (void)USBx;
    flushes++;
    return HAL_OK;
}
#define HCR(ch) ((USB_OTG_HostChannelTypeDef *)(USB1_OTG_HS_PERIPH_BASE + USB_OTG_HOST_CHANNEL_BASE + (ch) * USB_OTG_HOST_CHANNEL_SIZE))
static void tpoint(const char *where);
void fake_usbh_point(const char *name) { tpoint(name); }
static void dev_control(uint8_t ch, uint8_t dir, uint8_t token, uint8_t *buf, uint16_t len);

/* enumeration log: every SETUP packet, port reset and interrupt OUT, in order */
static char elog[4096];
static uint64_t setup_t[64]; /* ticks of each SETUP */
static int nsetup;
static uint64_t poll_now;    /* ticks of the usbh_poll call in progress */
static int stall_opt;        /* STALL every optional request (strings, BOS, 0xEE, SET_IDLE, SET_REPORT, LED OUT) */
/* per-index string descriptor replies (devinfo, 0.11.11): NULL = the default "DUT" */
static const uint8_t *str_ix[256];
static uint16_t str_ix_len[256];
static int stall_bos_full;   /* BOS header answers, the full BOS STALLs */
static int hang_ee;          /* the 0xEE request never answers (timeout) */
static int msos_ok;          /* answer 0xEE with a MSFT100 descriptor */
static uint8_t led_data[8];  /* last SET_REPORT / LED OUT payload */
static int led_n;
static int led_nak;          /* interrupt OUT LED: NAK this many submits first */
static uint64_t intout_t[8]; /* ticks of each interrupt OUT submit (NAKed or not) */
static int nintout;
static int dev64_err8;       /* 64-byte device descriptor read: 8 bytes, then a transaction error */
static int rd_stall_over;    /* STALL a Report descriptor request longer than the descriptor */
static int rd_short;         /* answer the Report descriptor with only this many bytes (0 = all) */
static int stall_probe;      /* STALL the 64-byte device and 255-byte configuration reads */
static uint64_t run_t;       /* ticks of the usbh_poll pass that reached RUN / ERROR */
static int mid_leds = -1;    /* attach(): ENUM WIN <mid_leds> during the debounce */
static void elog_add(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    size_t n = strlen(elog);
    vsnprintf(elog + n, sizeof elog - n, fmt, ap);
    va_end(ap);
}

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
    HCR(ch)->HCCHAR = USB_OTG_HCCHAR_MC_0 | mps; /* USB_HC_Init: MC = 1 */
    /* re-initialised after a port reset: the old request is gone */
    halt_req[ch] = ch_live[ch] = xfrc_state[ch] = 0;
    chh_pending &= ~(1u << ch);
    return HAL_OK;
}
static int halts;
/* USB_HC_Halt: CHDIS (+CHENA); the core halts the channel and raises CHH */
HAL_StatusTypeDef USB_HC_Halt(const USB_OTG_GlobalTypeDef *USBx, uint8_t ch)
{
    (void)USBx;
    halts++;
    HCR(ch)->HCCHAR |= USB_OTG_HCCHAR_CHDIS | USB_OTG_HCCHAR_CHENA;
    halt_req[ch] = 1;
    if (!chh_hold) chh_pending |= 1u << ch;
    gint_update();
    return HAL_OK;
}
HAL_StatusTypeDef HAL_HCD_HC_Halt(HCD_HandleTypeDef *h, uint8_t ch) { return USB_HC_Halt(h->Instance, ch); }
static void chh_release(void)
{
    chh_hold = 0;
    for (int ch = 0; ch < 16; ch++)
        if (halt_req[ch]) chh_pending |= 1u << ch;
    gint_update();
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
    USB_OTG_HostChannelTypeDef *r = HCR(ch);
    if (ep_type == EP_TYPE_INTR && !direction) { /* interrupt OUT (keyboard LEDs): completes at once */
        if (nintout < 8) intout_t[nintout] = poll_now;
        nintout++;
        if (led_nak > 0) { /* NAK: HAL halts the channel and reports URB_NOTREADY */
            led_nak--;
            elog_add("intnak %02x|", c->ep_num);
            c->urb_state = URB_NOTREADY;
            return HAL_OK;
        }
        led_n = length < 8 ? length : 8;
        memcpy(led_data, pbuff, (size_t)led_n);
        elog_add("intout %02x %u %02x|", c->ep_num, length, pbuff[0]);
        c->urb_state = stall_opt ? URB_STALL : URB_DONE;
        return HAL_OK;
    }
    if (ep_type == EP_TYPE_INTR)
        CHECK(!ch_live[ch] && !halt_req[ch], "channel %u reprogrammed while the core still owns it (live %d, halt %d)",
              ch, ch_live[ch], halt_req[ch]);
    if (ep_type == EP_TYPE_INTR) ch_live[ch] = 1;
    xfrc_state[ch] = 0;
    sub_mc[ch] = (r->HCCHAR & USB_OTG_HCCHAR_MC) >> USB_OTG_HCCHAR_MC_Pos;
    sub_toggle[ch] = c->toggle_in;
    sub_len[ch] = length;
    if (ep_type == EP_TYPE_INTR) armed[ch] = (int)sub_mc[ch];
    /* USB_HC_StartXfer: PKTCNT = ceil(len / MPS); keeps MC, sets CHENA */
    uint32_t mps = c->max_packet ? c->max_packet : 64u;
    uint32_t np = length ? (length + mps - 1u) / mps : 1u;
    r->HCTSIZ = np << 19;
    r->HCCHAR = (r->HCCHAR & ~USB_OTG_HCCHAR_CHDIS) | USB_OTG_HCCHAR_CHENA;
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
        uint32_t m = xfrc_pending, nk = nak_pending, hh = chh_pending;
        xfrc_pending = 0;
        nak_pending = 0;
        chh_pending = 0;
        gint_update();
        for (uint8_t ch = 0; ch < 16; ch++) {
            if (hh & (1u << ch)) { /* CHH: HAL's CHH branch (state XFRC -> URB_DONE again) */
                HCR(ch)->HCCHAR &= ~(USB_OTG_HCCHAR_CHENA | USB_OTG_HCCHAR_CHDIS);
                halt_req[ch] = 0;
                ch_live[ch] = 0;
                if (xfrc_state[ch]) h->hc[ch].urb_state = URB_DONE;
                xfrc_state[ch] = 0;
                HAL_HCD_HC_NotifyURBChange_Callback(h, ch, h->hc[ch].urb_state);
                continue;
            }
            if (nk & (1u << ch)) { /* NAK: HAL halts, then URB_NOTREADY (no toggle change) */
                ch_live[ch] = 0;
                HCR(ch)->HCCHAR &= ~USB_OTG_HCCHAR_CHENA;
                h->hc[ch].urb_state = URB_NOTREADY;
                HAL_HCD_HC_NotifyURBChange_Callback(h, ch, URB_NOTREADY);
                continue;
            }
            if (!(m & (1u << ch))) continue;
            tpoint("hal_hcint_read");
            /* the core disables a channel at XFRC only when it is not
             * high-bandwidth (RM0433: software halts a high-bandwidth one) */
            if (sub_mc[ch] <= 1u) {
                HCR(ch)->HCCHAR &= ~USB_OTG_HCCHAR_CHENA;
                ch_live[ch] = 0;
            }
            xfrc_state[ch] = 1;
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
static const uint8_t dev_desc0[18] = {18, 1, 0x00, 0x02, 0, 0, 0, 64, 0x34, 0x12, 0x78, 0x56, 0, 1, 0, 0, 0, 1};
static uint8_t dev_desc[18];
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

/* boot keyboard with the LED output report (HID 1.11 E.6, complete) */
static const uint8_t rd_kbd_led[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x05, 0x75, 0x01,
    0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02, 0x95, 0x01, 0x75, 0x03, 0x91, 0x01, 0x95, 0x06,
    0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xC0};
/* keyboard with report IDs: keys under ID 1, LEDs (output) under ID 2 */
static const uint8_t rd_kbd_id[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00,
    0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x85, 0x02, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05,
    0x95, 0x05, 0x75, 0x01, 0x91, 0x02, 0x95, 0x01, 0x75, 0x03, 0x91, 0x01, 0xC0};

/* composite keyboard: keys under ID 1; output ID 2 = a vendor byte, then
 * Num/Caps/Scroll Lock, Kana (another indicator), constant padding */
static const uint8_t rd_kbd_vled[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00,
    0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x85, 0x02, 0x06, 0x00, 0xFF, 0x09, 0x01, 0x75,
    0x08, 0x95, 0x01, 0x91, 0x02, 0x05, 0x08, 0x19, 0x01, 0x29, 0x03, 0x75, 0x01, 0x95, 0x03, 0x91,
    0x02, 0x09, 0x05, 0x95, 0x01, 0x91, 0x02, 0x95, 0x04, 0x91, 0x01, 0xC0};
/* rd_kbd_led with a malformed trailing item (Report Count without its data byte) */
static const uint8_t rd_kbd_bad[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x05, 0x75, 0x01,
    0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02, 0x95, 0x01, 0x75, 0x03, 0x91, 0x01, 0x95, 0x06,
    0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xC0, 0x95};

struct dif {
    uint8_t subclass, protocol;
    const uint8_t *rd;
    uint16_t rd_len;
    uint16_t wmps;  /* wMaxPacketSize (0 = 8): bits 12..11 = mult */
    uint8_t binterval; /* 0 = 1 */
    uint8_t ep_out;    /* interrupt OUT endpoint address (0 = none) */
};
static struct dif difs[2];
static int ndif;
static int boot_stall;   /* SET_PROTOCOL(boot) STALLs */
static int boot_set[2];  /* SET_PROTOCOL(boot) accepted, per interface */
static uint8_t cfg_desc[512];
static uint16_t cfg_len, cfg_pad; /* cfg_pad: bytes of vendor descriptors appended (> 255 total) */
static uint8_t setup_pkt[8];


static void build_cfg(void)
{
    uint8_t *p = cfg_desc;
    p += 9;
    for (int i = 0; i < ndif; i++) {
        const uint8_t ifd[9] = {9, 4, (uint8_t)i, 0, difs[i].ep_out ? 2 : 1, 3, difs[i].subclass, difs[i].protocol, 0};
        const uint8_t hid[9] = {9, 0x21, 0x11, 0x01, 0, 1, 0x22, (uint8_t)difs[i].rd_len, (uint8_t)(difs[i].rd_len >> 8)};
        uint16_t w = difs[i].wmps ? difs[i].wmps : 8u;
        const uint8_t ep[7] = {7, 5, (uint8_t)(0x81 + i), 3, (uint8_t)w, (uint8_t)(w >> 8),
                               difs[i].binterval ? difs[i].binterval : 1};
        memcpy(p, ifd, 9), p += 9;
        memcpy(p, hid, 9), p += 9;
        memcpy(p, ep, 7), p += 7;
        if (difs[i].ep_out) {
            const uint8_t eo[7] = {7, 5, difs[i].ep_out, 3, 8, 0, 1};
            memcpy(p, eo, 7), p += 7;
        }
    }
    for (uint16_t k = 0; k < cfg_pad; k += 50) { /* vendor-specific descriptors (type 0x41) */
        uint8_t n = (uint8_t)(cfg_pad - k < 50 ? cfg_pad - k : 50);
        memset(p, 0, n);
        p[0] = n, p[1] = 0x41;
        p += n;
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
        elog_add("%02x %02x %04x %04x %04x|", buf[0], buf[1], buf[2] | buf[3] << 8, buf[4] | buf[5] << 8,
                 buf[6] | buf[7] << 8);
        if (nsetup < 64) setup_t[nsetup] = poll_now;
        nsetup++;
        return;
    }
    uint8_t rt = setup_pkt[0], req = setup_pkt[1];
    uint16_t val = (uint16_t)(setup_pkt[2] | setup_pkt[3] << 8), idx = (uint16_t)(setup_pkt[4] | setup_pkt[5] << 8);
    if (dir && len) { /* IN data stage */
        static const uint8_t lang[4] = {4, 3, 0x09, 0x04};
        static const uint8_t str[8] = {8, 3, 'D', 0, 'U', 0, 'T', 0};
        static const uint8_t msos[18] = {18, 3, 'M', 0, 'S', 0, 'F', 0, 'T', 0, '1', 0, '0', 0, '0', 0, 0x20, 0};
        static const uint8_t bos[12] = {5, 0x0F, 12, 0, 1, 7, 0x10, 2, 0x06, 0, 0, 0};
        uint16_t wlen = (uint16_t)(setup_pkt[6] | setup_pkt[7] << 8);
        if (stall_probe && rt == 0x80 && req == 6 && ((val == 0x0100 && wlen == 64) || (val == 0x0200 && wlen == 255))) {
            c->urb_state = URB_STALL;
        } else if (dev64_err8 && rt == 0x80 && req == 6 && val == 0x0100 && wlen == 64) {
            reply(c, dev_desc, 8); /* the first packet, then the transfer errors */
            c->urb_state = URB_ERROR;
        } else if (rt == 0x80 && req == 6 && val == 0x0100) reply(c, dev_desc, 18);
        else if (rt == 0x80 && req == 6 && val == 0x0200) reply(c, cfg_desc, cfg_len);
        else if (rt == 0x81 && req == 6 && val == 0x2200 && idx < ndif && rd_stall_over && wlen > difs[idx].rd_len)
            c->urb_state = URB_STALL;
        else if (rt == 0x81 && req == 6 && val == 0x2200 && idx < ndif)
            reply(c, difs[idx].rd, rd_short ? (uint16_t)rd_short : difs[idx].rd_len);
        else if (rt == 0x80 && req == 6 && val == 0x03EE && hang_ee) c->urb_state = URB_IDLE; /* never answers */
        else if (stall_opt) c->urb_state = URB_STALL;
        else if (rt == 0x80 && req == 6 && val == 0x03EE && msos_ok) reply(c, msos, 18);
        else if (rt == 0x80 && req == 6 && val == 0x0300) reply(c, lang, 4);
        else if (rt == 0x80 && req == 6 && (val >> 8) == 3 && val != 0x03EE && idx == 0x0409 && str_ix[val & 0xFFu])
            reply(c, str_ix[val & 0xFFu], str_ix_len[val & 0xFFu]);
        else if (rt == 0x80 && req == 6 && (val >> 8) == 3 && val != 0x03EE && idx == 0x0409) reply(c, str, 8);
        else if (rt == 0x80 && req == 6 && val == 0x0F00 && !(stall_bos_full && len > 5)) reply(c, bos, 12);
        else c->urb_state = URB_STALL;
        return;
    }
    if (!dir && len) { /* OUT data stage: SET_REPORT */
        if (stall_opt) {
            c->urb_state = URB_STALL;
            return;
        }
        led_n = len < 8 ? len : 8;
        memcpy(led_data, buf, (size_t)led_n);
        elog_add("data %02x|", buf[0]);
        c->urb_state = URB_DONE;
        return;
    }
    if ((rt == 0x21 && req == 0x0A && stall_opt)) { /* SET_IDLE */
        c->urb_state = URB_STALL;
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
    nak_pending = 0;
    chh_pending = 0;
    chh_hold = 0;
    memset(halt_req, 0, sizeof halt_req);
    memset(xfrc_state, 0, sizeof xfrc_state);
    memset(ch_live, 0, sizeof ch_live);
    rx_pid = 0;
    xfrc_on_marker = 1;
    clk = 1000;
    tb_calls = arrive_at_call = 0;
    t_arrival = 0;
    log_buf[0] = 0;
    boot_stall = 0;
    memset(boot_set, 0, sizeof boot_set);
    memcpy(dev_desc, dev_desc0, sizeof dev_desc);
    cfg_pad = 0;
    elog[0] = 0;
    nsetup = 0;
    stall_opt = stall_bos_full = hang_ee = msos_ok = 0;
    memset(str_ix, 0, sizeof str_ix);
    memset(str_ix_len, 0, sizeof str_ix_len);
    led_n = 0;
    memset(led_data, 0xAA, sizeof led_data);
    led_nak = nintout = dev64_err8 = stall_probe = rd_stall_over = rd_short = 0;
    run_t = 0;
    mid_leds = -1;
    memset(submits, 0, sizeof submits);
    memset(armed, 0, sizeof armed);
    memset(sub_mc, 0, sizeof sub_mc);
    memset(difs, 0, sizeof difs);
    tp_reset();
    speed = 0;
    now_ms = 0;
    struct usbh_rpt r;
    while (usbh_pop(&r)) {
    }
}

/* attach and run the main loop until the state machine settles */
static uint32_t step_us = 1000; /* main-loop period of attach() */
static void attach(void)
{
    build_cfg();
    usbh_stop();
    usbh_start();
    HAL_HCD_Connect_Callback(&hhcd);
    int was_reset = 0;
    uint64_t t = ms_to_ticks((uint32_t)now_ms);
    for (int i = 0; i < 3000000 / (int)step_us; i++) {
        t += ms_to_ticks(1) * step_us / 1000u;
        now_ms = t / ms_to_ticks(1);
        poll_now = t;
        if (mid_leds >= 0 && i == 10) usbh_set_enum(USBH_ENUM_WIN, (uint8_t)mid_leds); /* during the debounce */
        usbh_poll(t);
        if (HPRT_REG & USB_OTG_HPRT_PRST) {
            if (!was_reset) elog_add("RESET|");
            was_reset = 1;
        } else if (was_reset) {
            was_reset = 0;
            HAL_HCD_PortEnabled_Callback(&hhcd);
        }
        const struct usbh_info *in = usbh_info();
        if (in->state == USBH_RUN || in->state == USBH_ERROR) {
            run_t = t;
            break;
        }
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
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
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
    difs[0] = (struct dif){1, 2, rd_vendor, sizeof rd_vendor, 0, 0, 0};
    attach();
    CHECK(usbh_info()->state == USBH_RUN && boot_set[0], "boot accepted: not running");
    CHECK(strstr(log_buf, "DUTIF;if=0;") && strstr(log_buf, ";proto=boot;polled=1;xy=1;buttons=1;"), "boot layout");
    n_ok++;

    /* refused, nothing else usable: the interface is not used and the DUT
     * is reported as an error (not configured with a wrong layout) */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_vendor, sizeof rd_vendor, 0, 0, 0};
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
    difs[0] = (struct dif){1, 2, rd_vendor, sizeof rd_vendor, 0, 0, 0};
    difs[1] = (struct dif){1, 1, rd_kbd, sizeof rd_kbd, 0, 0, 0};
    boot_stall = 1;
    attach();
    in = usbh_info();
    CHECK(in->state == USBH_RUN, "state %d", in->state);
    CHECK(!in->ifc[0].polled && in->ifc[0].unusable && in->ifc[1].polled && !in->ifc[1].boot, "interfaces");
    CHECK(strstr(log_buf, "DUTIF;if=1;") && strstr(log_buf, ";proto=report;polled=1;xy=0;buttons=0;keys=1;"),
          "keyboard interface");
    n_ok++;
}

/* ------------------------------------------------------------ high-bandwidth interrupt IN (mult > 0) */
static uint8_t big[1024];
static uint32_t dev_toggle; /* the device's next data PID: 0 DATA0, 1 DATA1 */
static int hb_sent;         /* packets the device sent (report ids) */

static void start_dev(uint16_t wmps, uint8_t binterval, uint32_t spd)
{
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, wmps, binterval, 0};
    speed = spd;
    attach();
    dev_toggle = 0;
    hb_sent = 0;
    CHECK(usbh_info()->state == USBH_RUN, "not configured (wMaxPacketSize %04x)", wmps);
}

/* one service interval: the device answers the armed request with the
 * packets in lens[] (0 ends the list), back to back in one microframe, like
 * the core: a full packet with transactions left pauses the channel until
 * the handler re-activates it (HAL's slave-mode behaviour), a short packet or
 * the last allowed transaction completes it (XFRC), nak: the next IN token
 * is NAKed (halt, URB_NOTREADY). Returns the packets delivered. */
static int uframe(const uint16_t *lens, int nak)
{
    USB_OTG_HostChannelTypeDef *r = HCR(CH_INT0);
    uint32_t mps = hhcd.hc[CH_INT0].max_packet;
    int k = 0;
    CHECK(armed[CH_INT0] > 0 && (r->HCCHAR & USB_OTG_HCCHAR_CHENA), "no request armed");
    for (; lens[k]; k++) {
        CHECK(armed[CH_INT0] > 0, "packet %d: more transactions than HCCHAR.MC %u", k + 1, sub_mc[CH_INT0]);
        CHECK(r->HCCHAR & USB_OTG_HCCHAR_CHENA, "packet %d: channel not re-activated after packet %d", k + 1, k);
        memset(big, 0, sizeof big);
        big[0] = (uint8_t)hb_sent, big[1] = (uint8_t)(hb_sent >> 8), big[2] = 0xA5;
        rx_pid = dev_toggle ? 2u : 0u;
        rx_push(CH_INT0, GRXSTS_PKTSTS_IN, big, lens[k]);
        rx_pid = 0;
        hb_sent++;
        dev_toggle ^= 1u;
        armed[CH_INT0]--;
        uint32_t pc = ((r->HCTSIZ >> 19) & 0x3FFu) - 1u;
        r->HCTSIZ = pc << 19;
        int last = lens[k] < mps || !pc || !lens[k + 1];
        if (lens[k] == mps && pc && lens[k + 1]) r->HCCHAR &= ~USB_OTG_HCCHAR_CHENA; /* waits for the handler */
        if (last && (lens[k] < mps || !pc)) {
            rx_push(CH_INT0, GRXSTS_PKTSTS_IN_XFER_COMP, 0, 0);
            armed[CH_INT0] = 0;
        }
        irq_run(16);
        if (last) {
            k++;
            break;
        }
    }
    if (armed[CH_INT0] > 0) { /* transactions left: the next IN token was NAKed (or none came) */
        CHECK(nak || !k, "request left open");
        nak_pending |= 1u << CH_INT0;
        armed[CH_INT0] = 0;
        gint_update();
        irq_run(16);
    }
    return k;
}

/* the reports of packets first..first+n-1: one each, in order, stamps increasing */
static void expect_big(const char *ctx, int first, int n, const uint16_t *lens)
{
    struct usbh_rpt r;
    uint64_t t_prev = 0;
    for (int i = 0; i < n; i++) {
        CHECK(usbh_pop(&r), "%s: report %d of %d missing (lost %lu)", ctx, i + 1, n, (unsigned long)LOST());
        int id = r.data[0] | r.data[1] << 8;
        CHECK(id == first + i && r.data[2] == 0xA5 && r.len == lens[i] && !r.gap, "%s: report %d: id %d len %u gap %u",
              ctx, i + 1, id, r.len, r.gap);
        CHECK(r.t > t_prev, "%s: report %d stamp not after the previous one", ctx, i + 1);
        t_prev = r.t;
    }
    CHECK(!usbh_pop(&r), "%s: extra report", ctx);
    CHECK(LOST() == 0, "%s: lost %lu", ctx, (unsigned long)LOST());
}

static void sof1(void)
{
    sof();
}

/* #4: high-bandwidth endpoints: HCCHAR.MC = mult+1, one report per
 * transaction with its own stamp, data PID sequence kept across 1..3 packets
 * per microframe, DUTIF says what is polled */
static void hb(void)
{
    /* descriptor -> DUTIF and the channel */
    static const struct {
        uint16_t wmps;
        uint8_t bi;
        uint32_t spd;
        const char *dutif;
        uint32_t mc;
    } dc[] = {
        {8, 1, 0, ";mps=8;mult=0;binterval=1;period_us=125;svc_us=125;hb=1;", 1},
        {0x0800 | 1024, 1, 0, ";mps=1024;mult=1;binterval=1;period_us=62.5;svc_us=125;hb=2;", 2},
        {0x1000 | 1024, 1, 0, ";mps=1024;mult=2;binterval=1;period_us=41.666;svc_us=125;hb=3;", 3},
        {0x0800 | 600, 4, 0, ";mps=600;mult=1;binterval=4;period_us=500;svc_us=1000;hb=2;", 2},
        {0x1800 | 1024, 1, 0, ";mps=1024;mult=3;binterval=1;period_us=125;svc_us=125;hb=unsupported;", 1},
        {0x0800 | 64, 1, 1, ";mps=64;mult=1;binterval=1;period_us=1000;svc_us=1000;hb=1;", 1}, /* FS: reserved bits */
    };
    for (unsigned i = 0; i < sizeof dc / sizeof dc[0]; i++) {
        start_dev(dc[i].wmps, dc[i].bi, dc[i].spd);
        CHECK(strstr(log_buf, dc[i].dutif), "case %u: DUTIF, want %s", i, dc[i].dutif);
        CHECK(sub_mc[CH_INT0] == dc[i].mc, "case %u: HCCHAR.MC %u, want %u", i, sub_mc[CH_INT0], dc[i].mc);
        uint32_t mps = dc[i].wmps & 0x7FF;
        CHECK(sub_len[CH_INT0] == mps * dc[i].mc && (HCR(CH_INT0)->HCTSIZ >> 19) == dc[i].mc,
              "case %u: length %u PKTCNT %u", i, sub_len[CH_INT0], HCR(CH_INT0)->HCTSIZ >> 19);
        CHECK(fake_otg_mem[0x24 / 4] == 0x320 && flushes >= 2, "RX FIFO not resized (%x)", fake_otg_mem[0x24 / 4]);
        n_ok++;
    }

    /* mult 1 (2 x 1024): full microframes, then every way a microframe can end */
    start_dev(0x0800 | 1024, 1, 0);
    static const uint16_t two[] = {1024, 1024, 0}, full_short[] = {1024, 40, 0}, one_short[] = {40, 0},
                          full_nak[] = {1024, 0}, none[] = {0};
    for (int f = 0; f < 200; f++) {
        CHECK(sub_toggle[CH_INT0] == dev_toggle, "microframe %d: host PID DATA%u, device DATA%u", f,
              sub_toggle[CH_INT0], dev_toggle);
        int first = hb_sent;
        const uint16_t *l = f % 5 == 0 ? two : f % 5 == 1 ? full_short : f % 5 == 2 ? one_short : f % 5 == 3 ? full_nak : none;
        int n = uframe(l, l == full_nak || l == none);
        expect_big("mult 1", first, n, l);
        sof1();
        CHECK(armed[CH_INT0] == 2, "microframe %d: not re-armed for 2 transactions", f);
    }
    CHECK(usbh_resync() == resync0 && usbh_pid_odd() == 0, "resync %lu pid_odd %lu",
          (unsigned long)(usbh_resync() - resync0), (unsigned long)usbh_pid_odd());
    n_ok++;

    /* mult 2 (3 x 1024): three reports per microframe */
    start_dev(0x1000 | 1024, 1, 0);
    static const uint16_t three[] = {1024, 1024, 1024, 0};
    for (int f = 0; f < 100; f++) {
        CHECK(sub_toggle[CH_INT0] == dev_toggle, "mult 2 microframe %d: PID", f);
        int first = hb_sent;
        CHECK(uframe(three, 0) == 3, "3 packets");
        expect_big("mult 2", first, 3, three);
        sof1();
    }
    n_ok++;

    /* a DATA2 packet (isochronous PID on an interrupt endpoint): still its own
     * report, counted; a packet past MC: its own report, out of step */
    uint32_t odd0 = usbh_pid_odd();
    rx_pid = 1;
    big[0] = 0x77, big[1] = 0, big[2] = 0xA5;
    rx_push(CH_INT0, GRXSTS_PKTSTS_IN, big, 64);
    rx_pid = 0;
    irq_run(16);
    struct usbh_rpt r;
    CHECK(usbh_pop(&r) && r.data[0] == 0x77 && usbh_pid_odd() == odd0 + 1, "DATA2 packet");
    n_ok++;
}

/* #5: throughput at 8, 16 and 24 kHz: the main loop drains the ring every
 * pass; POLLRATE n=4000 needs 4000 consecutive reports with no gap. A main
 * loop stalled 20 ms (cdc_write's longest wait for a busy CDC) loses nothing;
 * only a stall longer than the ring is a loss, flagged on the next report. */
static void rate(void)
{
    static const struct {
        uint16_t wmps;
        const char *name;
        int per;
    } rc[] = {{8, "8 kHz (bInterval 1)", 1}, {0x0800 | 1024, "16 kHz (2 x 1024)", 2}, {0x1000 | 1024, "24 kHz (3 x 1024)", 3}};
    static const uint16_t l8[] = {8, 0}, l16[] = {1024, 1024, 0}, l24[] = {1024, 1024, 1024, 0};
    const uint16_t *ls[] = {l8, l16, l24};
    for (int c = 0; c < 3; c++) {
        start_dev(rc[c].wmps, 1, 0);
        usbh_queue_max_reset();
        int got = 0, uf = 0;
        struct usbh_rpt r;
        uint64_t t_prev = 0;
        /* 4000 reports drained every microframe, then a 20 ms stall (160 microframes) */
        for (; got < 4000; uf++) {
            uframe(ls[c], 0);
            sof1();
            while (usbh_pop(&r)) {
                CHECK(!r.gap && r.t > t_prev && (r.data[0] | r.data[1] << 8) == got, "%s: report %d", rc[c].name, got);
                t_prev = r.t;
                got++;
            }
        }
        CHECK(LOST() == 0 && usbh_resync() == resync0, "%s: lost %lu", rc[c].name, (unsigned long)LOST());
        CHECK(uf == 4000 / rc[c].per + (4000 % rc[c].per != 0), "%s: %d microframes", rc[c].name, uf);
        int want = got + 160 * rc[c].per;
        for (int i = 0; i < 160; i++) {
            uframe(ls[c], 0);
            sof1();
        }
        CHECK((int)usbh_queue_max() == 160 * rc[c].per, "%s: queue max %lu", rc[c].name, (unsigned long)usbh_queue_max());
        while (usbh_pop(&r)) {
            CHECK(!r.gap && (r.data[0] | r.data[1] << 8) == (got & 0xFFFF), "%s: after the stall, report %d", rc[c].name, got);
            got++;
        }
        CHECK(got == want && LOST() == 0, "%s: %d of %d after a 20 ms stall, lost %lu", rc[c].name, got, want,
              (unsigned long)LOST());
        printf("rate: %s: 4000 reports in %d microframes, 20 ms stall -> queue %lu of 1023, lost 0\n", rc[c].name, uf,
               (unsigned long)usbh_queue_max());
        n_ok++;
    }
    /* past the ring (1023 waiting): counted and flagged on the next report, never silent */
    start_dev(0x1000 | 1024, 1, 0);
    for (int i = 0; i < 400; i++) {
        uframe(l24, 0);
        sof1();
    }
    CHECK(LOST() == 1200 - 1023, "ring overflow: lost %lu", (unsigned long)LOST());
    struct usbh_rpt r;
    while (usbh_pop(&r)) CHECK(!r.gap, "queued reports carry no gap");
    uframe(l24, 0);
    CHECK(usbh_pop(&r) && r.gap, "the report after the loss must carry the gap (flag 4)");
    n_ok++;
}

/* #6: a high-bandwidth channel is halted at XFRC and reprogrammed only after
 * its CHH (RM0433), whatever ends the microframe: a short first packet with
 * PKTCNT left, two full packets; with the CHH held back over several SOFs
 * (the submit check of the simulated core fails if a live channel is reused) */
static void chh(void)
{
    static const uint16_t short1[] = {40, 0}, two[] = {1024, 1024, 0}, full_short[] = {1024, 40, 0};
    const uint16_t *cases[] = {short1, two, full_short};
    for (int c = 0; c < 3; c++) {
        start_dev(0x0800 | 1024, 1, 0);
        for (int rep = 0; rep < 3; rep++) {
            int sub0 = submits[CH_INT0], first = hb_sent, h0 = halts;
            chh_hold = 1;
            int n = uframe(cases[c], 0);
            CHECK(halts == h0 + 1 && halt_req[CH_INT0], "case %d: no halt requested at XFRC", c);
            CHECK(HCR(CH_INT0)->HCCHAR & USB_OTG_HCCHAR_CHDIS, "case %d: CHDIS not written", c);
            for (int k = 0; k < 4; k++) sof1(); /* CHH late: SOFs must not recycle the channel */
            CHECK(submits[CH_INT0] == sub0, "case %d: resubmitted before CHH (%d)", c, submits[CH_INT0] - sub0);
            chh_release();
            irq_run(16);
            sof1();
            CHECK(submits[CH_INT0] == sub0 + 1 && ch_live[CH_INT0], "case %d: not resubmitted after CHH", c);
            CHECK(sub_toggle[CH_INT0] == dev_toggle, "case %d: PID after CHH", c);
            expect_big("chh", first, n, cases[c]);
            CHECK(usbh_resync() == resync0, "case %d: resync %lu", c, (unsigned long)(usbh_resync() - resync0));
        }
        n_ok++;
    }
    /* a CHH that is very late: the watchdog asks again (never reuses the live channel), counts one
     * possible loss, and the pipe recovers at the CHH */
    start_dev(0x0800 | 1024, 1, 0);
    chh_hold = 1;
    uframe(short1, 0);
    int sub0 = submits[CH_INT0];
    for (int k = 0; k < 30; k++) sof1();
    CHECK(LOST() == 1 && submits[CH_INT0] == sub0, "lost CHH: lost %lu, submits %d", (unsigned long)LOST(),
          submits[CH_INT0] - sub0);
    chh_release();
    irq_run(16);
    sof1();
    CHECK(submits[CH_INT0] == sub0 + 1, "no recovery after the late CHH");
    n_ok++;
}

/* #7: an accepted zero-length packet is a transaction: the data PID moves on
 * (ordinary and high-bandwidth endpoints), no report, no resync */
static void zlp_push(uint32_t pid, uint32_t n, int marker)
{
    rx_pid = pid ? 2u : 0u;
    memset(big, 0, sizeof big);
    big[0] = (uint8_t)hb_sent, big[2] = 0xA5;
    rx_push(CH_INT0, GRXSTS_PKTSTS_IN, big, n);
    rx_pid = 0;
    if (n) hb_sent++;
    dev_toggle = pid ^ 1u;
    USB_OTG_HostChannelTypeDef *r = HCR(CH_INT0);
    r->HCTSIZ = (((r->HCTSIZ >> 19) & 0x3FFu) - 1u) << 19;
    if (marker) {
        rx_push(CH_INT0, GRXSTS_PKTSTS_IN_XFER_COMP, 0, 0);
        armed[CH_INT0] = 0;
    }
    irq_run(16);
}

static void zlp(void)
{
    struct usbh_rpt r;
    /* ordinary 8 kHz endpoint: ZLP (DATA0), then a report must be asked for with DATA1 */
    start_dev(8, 1, 0);
    CHECK(sub_toggle[CH_INT0] == 0, "first PID");
    zlp_push(0, 0, 1);
    sof1();
    CHECK(sub_toggle[CH_INT0] == 1, "after a DATA0 ZLP the host asks DATA%u", sub_toggle[CH_INT0]);
    CHECK(!usbh_pop(&r), "a ZLP is not a report");
    zlp_push(1, 3, 1); /* payload DATA1 */
    sof1();
    CHECK(usbh_pop(&r) && r.len == 3 && sub_toggle[CH_INT0] == 0, "payload after ZLP: report, then DATA0");
    zlp_push(0, 3, 1); /* payload DATA0, then ZLP DATA1 */
    sof1();
    zlp_push(1, 0, 1);
    sof1();
    CHECK(usbh_pop(&r) && !usbh_pop(&r) && sub_toggle[CH_INT0] == 0, "payload -> ZLP: one report, then DATA0");
    CHECK(usbh_resync() == resync0 && LOST() == 0, "resync %lu", (unsigned long)(usbh_resync() - resync0));
    n_ok++;
    /* high-bandwidth: full packet (DATA0) then ZLP (DATA1) in one microframe -> next DATA0;
     * ZLP alone -> next DATA1 */
    start_dev(0x0800 | 1024, 1, 0);
    zlp_push(0, 1024, 0);
    CHECK(HCR(CH_INT0)->HCCHAR & USB_OTG_HCCHAR_CHENA, "not re-armed after the full packet");
    zlp_push(1, 0, 1);
    sof1();
    CHECK(sub_toggle[CH_INT0] == 0, "HB full -> ZLP: DATA%u", sub_toggle[CH_INT0]);
    CHECK(usbh_pop(&r) && r.len == 1024 && !usbh_pop(&r), "HB: one report");
    zlp_push(0, 0, 1);
    sof1();
    CHECK(sub_toggle[CH_INT0] == 1 && !usbh_pop(&r), "HB ZLP alone");
    CHECK(usbh_resync() == resync0 && LOST() == 0, "HB resync %lu", (unsigned long)(usbh_resync() - resync0));
    n_ok++;
}

/* #8: cumulative CDC waits. A main-loop pass writes several lines (DUTRATE for
 * three interfaces, events, RES, PRD: 7 here); with the host not reading, each
 * used to wait 20 ms: 140 ms without draining = 3360 reports at 24 kHz, three
 * times the ring. With the per-pass budget (txpace.c) a pass waits at most
 * 20 ms whatever it writes: 50 passes, no loss, queue <= 160 microframes. A
 * slow host (each write 4 ms) is capped the same way. */
static void stall(void)
{
    static const uint16_t l24[] = {1024, 1024, 1024, 0};
    for (int slow = 0; slow < 2; slow++) {
        start_dev(0x1000 | 1024, 1, 0);
        usbh_queue_max_reset();
        struct usbh_rpt r;
        int got = 0, sent = 0;
        for (int pass = 0; pass < 50; pass++) {
            while (usbh_pop(&r)) {
                CHECK(!r.gap && (r.data[0] | r.data[1] << 8) == (got & 0xFFFF), "stall: report %d", got);
                got++;
            }
            txpace_pass();
            uint32_t waited = 0;
            for (int w = 0; w < 7; w++) {
                uint32_t allow = txpace_allow_ms();
                uint32_t ms = slow ? (allow < 4u ? allow : 4u) : allow; /* stuck host: the whole allowance */
                txpace_spent_ms(ms);
                waited += ms;
                for (uint32_t u = 0; u < 8u * ms; u++) { /* 8 microframes per ms, the ISR keeps polling */
                    uframe(l24, 0);
                    sof1();
                    sent += 3;
                }
            }
            CHECK(waited <= TXPACE_PASS_MS, "pass %d waited %u ms", pass, waited);
        }
        while (usbh_pop(&r)) got++;
        CHECK(got == sent && LOST() == 0, "%s host: %d of %d reports, lost %lu", slow ? "slow" : "stuck", got, sent,
              (unsigned long)LOST());
        CHECK(usbh_queue_max() <= 3u * 8u * TXPACE_PASS_MS, "queue max %lu", (unsigned long)usbh_queue_max());
        printf("stall: %s CDC, 7 writes per pass, 24 kHz: queue max %lu of 1023, lost 0 (unpaced: %u ms = %u reports)\n",
               slow ? "slow (4 ms per line)" : "stuck", (unsigned long)usbh_queue_max(), slow ? 28u : 140u,
               (slow ? 28u : 140u) * 24u);
        n_ok++;
    }
}

/* ------------------------------------------------------------ enumeration profiles (ENUM WIN | MIN) */
static void enum_run(int mode, uint8_t leds, uint32_t spd)
{
    usbh_set_enum(mode, leds);
    speed = spd;
    attach();
}

static void expect_log(const char *ctx, const char *want)
{
    CHECK(!strcmp(elog, want), "%s: request sequence\n  got:  %s\n  want: %s", ctx, elog, want);
    n_ok++;
}

/* setups at least 1 ms apart (WIN), and the first SETUP >= 100 ms debounce + 50 ms reset after attach */
static void expect_gaps(const char *ctx)
{
    CHECK(nsetup > 1 && nsetup <= 64, "%s: %d setups", ctx, nsetup);
    for (int i = 1; i < nsetup; i++)
        CHECK(setup_t[i] - setup_t[i - 1] >= ms_to_ticks(1), "%s: setup %d only %lu ticks after the previous one", ctx,
              i, (unsigned long)(setup_t[i] - setup_t[i - 1]));
    n_ok++;
}

#define DEV_WIN_FS "RESET|80 06 0100 0000 0040|RESET|00 05 0001 0000 0000|80 06 0100 0000 0012|80 06 0200 0000 00ff|"
#define STRINGS_WIN "80 06 03ee 0000 0012|80 06 0303 0409 00ff|80 06 0300 0000 00ff|80 06 0f00 0000 0005|" \
                    "80 06 0f00 0000 000c|80 06 0302 0409 00ff|"

static void enum_profiles(void)
{
    step_us = 100; /* main loop every 100 us: MIN sends back to back, WIN leaves gaps */

    /* WIN, full-speed boot mouse (bcdUSB 2.10, iProduct 2, iSerial 3, EP0 8 bytes) */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
    dev_desc[2] = 0x10, dev_desc[7] = 8, dev_desc[14] = 1, dev_desc[15] = 2, dev_desc[16] = 3;
    enum_run(USBH_ENUM_WIN, 0, 1);
    CHECK(usbh_info()->state == USBH_RUN, "win fs mouse: state %d", usbh_info()->state);
    expect_log("win fs mouse", DEV_WIN_FS STRINGS_WIN "00 09 0001 0000 0000|21 0a 0000 0000 0000|81 06 2200 0000 0072|");
    CHECK(hhcd.hc[0].max_packet == 8, "EP0 max packet from the first read: %u", hhcd.hc[0].max_packet);
    expect_gaps("win fs mouse");
    CHECK(setup_t[0] >= ms_to_ticks(150), "first SETUP %lu ticks after attach", (unsigned long)setup_t[0]);
    CHECK(strstr(log_buf, "DUTENUM;mode=win;reqs=13;stalls=1;fails=0;resets=2;enum_ms="), "DUTENUM: %s", log_buf);
    CHECK(!boot_set[0], "SET_PROTOCOL sent");
    n_ok++;

    /* same VID/PID/bcdDevice again: Windows has the 0xEE answer cached, no request */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
    dev_desc[2] = 0x10, dev_desc[7] = 8, dev_desc[14] = 1, dev_desc[15] = 2, dev_desc[16] = 3;
    speed = 1;
    attach();
    CHECK(usbh_info()->state == USBH_RUN && !strstr(elog, "03ee"), "second sight asked 0xEE: %s", elog);
    n_ok++;

    /* WIN, high-speed device, bcdUSB 2.00, no strings: no second reset, no BOS, 0xEE STALLs */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
    enum_run(USBH_ENUM_WIN, 0, 0);
    expect_log("win hs mouse", "RESET|80 06 0100 0000 0040|00 05 0001 0000 0000|80 06 0100 0000 0012|"
                               "80 06 0200 0000 00ff|80 06 03ee 0000 0012|80 06 0300 0000 00ff|"
                               "00 09 0001 0000 0000|21 0a 0000 0000 0000|81 06 2200 0000 0072|");
    CHECK(usbh_info()->state == USBH_RUN, "win hs");
    expect_gaps("win hs mouse");

    /* WIN, bcdUSB 1.10 low-speed: no 0xEE (Windows skips it for 1.0/1.1) */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
    dev_desc[2] = 0x10, dev_desc[3] = 0x01, dev_desc[7] = 8;
    enum_run(USBH_ENUM_WIN, 0, 2);
    expect_log("win ls 1.1", "RESET|80 06 0100 0000 0040|RESET|00 05 0001 0000 0000|80 06 0100 0000 0012|"
                             "80 06 0200 0000 00ff|80 06 0300 0000 00ff|"
                             "00 09 0001 0000 0000|21 0a 0000 0000 0000|81 06 2200 0000 0072|");
    CHECK(hhcd.hc[0].max_packet == 8, "LS EP0");

    /* MIN: the 0.11.3 sequence, byte for byte */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
    dev_desc[2] = 0x10, dev_desc[15] = 2, dev_desc[16] = 3;
    enum_run(USBH_ENUM_MIN, 0, 1);
    expect_log("min fs mouse", "RESET|80 06 0100 0000 0008|00 05 0001 0000 0000|80 06 0100 0000 0012|"
                               "80 06 0200 0000 0009|80 06 0200 0000 0022|00 09 0001 0000 0000|"
                               "21 0a 0000 0000 0000|21 0b 0001 0000 0000|81 06 2200 0000 0032|");
    CHECK(usbh_info()->state == USBH_RUN, "min");
    CHECK(strstr(log_buf, "DUTENUM;mode=min;reqs=9;stalls=0;fails=0;resets=1;"), "DUTENUM min: %s", log_buf);
    CHECK(setup_t[1] - setup_t[0] < ms_to_ticks(1), "MIN gaps changed");
    n_ok++;

    /* WIN keyboard: SET_REPORT(Output) with the lock LEDs after its report descriptor */
    reset_all();
    ndif = 2;
    difs[0] = (struct dif){1, 1, rd_kbd_led, sizeof rd_kbd_led, 0, 0, 0};
    difs[1] = (struct dif){0, 0, rd_kbd_id, sizeof rd_kbd_id, 0, 0, 0};
    enum_run(USBH_ENUM_WIN, 2, 0);
    expect_log("win kbd", "RESET|80 06 0100 0000 0040|00 05 0001 0000 0000|80 06 0100 0000 0012|"
                          "80 06 0200 0000 00ff|80 06 03ee 0000 0012|80 06 0300 0000 00ff|00 09 0001 0000 0000|"
                          "21 0a 0000 0000 0000|81 06 2200 0000 007f|21 09 0200 0000 0001|data 02|"
                          "21 0a 0000 0001 0000|81 06 2200 0001 006d|21 09 0202 0001 0002|data 02|");
    CHECK(led_n == 2 && led_data[0] == 2 && led_data[1] == 2, "report-ID LED payload %d: %02x %02x", led_n,
          led_data[0], led_data[1]);
    CHECK(usbh_info()->state == USBH_RUN && usbh_info()->ifc[0].polled && usbh_info()->ifc[1].polled, "kbd running");
    n_ok++;

    /* keyboard with an interrupt OUT endpoint: the LED report goes there (hidusb), not to EP0 */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 1, rd_kbd_led, sizeof rd_kbd_led, 0, 0, 0x02};
    enum_run(USBH_ENUM_WIN, 1, 0);
    CHECK(strstr(elog, "81 06 2200 0000 007f|intout 02 1 01|") && !strstr(elog, "21 09"), "LED OUT: %s", elog);
    CHECK(usbh_info()->state == USBH_RUN, "kbd out");
    n_ok++;

    /* MIN keyboard: no LED report (0.11.3 behaviour) */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 1, rd_kbd_led, sizeof rd_kbd_led, 0, 0, 0x02};
    enum_run(USBH_ENUM_MIN, 0, 0);
    CHECK(!strstr(elog, "intout") && !strstr(elog, "21 09"), "MIN sent LEDs: %s", elog);
    n_ok++;

    /* configuration descriptor over 255 bytes: 255 first, then wTotalLength */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
    cfg_pad = 300;
    enum_run(USBH_ENUM_WIN, 0, 0);
    CHECK(strstr(elog, "|80 06 0200 0000 00ff|80 06 0200 0000 014e|"), "long config: %s", elog);
    CHECK(usbh_info()->state == USBH_RUN, "long config: state %d", usbh_info()->state);
    n_ok++;

    /* STALL tolerance: every optional request STALLs (0xEE, serial, language,
     * BOS, product, SET_IDLE, SET_REPORT, LED OUT): still configured, polled */
    for (int out_ep = 0; out_ep < 2; out_ep++) {
        reset_all();
        ndif = 2;
        difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
        difs[1] = (struct dif){1, 1, rd_kbd_led, sizeof rd_kbd_led, 0, 0, (uint8_t)(out_ep ? 0x03 : 0)};
        dev_desc[2] = 0x10, dev_desc[15] = 2, dev_desc[16] = 3;
        stall_opt = 1;
        enum_run(USBH_ENUM_WIN, 0, 1);
        const struct usbh_info *in = usbh_info();
        CHECK(in->state == USBH_RUN && in->ifc[0].polled && in->ifc[1].polled && !in->ifc[0].boot && !in->ifc[1].boot,
              "all optional STALL (out ep %d): state %d", out_ep, in->state);
        /* 15 = dev64, address, dev18, cfg255, 0xEE, serial, language, BOS, product,
         * SET_CONFIGURATION, 2 x (SET_IDLE, report descriptor), LED; 8 STALLed */
        CHECK(strstr(log_buf, "DUTENUM;mode=win;reqs=15;stalls=8;fails=0;resets=2;"), "stall counts: %s", log_buf);
        CHECK(submits[CH_INT0] >= 1 && submits[CH_INT0 + 1] >= 1, "pipes not started after STALLs");
        n_ok++;
    }

    /* BOS header answers, the full BOS STALLs: goes on to the product string */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
    dev_desc[2] = 0x10, dev_desc[15] = 2;
    stall_bos_full = 1;
    enum_run(USBH_ENUM_WIN, 0, 0);
    CHECK(strstr(elog, "80 06 0f00 0000 0005|80 06 0f00 0000 000c|80 06 0302 0409 00ff|00 09 0001") &&
              usbh_info()->state == USBH_RUN,
          "BOS full STALL: %s", elog);
    n_ok++;

    /* 0xEE never answered: the data stage times out (1000 ms), enumeration goes on */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
    hang_ee = 1;
    enum_run(USBH_ENUM_WIN, 0, 0);
    CHECK(usbh_info()->state == USBH_RUN && strstr(log_buf, ";fails=1;"), "0xEE timeout: %s", log_buf);
    CHECK(strstr(elog, "80 06 03ee 0000 0012|80 06 0300 0000 00ff|"), "after timeout: %s", elog);
    n_ok++;

    /* a valid MS OS descriptor changes nothing that follows (no vendor requests) */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
    msos_ok = 1;
    enum_run(USBH_ENUM_WIN, 0, 0);
    CHECK(usbh_info()->state == USBH_RUN && !strstr(elog, "c0 "), "MSFT100: %s", elog);
    n_ok++;

    /* WIN: a boot mouse with an unusable report descriptor still falls back to
     * boot protocol (SET_PROTOCOL(0) only then) */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_vendor, sizeof rd_vendor, 0, 0, 0};
    enum_run(USBH_ENUM_WIN, 0, 0);
    CHECK(usbh_info()->state == USBH_RUN && boot_set[0] && strstr(elog, "81 06 2200 0000 0055|21 0b 0000 0000 0000|"),
          "WIN boot fallback: %s", elog);
    n_ok++;

    /* LED interrupt OUT, immediate success: no wait after the completion */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 1, rd_kbd_led, sizeof rd_kbd_led, 0, 0, 0x02};
    enum_run(USBH_ENUM_WIN, 1, 1);
    CHECK(usbh_info()->state == USBH_RUN && nintout == 1 && strstr(log_buf, ";fails=0;"), "LED OUT ok: %s / %s", elog,
          log_buf);
    CHECK(run_t - intout_t[0] <= ms_to_ticks(1), "LED OUT -> RUN %lu us",
          (unsigned long)((run_t - intout_t[0]) * 1000u / ms_to_ticks(1)));
    n_ok++;

    /* LED interrupt OUT NAKed once: retried one service interval (FS bInterval 1 = 1 ms) later, then ACKed */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 1, rd_kbd_led, sizeof rd_kbd_led, 0, 0, 0x02};
    led_nak = 1;
    enum_run(USBH_ENUM_WIN, 1, 1);
    CHECK(usbh_info()->state == USBH_RUN && strstr(elog, "intnak 02|intout 02 1 01|") && nintout == 2,
          "LED OUT NAK then ACK: %s", elog);
    CHECK(intout_t[1] - intout_t[0] >= ms_to_ticks(1) && intout_t[1] - intout_t[0] < ms_to_ticks(2),
          "NAK retry after %lu ticks", (unsigned long)(intout_t[1] - intout_t[0]));
    CHECK(run_t - intout_t[1] <= ms_to_ticks(1) && strstr(log_buf, ";fails=0;"), "after the ACK: %s", log_buf);
    CHECK(led_n == 1 && led_data[0] == 1, "LED OUT payload %02x", led_data[0]);
    n_ok++;

    /* LED interrupt OUT NAKed forever: retried every interval, given up after 300 ms, still configured */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 1, rd_kbd_led, sizeof rd_kbd_led, 0, 0, 0x02};
    led_nak = 100000;
    enum_run(USBH_ENUM_WIN, 1, 1);
    CHECK(usbh_info()->state == USBH_RUN && strstr(log_buf, ";fails=1;") && nintout >= 280 && nintout <= 302,
          "LED OUT NAK forever: %d submits, %s", nintout, log_buf);
    CHECK(run_t - intout_t[0] >= ms_to_ticks(300) && run_t - intout_t[0] <= ms_to_ticks(303), "gave up after %lu ticks",
          (unsigned long)(run_t - intout_t[0]));
    n_ok++;

    /* lock bits where the descriptor puts them: a vendor byte first, Kana and padding after */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){0, 0, rd_kbd_vled, sizeof rd_kbd_vled, 0, 0, 0};
    enum_run(USBH_ENUM_WIN, 7, 1);
    CHECK(strstr(elog, "21 09 0202 0000 0003|data 02|") && led_n == 3 && led_data[0] == 2 && led_data[1] == 0 &&
              led_data[2] == 7,
          "vendor byte before the lock bits: %s / %02x %02x %02x", elog, led_data[0], led_data[1], led_data[2]);
    CHECK(usbh_info()->state == USBH_RUN, "vendor kbd");
    n_ok++;

    /* malformed report descriptor (trailing item cut short): no LED report, keys still polled */
    for (int out_ep = 0; out_ep < 2; out_ep++) {
        reset_all();
        ndif = 1;
        difs[0] = (struct dif){1, 1, rd_kbd_bad, sizeof rd_kbd_bad, 0, 0, (uint8_t)(out_ep ? 0x02 : 0)};
        enum_run(USBH_ENUM_WIN, 7, 1);
        CHECK(!strstr(elog, "21 09") && !strstr(elog, "intout") && usbh_info()->state == USBH_RUN &&
                  usbh_info()->ifc[0].polled,
              "malformed descriptor sent LEDs (out ep %d): %s", out_ep, elog);
        n_ok++;
    }

    /* short Report descriptor transfer ending between items (49 of 60 bytes,
     * just after the lock Output item): the keys from it are used, but the
     * missing tail may hold more Output fields, so no LED report */
    for (int out_ep = 0; out_ep < 2; out_ep++) {
        reset_all();
        ndif = 1;
        difs[0] = (struct dif){0, 0, rd_kbd_vled, sizeof rd_kbd_vled, 0, 0, (uint8_t)(out_ep ? 0x02 : 0)};
        rd_short = 49;
        enum_run(USBH_ENUM_WIN, 7, 1);
        CHECK(!strstr(elog, "21 09") && !strstr(elog, "intout") && usbh_info()->state == USBH_RUN &&
                  usbh_info()->ifc[0].polled && usbh_info()->ifc[0].layout.has_keys,
              "truncated descriptor sent LEDs (out ep %d): %s", out_ep, elog);
        n_ok++;
    }

    /* non-boot mouse (50-byte descriptor) that STALLs longer Report
     * requests: MIN asks for exactly 0x32; WIN asks for 0x72, then retries
     * once with 0x32; both run */
    for (int m = 0; m < 2; m++) {
        reset_all();
        ndif = 1;
        difs[0] = (struct dif){0, 0, rd_mouse, sizeof rd_mouse, 0, 0, 0};
        rd_stall_over = 1;
        enum_run(m ? USBH_ENUM_MIN : USBH_ENUM_WIN, 0, 1);
        const char *want = m ? "81 06 2200 0000 0032|" : "81 06 2200 0000 0072|81 06 2200 0000 0032|";
        const char *rq = strstr(elog, "81 06 2200");
        CHECK(usbh_info()->state == USBH_RUN && usbh_info()->ifc[0].polled && rq && !strncmp(rq, want, strlen(want)) &&
                  !strstr(rq + strlen(want), "81 06 2200"),
              "report descriptor retry (%s): %s / %s", m ? "MIN" : "WIN", elog, log_buf);
        n_ok++;
    }

    /* ENUM during the debounce: mode and LED byte both apply from the next attach */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 1, rd_kbd_led, sizeof rd_kbd_led, 0, 0, 0};
    mid_leds = 4;
    enum_run(USBH_ENUM_WIN, 2, 1);
    CHECK(usbh_enum_leds() == 4 && led_n == 1 && led_data[0] == 2, "LED byte changed mid-attach: %02x", led_data[0]);
    n_ok++;

    /* first device read errors after its first 8 bytes: Windows goes on to the second reset */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
    dev_desc[7] = 8;
    dev64_err8 = 1;
    enum_run(USBH_ENUM_WIN, 0, 1);
    CHECK(usbh_info()->state == USBH_RUN && !strncmp(elog, DEV_WIN_FS, strlen(DEV_WIN_FS)) &&
              strstr(log_buf, ";resets=2;"),
          "dev64 error after 8 bytes: %s / %s", elog, log_buf);
    CHECK(hhcd.hc[0].max_packet == 8, "EP0 from the 8-byte prefix: %u", hhcd.hc[0].max_packet);
    n_ok++;

    /* a device that STALLs the 64- and 255-byte probes: one retry each with 8 then 18 / 9 then wTotalLength */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
    dev_desc[7] = 8;
    stall_probe = 1;
    enum_run(USBH_ENUM_WIN, 0, 1);
    {
        const char *want = "RESET|80 06 0100 0000 0040|"                                   /* STALL */
                           "RESET|80 06 0100 0000 0008|RESET|00 05 0001 0000 0000|80 06 0100 0000 0012|"
                           "80 06 0200 0000 00ff|"                                         /* STALL */
                           "RESET|80 06 0100 0000 0008|RESET|00 05 0001 0000 0000|80 06 0100 0000 0012|"
                           "80 06 0200 0000 0009|80 06 0200 0000 0022|";
        CHECK(usbh_info()->state == USBH_RUN && !strncmp(elog, want, strlen(want)), "compat retry:\n  got:  %s\n  want: %s",
              elog, want);
    }
    n_ok++;

    usbh_set_enum(USBH_ENUM_WIN, 0);
    step_us = 1000;
    printf("enum: WIN (Windows 10/11 sequence, gaps >= 1 ms) and MIN (0.11.3) request sequences, STALL/timeout tolerance\n");
}

/* DUTINFO capture (0.11.9): usbh_desc() keeps what the enumeration read, and the request
 * sequence stays exactly the one the enum group checks (no request is added for it; the
 * manufacturer string, index 1 here, is never asked for) */
static void devinfo_capture(void)
{
    step_us = 100;
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
    dev_desc[2] = 0x10, dev_desc[7] = 8, dev_desc[12] = 0x23, dev_desc[13] = 0x01;
    dev_desc[14] = 1, dev_desc[15] = 2, dev_desc[16] = 3;
    static const uint8_t ser_s1[12] = {12, 3, 'S', 0, '1', 0, '2', 0, '3', 0, '4', 0};
    str_ix[3] = ser_s1, str_ix_len[3] = 12; /* another serial: the product "DUT" is kept */
    enum_run(USBH_ENUM_WIN, 0, 1);
    const struct usbh_desc *ds = usbh_desc();
    CHECK(usbh_info()->state == USBH_RUN, "devinfo win: state %d", usbh_info()->state);
    CHECK(ds->dev_ok && !memcmp(ds->dev, dev_desc, 18), "devinfo win: device descriptor");
    CHECK(ds->cfg_len == cfg_len && ds->cfg_total == cfg_len && !memcmp(ds->cfg, cfg_desc, cfg_len),
          "devinfo win: configuration descriptor %u/%u", ds->cfg_len, cfg_len);
    CHECK(ds->product_ok && ds->product_len == 6 && !memcmp(ds->product, "D" "\0" "U" "\0" "T" "\0", 6),
          "devinfo win: product %u", ds->product_len);
    /* 0.11.10: the serial number is not kept, only that it was read (and its length) */
    CHECK(ds->serial_ok && ds->serial_len == 10 && !ds->product_is_serial, "devinfo win: serial");
    CHECK(ds->langid == 0x0409, "devinfo win: langid %04x", ds->langid);
    CHECK(ds->rdesc_len[0] == sizeof rd_mouse && !memcmp(ds->rdesc[0], rd_mouse, sizeof rd_mouse),
          "devinfo win: report descriptor %u", ds->rdesc_len[0]);
    expect_log("devinfo win: same requests as without DUTINFO",
               DEV_WIN_FS STRINGS_WIN "00 09 0001 0000 0000|21 0a 0000 0000 0000|81 06 2200 0000 0072|");
    CHECK(!strstr(elog, "80 06 0301"), "devinfo win: manufacturer string requested: %s", elog);
    n_ok++;

    /* detach: nothing of the old device is left */
    HAL_HCD_Disconnect_Callback(&hhcd);
    usbh_poll(ms_to_ticks((uint32_t)now_ms + 10));
    CHECK(!ds->dev_ok && !ds->product_ok && !ds->cfg_len && !ds->rdesc_len[0], "devinfo: cleared at detach");
    n_ok++;

    /* MIN reads no strings: product/serial not ok, descriptors still kept */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
    dev_desc[15] = 2, dev_desc[16] = 3;
    enum_run(USBH_ENUM_MIN, 0, 1);
    CHECK(usbh_info()->state == USBH_RUN, "devinfo min: state");
    CHECK(ds->dev_ok && !ds->product_ok && !ds->serial_ok && !ds->langid, "devinfo min: no strings");
    CHECK(ds->rdesc_len[0] == sizeof rd_mouse, "devinfo min: report descriptor");
    n_ok++;

    /* iProduct and iSerialNumber share one string index: that string is the serial number,
     * never kept as the product (PR #43 review) */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
    dev_desc[2] = 0x10, dev_desc[15] = 3, dev_desc[16] = 3;
    enum_run(USBH_ENUM_WIN, 0, 1);
    CHECK(usbh_info()->state == USBH_RUN, "devinfo same index: state");
    CHECK(!ds->product_ok && !ds->product_len && ds->serial_ok && ds->serial_len == 6,
          "devinfo same index: product %d/%u, serial %d", ds->product_ok, ds->product_len, ds->serial_ok);
    /* the serial text is nowhere in what usbh keeps for DUTINFO (0.11.10) */
    {
        const uint8_t *b = (const uint8_t *)ds;
        int found = 0;
        for (size_t i = 0; i + 6 <= sizeof *ds; i++) found |= !memcmp(b + i, "D\0U\0T\0", 6);
        CHECK(!found, "devinfo same index: the serial text is kept");
    }
    n_ok++;

    /* other indexes, the product "SN72819 " (trailing space) and the serial "SN72819" (itlubs-web #76):
     * the strnorm.h rule hides the product whichever string is read first; a different product stays.
     * The serial is held only while the string requests run (wiped after, nowhere in usbh_desc) */
    {
        static const uint8_t prod_sp[18] = {18, 3, 'S', 0, 'N', 0, '7', 0, '2', 0, '8', 0, '1', 0, '9', 0, ' ', 0};
        static const uint8_t ser[16] = {16, 3, 'S', 0, 'N', 0, '7', 0, '2', 0, '8', 0, '1', 0, '9', 0};
        static const uint8_t prod_ok[12] = {12, 3, 'M', 0, 'o', 0, 'u', 0, 's', 0, 'e', 0};
        for (int k = 0; k < 2; k++) {
            reset_all();
            ndif = 1;
            difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
            dev_desc[2] = 0x10, dev_desc[15] = 2, dev_desc[16] = 3;
            str_ix[2] = k ? prod_ok : prod_sp, str_ix_len[2] = k ? 12 : 18;
            str_ix[3] = ser, str_ix_len[3] = 16;
            enum_run(USBH_ENUM_WIN, 0, 1);
            CHECK(usbh_info()->state == USBH_RUN && ds->product_ok && ds->serial_ok, "devinfo #76: state");
            CHECK(ds->product_is_serial == !k, "devinfo #76 %d: product_is_serial %d", k, ds->product_is_serial);
            const uint8_t *b = (const uint8_t *)ds;
            int found = 0;
            for (size_t i = 0; i + 14 <= sizeof *ds; i++) found |= !memcmp(b + i, ser + 2, 14);
            CHECK(!found, "devinfo #76 %d: the serial text is kept", k);
            CHECK(k ? ds->product_len == 10 : !ds->product_len, "devinfo #76 %d: product %u", k, ds->product_len);
            n_ok++;
        }
    }

    /* every optional request STALLs: strings not ok, the rest kept */
    reset_all();
    ndif = 1;
    difs[0] = (struct dif){1, 2, rd_mouse, sizeof rd_mouse, 0, 0, 0};
    dev_desc[15] = 2, dev_desc[16] = 3;
    stall_opt = 1;
    enum_run(USBH_ENUM_WIN, 0, 1);
    CHECK(usbh_info()->state == USBH_RUN && ds->dev_ok && !ds->product_ok && !ds->serial_ok,
          "devinfo stall: strings not ok");
    n_ok++;
    usbh_set_enum(USBH_ENUM_WIN, 0);
    step_us = 1000;
    printf("devinfo: descriptors kept from the enumeration itself (no extra request, no manufacturer string), cleared at detach\n");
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
    if (all || !strcmp(g, "hb")) hb();
    if (all || !strcmp(g, "rate")) rate();
    if (all || !strcmp(g, "chh")) chh();
    if (all || !strcmp(g, "zlp")) zlp();
    if (all || !strcmp(g, "stall")) stall();
    if (all || !strcmp(g, "enum")) enum_profiles();
    if (all || !strcmp(g, "devinfo")) devinfo_capture();
    printf("test_usbh: %d cases passed (%s)\n", n_ok, g);
    return 0;
}
