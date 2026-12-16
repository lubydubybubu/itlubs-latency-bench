/* DUT host capture: USB host on OTG_HS + ULPI (USB3300), HAL HCD only (no
 * ST host library: its HID class polls from the main loop in milliseconds).
 *
 *  main loop (usbh_poll)  attach debounce, port reset, enumeration with
 *                         control transfers, descriptor parsing (hidparse.c)
 *  OTG_HS ISR (usbh_irq)  interrupt IN polling of every HID interface and
 *                         the report timestamp; reports go to a ring that
 *                         the main loop decodes (main.c -> ctl_report)
 *
 * RX FIFO first, then HAL: usbh_irq empties the RX FIFO itself (rx_drain)
 * before HAL_HCD_IRQHandler runs, with RXFLVL masked while HAL runs, so HAL
 * never reads the FIFO. One interrupt request is one packet (length = MPS),
 * so a report is one DATA packet: rx_drain pushes it to the ring at the pop,
 * and the channel completion (XFRC, NAK, halt) only does the bookkeeping.
 * The FIFO is drained again, until RXFLVL is clear, right before a pipe
 * completion is consumed (HAL_HCD_HC_NotifyURBChange_Callback) and right
 * before a pipe is (re)armed (pipe_submit): a DATA packet that landed after
 * the entry drain is still accounted to its own request, never to the next
 * one, and two packets are never merged into one report. Out of step (counted
 * in usbh_resync, never silent): a DATA packet with no request waiting for it
 * (still its own report) and a completion with no DATA packet. A packet that
 * cannot be stored (its pipe stopped, ring full) is a loss (flag 4).
 *
 * Timestamp: TIM2 is read right after the GRXSTSP pop that hands the DATA
 * packet over (the packet has been received and CRC-checked by then). The
 * pop proves the packet was in the FIFO before the read, so the stamp is
 * never earlier than the packet, whatever preempts the handler; it is not
 * the later transfer-complete interrupt. See hardware/README.md 4.3.3.
 *
 * Polling: like a PC: HS every 2^(bInterval-1) microframes, FS/LS every
 * bInterval ms rounded down to a power of two (hid_poll_period_us). The
 * next IN is submitted from the ISR right after a completion or NAK when the
 * next (micro)frame is due, else from the SOF interrupt one frame before.
 * DUTPOLL FRAME polls every (micro)frame instead (faster than a PC would).
 *
 * Out of scope: hubs (a hub is refused with reason=hub), HS high-bandwidth
 * endpoints (mult > 0: one transaction per microframe is used), isochronous,
 * remote wakeup, suspend. */
#include "usbh.h"

#include <string.h>

#include "board.h"
#include "ctl.h"
#include "irq.h"
#include "stm32h7xx_hal.h"
#include "timebase.h"

HCD_HandleTypeDef hhcd;

static struct usbh_info info;

/* ------------------------------------------------------------ report ring (ISR -> main loop) */
#define RING 128u
static struct usbh_rpt ring[RING];
static volatile uint32_t r_head, r_tail, lost, resync;
static uint8_t gap_next;

static void ring_push(uint8_t ifc, uint64_t t, const uint8_t *d, uint32_t len)
{
    uint32_t n = (r_head + 1u) % RING;
    if (n == r_tail) {
        lost++;
        gap_next = 1;
        return;
    }
    struct usbh_rpt *r = &ring[r_head];
    r->t = t;
    r->ifc = ifc;
    r->gap = gap_next;
    r->len = (uint16_t)len;
    memcpy(r->data, d, len > USBH_RPT_MAX ? USBH_RPT_MAX : len);
    gap_next = 0;
    __DMB();
    r_head = n;
}

int usbh_peek_t(uint64_t *t)
{
    if (r_tail == r_head) return 0;
    __DMB();
    *t = ring[r_tail].t;
    return 1;
}

int usbh_pop(struct usbh_rpt *r)
{
    if (r_tail == r_head) return 0;
    __DMB();
    *r = ring[r_tail];
    __DMB();
    r_tail = (r_tail + 1u) % RING;
    return 1;
}

uint32_t usbh_lost(void) { return lost; }
uint32_t usbh_resync(void) { return resync; }
const struct usbh_info *usbh_info(void) { return &info; }

/* ------------------------------------------------------------ interrupt pipes (ISR) */
/* host test seam (test/fake/stm32h7xx_hal.h): reading GRXSTSP pops the entry */
#ifndef USBH_GRXSTSP_POP
#define USBH_GRXSTSP_POP() (USB1_OTG_HS->GRXSTSP)
#endif
/* host test seam: a packet may land here (test_usbh sweep) */
#ifndef USBH_TEST_POINT
#define USBH_TEST_POINT(name) ((void)0)
#endif
#define HC_REG(ch)                                                                                                     \
    ((USB_OTG_HostChannelTypeDef *)(USB1_OTG_HS_PERIPH_BASE + USB_OTG_HOST_CHANNEL_BASE +                            \
                                    (uint32_t)(ch) * USB_OTG_HOST_CHANNEL_SIZE))

#define CH_OUT0 0u
#define CH_IN0 1u
#define CH_INT0 2u
#define PIPE_BUF 1024u

struct pipe {
    volatile uint8_t active, busy, resubmit, stalled;
    uint8_t ifc, ch;
    uint16_t mps;
    uint32_t period;            /* (micro)frames */
    uint32_t sched, next_due;   /* SOF counts */
    uint8_t got;                /* the current request has received its DATA packet */
};
static struct pipe pipes[HID_MAX_IFACES];
static uint8_t pipe_buf[HID_MAX_IFACES][PIPE_BUF] __attribute__((aligned(32)));
static uint8_t rx_pkt[2048] __attribute__((aligned(32))); /* GRXSTSP BCNT is 11 bits */
static volatile uint32_t sof_count;

static struct pipe *pipe_of(uint8_t ch)
{
    if (ch < CH_INT0 || ch >= CH_INT0 + HID_MAX_IFACES) return 0;
    struct pipe *p = &pipes[ch - CH_INT0];
    return p->active ? p : 0;
}

static void rx_drain_all(void);

/* ISR context (or main loop under irq_mask_save) */
static void pipe_submit(struct pipe *p)
{
    if (!p->active || p->busy || p->stalled) return;
    uint32_t now = sof_count;
    if ((int32_t)(now + 1u - p->next_due) < 0) return; /* the SOF interrupt submits it later */
    /* nothing that is already in the FIFO may land in the new request */
    rx_drain_all();
    USBH_TEST_POINT("submit_drained");
    p->sched = now + 1u; /* StartXfer targets the next (micro)frame (ODDFRM) */
    p->busy = 1;
    p->got = 0;
    HAL_HCD_HC_SubmitRequest(&hhcd, p->ch, 1, EP_TYPE_INTR, 1, pipe_buf[p - pipes], p->mps, 0);
}

void HAL_HCD_SOF_Callback(HCD_HandleTypeDef *h)
{
    (void)h;
    sof_count++;
    for (int i = 0; i < HID_MAX_IFACES; i++) {
        struct pipe *p = &pipes[i];
        if (!p->active) continue;
        if (p->busy && (int32_t)(sof_count - p->sched) > (int32_t)(p->period + 8u)) {
            /* no completion, NAK or error for this request (should not
             * happen): halt and start over, count it as a possible loss */
            HAL_HCD_HC_Halt(&hhcd, p->ch);
            p->busy = 0;
            lost++;
            gap_next = 1;
            p->next_due = sof_count + 1u;
        }
        if (!p->busy) pipe_submit(p);
    }
}

void HAL_HCD_HC_NotifyURBChange_Callback(HCD_HandleTypeDef *h, uint8_t ch, HCD_URBStateTypeDef u)
{
    (void)h;
    struct pipe *p = pipe_of(ch);
    if (!p || !p->busy) return; /* control channels are polled from the main loop */
    /* a completion is consumed only after every DATA packet that came before
     * it has been popped (and accounted to this request) */
    rx_drain_all();
    USBH_TEST_POINT("cb_drained");
    p->busy = 0;
    p->next_due = p->sched + p->period;
    switch (u) {
    case URB_DONE:
        /* the report went to the ring at the pop (rx_drain); a completion
         * without a DATA packet is out of step (or a zero-length packet) */
        if (!p->got) resync++;
        p->resubmit = 1;
        break;
    case URB_STALL:
        p->stalled = 1;
        lost++;
        gap_next = 1;
        break;
    case URB_ERROR: /* three transaction errors or babble: data may be gone */
        lost++;
        gap_next = 1;
        p->resubmit = 1;
        break;
    default: /* URB_NOTREADY (NAK, retried error), URB_IDLE (frame overrun) */
        p->resubmit = 1;
        break;
    }
}

/* Pop RX FIFO entries while RXFLVL is set, at most max (what HAL's RXQLVL
 * handler does, plus the timestamp, the reports and the loss accounting).
 * Returns 1 if the FIFO was left empty. */
static int rx_drain(int max)
{
    for (int k = 0; k < max; k++) {
        if (!(USB1_OTG_HS->GINTSTS & USB_OTG_GINTSTS_RXFLVL)) return 1;
        uint32_t st = USBH_GRXSTSP_POP(); /* the entry was in the FIFO before this read */
        uint64_t t = tb_now();             /* so t is never earlier than its packet */
        uint32_t ch = st & USB_OTG_GRXSTSP_EPNUM;
        uint32_t pktsts = (st & USB_OTG_GRXSTSP_PKTSTS) >> 17;
        uint32_t bcnt = (st & USB_OTG_GRXSTSP_BCNT) >> 4;
        if (pktsts != GRXSTS_PKTSTS_IN || !bcnt) continue; /* XFRC/halt markers, toggle errors */
        HCD_HCTypeDef *hc = &hhcd.hc[ch];
        struct pipe *p = pipe_of((uint8_t)ch);
        if (p) {
            /* interrupt IN: this packet is one report, on its own */
            (void)USB_ReadPacket(USB1_OTG_HS, rx_pkt, (uint16_t)bcnt);
            if (p->busy && !p->got) { /* the packet of the request in flight */
                p->got = 1;
                hc->xfer_count = bcnt;
            } else {
                resync++; /* no request waiting for it: still reported, never merged */
            }
            ring_push(p->ifc, t, rx_pkt, bcnt);
            continue;
        }
        if (ch >= CH_INT0 || !hc->xfer_buff || hc->xfer_count + bcnt > hc->xfer_len) {
            (void)USB_ReadPacket(USB1_OTG_HS, rx_pkt, (uint16_t)bcnt); /* keep the FIFO in step */
            if (ch >= CH_INT0) { /* a report we cannot keep (pipe stopped): flag 4, never silent */
                lost++;
                gap_next = 1;
            } else {
                hc->urb_state = URB_ERROR; /* control transfer: HAL's behaviour */
            }
            continue;
        }
        (void)USB_ReadPacket(USB1_OTG_HS, hc->xfer_buff, (uint16_t)bcnt);
        hc->xfer_buff += bcnt;
        hc->xfer_count += bcnt;
        if (hc->max_packet == bcnt && (HC_REG(ch)->HCTSIZ & USB_OTG_HCTSIZ_PKTCNT) >> 19) {
            /* more packets expected: re-activate the channel (as HAL does) */
            uint32_t c = HC_REG(ch)->HCCHAR;
            c &= ~USB_OTG_HCCHAR_CHDIS;
            c |= USB_OTG_HCCHAR_CHENA;
            HC_REG(ch)->HCCHAR = c;
            hc->toggle_in ^= 1u;
        }
    }
    return !(USB1_OTG_HS->GINTSTS & USB_OTG_GINTSTS_RXFLVL);
}

/* until RXFLVL is clear: before a pipe completion is consumed or a pipe armed.
 * The RX FIFO holds far fewer entries than the bound; if packets kept coming
 * anyway, what follows may be out of step: counted as a possible loss. */
static void rx_drain_all(void)
{
    if (!rx_drain(512)) {
        lost++;
        gap_next = 1;
    }
}

void usbh_irq(void)
{
    /* RX FIFO before the channel interrupts: an XFRC pending together with
     * its DATA packet must see the bytes (HAL handles HCINT before RXFLVL) */
    (void)rx_drain(64); /* bounded: whatever is left re-pends the interrupt */
    USBH_TEST_POINT("entry_drained");
    USB1_OTG_HS->GINTMSK &= ~USB_OTG_GINTSTS_RXFLVL; /* HAL never reads the FIFO */
    HAL_HCD_IRQHandler(&hhcd);
    USB1_OTG_HS->GINTMSK |= USB_OTG_GINTSTS_RXFLVL; /* a packet that came meanwhile re-pends the IRQ */
    USBH_TEST_POINT("hal_returned");
    for (int i = 0; i < HID_MAX_IFACES; i++) {
        struct pipe *p = &pipes[i];
        /* resubmit after HAL returns: HAL flips the IN data toggle after the
         * URB_DONE callback */
        if (p->active && p->resubmit) {
            p->resubmit = 0;
            pipe_submit(p);
        }
    }
}

void usbh_set_poll_frame(int on)
{
    info.poll_frame = (uint8_t)(on != 0);
    for (int i = 0; i < HID_MAX_IFACES; i++)
        if (pipes[i].active) {
            uint32_t us_per = info.speed == HID_SPEED_HIGH ? 125u : 1000u;
            pipes[i].period = info.poll_frame ? 1u : info.ifc[pipes[i].ifc].period_us / us_per;
        }
}

/* ------------------------------------------------------------ control transfers (main loop) */
enum { CT_IDLE, CT_SETUP, CT_DATA, CT_STATUS, CT_OK, CT_STALL, CT_FAIL };
static struct {
    int st;
    uint8_t setup[8];
    uint8_t *buf;
    uint16_t len, got;
    uint8_t in, tries;
    uint64_t deadline;
} ct;
static uint8_t ctl_buf[1024] __attribute__((aligned(32)));
static uint8_t dev_addr, mps0;

static void submit_locked(uint8_t ch, uint8_t dir, uint8_t token, uint8_t *buf, uint16_t len)
{
    uint32_t m = irq_mask_save();
    HAL_HCD_HC_SubmitRequest(&hhcd, ch, dir, EP_TYPE_CTRL, token, buf, len, 0);
    irq_mask_restore(m);
}

static void ct_stage(int st, uint64_t now)
{
    ct.st = st;
    ct.deadline = now + ms_to_ticks(st == CT_DATA ? 1000 : 300);
    switch (st) {
    case CT_SETUP: submit_locked(CH_OUT0, 0, 0, ct.setup, 8); break;
    case CT_DATA:
        hhcd.hc[CH_IN0].toggle_in = 1;
        submit_locked(CH_IN0, 1, 1, ct.buf, ct.len);
        break;
    case CT_STATUS:
        if (ct.in && ct.len) { /* IN data -> zero-length OUT status (DATA1) */
            submit_locked(CH_OUT0, 0, 1, 0, 0);
        } else { /* no data -> zero-length IN status (DATA1) */
            hhcd.hc[CH_IN0].toggle_in = 1;
            submit_locked(CH_IN0, 1, 1, ctl_buf, 0);
        }
        break;
    default: break;
    }
}

static void ct_start(uint8_t rt, uint8_t req, uint16_t val, uint16_t idx, uint16_t len, uint64_t now)
{
    ct.setup[0] = rt, ct.setup[1] = req;
    ct.setup[2] = (uint8_t)val, ct.setup[3] = (uint8_t)(val >> 8);
    ct.setup[4] = (uint8_t)idx, ct.setup[5] = (uint8_t)(idx >> 8);
    ct.setup[6] = (uint8_t)len, ct.setup[7] = (uint8_t)(len >> 8);
    ct.in = (rt & 0x80) != 0;
    ct.buf = ctl_buf;
    ct.len = len > sizeof(ctl_buf) ? sizeof(ctl_buf) : len;
    ct.got = 0;
    ct.tries = 0;
    ct_stage(CT_SETUP, now);
}

/* advance the transfer: CT_OK / CT_STALL / CT_FAIL when finished */
static int ct_poll(uint64_t now)
{
    if (ct.st >= CT_OK || ct.st == CT_IDLE) return ct.st;
    uint8_t ch = (ct.st == CT_SETUP || (ct.st == CT_STATUS && ct.in && ct.len)) ? CH_OUT0 : CH_IN0;
    HCD_URBStateTypeDef u = HAL_HCD_HC_GetURBState(&hhcd, ch);
    if (u == URB_DONE) {
        if (ct.st == CT_SETUP) ct_stage(ct.in && ct.len ? CT_DATA : CT_STATUS, now);
        else if (ct.st == CT_DATA) {
            ct.got = (uint16_t)HAL_HCD_HC_GetXferCount(&hhcd, CH_IN0);
            ct_stage(CT_STATUS, now);
        } else ct.st = CT_OK;
    } else if (u == URB_STALL) {
        ct.st = CT_STALL;
    } else if (u == URB_ERROR) { /* three transaction errors: redo the stage */
        if (++ct.tries > 3) ct.st = CT_FAIL;
        else ct_stage(ct.st, now);
    } else if (u == URB_NOTREADY && ch == CH_OUT0 && now <= ct.deadline) {
        /* OUT NAKed (status stage): send it again, same deadline (IN NAKs are
         * re-activated by HAL) */
        uint64_t d = ct.deadline;
        ct_stage(ct.st, now);
        ct.deadline = d;
    } else if (now > ct.deadline) {
        HAL_HCD_HC_Halt(&hhcd, ch);
        ct.st = CT_FAIL;
    }
    return ct.st;
}

/* ------------------------------------------------------------ port and enumeration */
#define HPRT (*(__IO uint32_t *)(USB1_OTG_HS_PERIPH_BASE + USB_OTG_HOST_PORT_BASE))
#define HPRT_W1C (USB_OTG_HPRT_PENA | USB_OTG_HPRT_PCDET | USB_OTG_HPRT_PENCHNG | USB_OTG_HPRT_POCCHNG)

enum {
    E_NONE, E_DEBOUNCE, E_RESET, E_RESET_WAIT, E_DEV8, E_ADDR, E_ADDR_WAIT, E_DEV18, E_CFG9, E_CFG, E_SETCFG,
    E_IF_IDLE, E_IF_PROTO, E_IF_RDESC, E_IF_BOOT, E_IF_BOOT_WAIT, E_START, E_DONE,
};
static const char *const step_name[] = {"none",  "debounce", "reset", "reset", "dev8", "addr",  "addr",
                                        "dev18", "cfg9",     "cfg",   "setcfg", "idle", "proto", "rdesc",
                                        "boot",  "boot",     "start", "done"};
static volatile uint8_t ev_connect, ev_disconnect, ev_enabled;
static int step, cur_if, attempts;
static uint64_t step_at;
static uint8_t reported;
static struct hid_config cfg;

void HAL_HCD_Connect_Callback(HCD_HandleTypeDef *h) { (void)h, ev_connect = 1; }
void HAL_HCD_Disconnect_Callback(HCD_HandleTypeDef *h) { (void)h, ev_disconnect = 1; }
void HAL_HCD_PortEnabled_Callback(HCD_HandleTypeDef *h) { (void)h, ev_enabled = 1; }
void HAL_HCD_PortDisabled_Callback(HCD_HandleTypeDef *h) { (void)h; }

static const char *speed_name(enum hid_speed s) { return s == HID_SPEED_HIGH ? "high" : s == HID_SPEED_FULL ? "full" : "low"; }

static void pipes_stop(void)
{
    uint32_t m = irq_mask_save();
    for (int i = 0; i < HID_MAX_IFACES; i++) {
        if (pipes[i].active) HAL_HCD_HC_Halt(&hhcd, pipes[i].ch);
        pipes[i].active = 0;
        pipes[i].busy = 0;
    }
    irq_mask_restore(m);
}

static void ep0_init(void)
{
    HAL_HCD_HC_Init(&hhcd, CH_OUT0, 0x00, dev_addr, (uint8_t)info.speed, EP_TYPE_CTRL, mps0);
    HAL_HCD_HC_Init(&hhcd, CH_IN0, 0x80, dev_addr, (uint8_t)info.speed, EP_TYPE_CTRL, mps0);
}

static void fail(const char *why)
{
    pipes_stop();
    info.state = USBH_ERROR;
    info.err = why;
    out("DUT;state=error;step=%s;reason=%s", step_name[step], why);
    step = E_NONE;
}

static void restart(uint64_t now, const char *why)
{
    if (++attempts > 3) {
        fail(why);
        return;
    }
    step = E_RESET;
    step_at = now;
}

static void if_start(uint64_t now)
{
    while (cur_if < info.nif && !info.ifc[cur_if].d.rdesc_len && info.ifc[cur_if].d.subclass != 1) cur_if++;
    if (cur_if >= info.nif) {
        step = E_START;
        return;
    }
    /* SET_IDLE(0): report on change only (what the PC driver sets) */
    ct_start(0x21, 0x0A, 0, info.ifc[cur_if].d.number, 0, now);
    step = E_IF_IDLE;
}

static void pipes_start(void)
{
    uint32_t us_per = info.speed == HID_SPEED_HIGH ? 125u : 1000u;
    uint32_t m = irq_mask_save();
    int k = 0;
    for (int i = 0; i < info.nif && k < HID_MAX_IFACES; i++) {
        struct usbh_ifc *f = &info.ifc[i];
        f->polled = !f->unusable && (f->layout.has_xy || f->layout.has_buttons || f->layout.has_keys);
        if (!f->polled) continue;
        struct pipe *p = &pipes[k];
        memset(p, 0, sizeof(*p));
        p->ifc = (uint8_t)i;
        p->ch = (uint8_t)(CH_INT0 + k);
        p->mps = f->d.mps > PIPE_BUF ? PIPE_BUF : f->d.mps;
        p->period = info.poll_frame ? 1u : f->period_us / us_per;
        if (!p->period) p->period = 1;
        HAL_HCD_HC_Init(&hhcd, p->ch, f->d.ep, dev_addr, (uint8_t)info.speed, EP_TYPE_INTR, p->mps);
        hhcd.hc[p->ch].toggle_in = 0;
        p->next_due = sof_count + 1u;
        p->active = 1;
        pipe_submit(p);
        k++;
    }
    irq_mask_restore(m);
}

static void report_configured(void)
{
    out("DUT;state=configured;vid=%04x;pid=%04x;speed=%s;ifaces=%u;poll=%s", info.vid, info.pid,
        speed_name(info.speed), info.nif, info.poll_frame ? "frame" : "binterval");
    for (int i = 0; i < info.nif; i++) {
        const struct usbh_ifc *f = &info.ifc[i];
        out("DUTIF;if=%u;ep=0x%02x;mps=%u;mult=%u;binterval=%u;period_us=%lu;proto=%s;polled=%u;xy=%u;buttons=%u;keys=%u;ids=%u%s%s%s",
            f->d.number, f->d.ep, f->d.mps, f->d.mult, f->d.binterval, (unsigned long)f->period_us,
            f->unusable ? "none" : f->boot ? "boot" : "report", f->polled, f->layout.has_xy, f->layout.has_buttons,
            f->layout.has_keys, f->layout.uses_ids ? f->layout.nid : 0, f->layout.truncated ? ";truncated=1" : "",
            f->unusable ? ";err=" : "", f->unusable ? f->unusable : "");
    }
}

void usbh_poll(uint64_t now)
{
    if (info.state == USBH_OFF) return;
    if (ev_disconnect) {
        ev_disconnect = 0;
        ev_connect = 0;
        pipes_stop();
        ct.st = CT_IDLE;
        if (info.state != USBH_IDLE) out("DUT;state=detached");
        uint8_t pf = info.poll_frame;
        memset(&info, 0, sizeof(info));
        info.poll_frame = pf;
        info.state = USBH_IDLE;
        step = E_NONE;
        return;
    }
    if (ev_connect && step == E_NONE && info.state == USBH_IDLE) {
        ev_connect = 0;
        info.state = USBH_ENUM;
        attempts = 0;
        step = E_DEBOUNCE;
        step_at = now + ms_to_ticks(200); /* USB 2.0 7.1.7.3: 100 ms debounce */
        out("DUT;state=attached");
    }
    int r;
    switch (step) {
    case E_NONE:
    case E_DONE:
        break;
    case E_DEBOUNCE:
        if (now >= step_at) step = E_RESET, step_at = now;
        break;
    case E_RESET: { /* port reset 50 ms (USB 2.0 7.1.7.5: >= 10 ms at the root port) */
        if (now < step_at) break;
        pipes_stop();
        uint32_t h = HPRT & ~HPRT_W1C;
        ev_enabled = 0;
        HPRT = h | USB_OTG_HPRT_PRST;
        step = E_RESET_WAIT;
        step_at = now + ms_to_ticks(50);
        reported = 0;
        break;
    }
    case E_RESET_WAIT:
        if (now < step_at) break;
        if (!reported) {
            uint32_t h = HPRT & ~HPRT_W1C;
            HPRT = h & ~USB_OTG_HPRT_PRST;
            reported = 1;
            step_at = now + ms_to_ticks(20); /* reset recovery 10 ms (+ margin) */
            break;
        }
        if (!ev_enabled) {
            if (now > step_at + ms_to_ticks(500)) restart(now, "no_enable");
            break;
        }
        info.speed = (enum hid_speed)HAL_HCD_GetCurrentSpeed(&hhcd);
        dev_addr = 0;
        mps0 = info.speed == HID_SPEED_HIGH ? 64 : 8;
        ep0_init();
        ct_start(0x80, 6, 0x0100, 0, 8, now); /* GET_DESCRIPTOR device, 8 bytes */
        step = E_DEV8;
        break;
    case E_DEV8:
        if ((r = ct_poll(now)) < CT_OK) break;
        if (r != CT_OK || ct.got < 8) {
            restart(now, "dev8");
            break;
        }
        if (ctl_buf[4] == 0x09) { /* hub */
            fail("hub");
            break;
        }
        mps0 = ctl_buf[7] ? ctl_buf[7] : 8;
        ct_start(0x00, 5, 1, 0, 0, now); /* SET_ADDRESS 1 */
        step = E_ADDR;
        break;
    case E_ADDR:
        if ((r = ct_poll(now)) < CT_OK) break;
        if (r != CT_OK) {
            restart(now, "addr");
            break;
        }
        step = E_ADDR_WAIT;
        step_at = now + ms_to_ticks(5); /* SET_ADDRESS recovery 2 ms */
        break;
    case E_ADDR_WAIT:
        if (now < step_at) break;
        dev_addr = 1;
        ep0_init();
        ct_start(0x80, 6, 0x0100, 0, 18, now);
        step = E_DEV18;
        break;
    case E_DEV18:
        if ((r = ct_poll(now)) < CT_OK) break;
        if (r != CT_OK || ct.got < 18) {
            restart(now, "dev18");
            break;
        }
        info.vid = (uint16_t)(ctl_buf[8] | ctl_buf[9] << 8);
        info.pid = (uint16_t)(ctl_buf[10] | ctl_buf[11] << 8);
        ct_start(0x80, 6, 0x0200, 0, 9, now);
        step = E_CFG9;
        break;
    case E_CFG9:
        if ((r = ct_poll(now)) < CT_OK) break;
        if (r != CT_OK || ct.got < 9) {
            restart(now, "cfg9");
            break;
        }
        ct_start(0x80, 6, 0x0200, 0, (uint16_t)(ctl_buf[2] | ctl_buf[3] << 8), now);
        step = E_CFG;
        break;
    case E_CFG:
        if ((r = ct_poll(now)) < CT_OK) break;
        if (r != CT_OK || hid_parse_config(ctl_buf, ct.got, &cfg) != 0) {
            restart(now, "cfg");
            break;
        }
        if (!cfg.n) {
            fail("no_hid");
            break;
        }
        info.nif = cfg.n;
        for (int i = 0; i < cfg.n; i++) {
            info.ifc[i].d = cfg.ifc[i];
            info.ifc[i].period_us = hid_poll_period_us(info.speed, cfg.ifc[i].binterval);
        }
        ct_start(0x00, 9, cfg.value, 0, 0, now); /* SET_CONFIGURATION */
        step = E_SETCFG;
        break;
    case E_SETCFG:
        if ((r = ct_poll(now)) < CT_OK) break;
        if (r != CT_OK) {
            restart(now, "setcfg");
            break;
        }
        cur_if = 0;
        if_start(now);
        break;
    case E_IF_IDLE: /* a STALL is allowed (SET_IDLE is optional for mice) */
        if ((r = ct_poll(now)) < CT_OK) break;
        if (info.ifc[cur_if].d.subclass == 1) { /* boot interface: make sure it is in report protocol */
            ct_start(0x21, 0x0B, 1, info.ifc[cur_if].d.number, 0, now);
            step = E_IF_PROTO;
            break;
        }
        /* fall through */
    case E_IF_PROTO:
        if (step == E_IF_PROTO && (r = ct_poll(now)) < CT_OK) break;
        if (info.ifc[cur_if].d.rdesc_len) {
            ct_start(0x81, 6, 0x2200, info.ifc[cur_if].d.number, info.ifc[cur_if].d.rdesc_len, now);
            step = E_IF_RDESC;
        } else {
            step = E_IF_BOOT, step_at = now;
        }
        break;
    case E_IF_RDESC: {
        if ((r = ct_poll(now)) < CT_OK) break;
        struct usbh_ifc *f = &info.ifc[cur_if];
        if (r == CT_OK) hid_parse_report(ctl_buf, ct.got, &f->layout);
        if (!(f->layout.has_xy || f->layout.has_buttons || f->layout.has_keys) && f->d.subclass == 1 &&
            (f->d.protocol == 1 || f->d.protocol == 2)) {
            step = E_IF_BOOT;
            step_at = now;
            break;
        }
        cur_if++;
        if_start(now);
        break;
    }
    case E_IF_BOOT: { /* no usable report descriptor: boot protocol, fixed layout */
        struct usbh_ifc *f = &info.ifc[cur_if];
        if (f->d.subclass != 1 || (f->d.protocol != 1 && f->d.protocol != 2)) {
            cur_if++;
            if_start(now);
            break;
        }
        ct_start(0x21, 0x0B, 0, f->d.number, 0, now); /* SET_PROTOCOL boot */
        step = E_IF_BOOT_WAIT;
        break;
    }
    case E_IF_BOOT_WAIT: {
        if ((r = ct_poll(now)) < CT_OK) break;
        struct usbh_ifc *f = &info.ifc[cur_if];
        if (r == CT_OK) {
            f->boot = 1;
            hid_layout_boot(f->d.protocol, &f->layout);
        } else if (!(f->layout.has_xy || f->layout.has_buttons || f->layout.has_keys)) {
            /* the device refused boot protocol and its report descriptor
             * gave nothing usable: decoding its reports with the boot
             * layout would be wrong, so the interface is not used */
            f->unusable = "set_protocol";
        } /* else: stays in report protocol with the parsed descriptor */
        cur_if++;
        if_start(now);
        break;
    }
    case E_START: {
        pipes_start();
        int any = 0;
        for (int i = 0; i < info.nif; i++) any |= info.ifc[i].polled;
        report_configured(); /* DUTIF lines carry each unusable interface's err= */
        if (!any) { /* nothing to measure: say so instead of looking configured */
            fail("no_usable_iface");
            break;
        }
        info.state = USBH_RUN;
        step = E_DONE;
        break;
    }
    }
}

/* ------------------------------------------------------------ start / stop */
extern void ulpi_msp_init(uint32_t irq_prio); /* usbd_conf.c: ULPI pins, clocks, NVIC */

void HAL_HCD_MspInit(HCD_HandleTypeDef *h)
{
    (void)h;
    ulpi_msp_init(IRQ_PRIO_USBH);
}

void usbh_start(void)
{
    memset(&info, 0, sizeof(info));
    memset(pipes, 0, sizeof(pipes));
    r_head = r_tail = 0;
    gap_next = 0;
    step = E_NONE;
    ev_connect = ev_disconnect = ev_enabled = 0;
    hhcd.Instance = USB1_OTG_HS;
    hhcd.Init.Host_channels = 16;
    hhcd.Init.speed = HCD_SPEED_HIGH;
    hhcd.Init.dma_enable = DISABLE;
    hhcd.Init.phy_itface = USB_OTG_ULPI_PHY;
    hhcd.Init.Sof_enable = DISABLE;
    hhcd.Init.low_power_enable = DISABLE;
    hhcd.Init.vbus_sensing_enable = DISABLE;
    hhcd.Init.use_external_vbus = ENABLE; /* PHY CPEN drives the TPS2051C */
    hhcd.State = HAL_HCD_STATE_RESET;
    if (HAL_HCD_Init(&hhcd) != HAL_OK) {
        info.state = USBH_ERROR;
        info.err = "init";
        return;
    }
    info.state = USBH_IDLE;
    HAL_HCD_Start(&hhcd); /* port power on, interrupts on */
}

void usbh_stop(void)
{
    if (info.state == USBH_OFF) return;
    pipes_stop();
    HAL_HCD_Stop(&hhcd);
    HAL_HCD_DeInit(&hhcd);
    memset(&info, 0, sizeof(info));
    info.state = USBH_OFF;
    step = E_NONE;
}
