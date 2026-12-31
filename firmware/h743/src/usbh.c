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
 * High-bandwidth interrupt IN (HS, wMaxPacketSize bits 12..11 = mult > 0):
 * one request is one service interval with up to mult+1 transactions in the
 * same microframe. HCCHAR.MC = mult+1 and PKTCNT = mult+1 (XFRSIZ =
 * (mult+1) x MPS); the core issues the IN tokens back to back and stops at a
 * short packet, a NAK or after mult+1 packets, like an EHCI/xHCI host. Every
 * DATA packet is its own report, stamped at its own GRXSTSP pop (the RX
 * FIFO holds one entry per packet), so the matcher, POLLRATE and RPTLOG see
 * each one. Data PIDs: USB 2.0 5.9.1 keeps DATA0/DATA1 toggle sequencing per
 * transaction for high-bandwidth interrupt endpoints (DATA2/MDATA are the
 * isochronous scheme); the host's next PID is taken from the PID of the last
 * packet the core accepted (GRXSTSP.DPID), not from HAL's one flip per
 * request, so 2 or 3 packets in a microframe keep the sequence; an accepted
 * zero-length packet advances it too (it is a transaction, not a report).
 * At XFRC a high-bandwidth channel is halted and reused only after its CHH
 * (RM0433: the core does not disable it, e.g. after a short first packet). A DATA2 or
 * MDATA packet is still reported and counted (usbh_pid_odd). The RX FIFO is
 * resized at start (3200 bytes) so 3 x 1024-byte packets of one microframe
 * fit even if the handler is late. Built with -DUSBH_HB=0 the old single
 * transaction is used and DUTIF says hb=unsupported (never silent).
 * All transactions of a microframe go out back to back at the service, so
 * the latency-derived rate (1e6/(sqrt(12) sigma)) of a 2 x 8 kHz device is
 * far below 16 kHz (hardware/sim/poll_error_budget.py, README).
 *
 * Enumeration (ENUM, ENUMERATION.md): by default the request sequence and
 * timing of a Windows 10/11 PC (usbhub3 + hidusb/kbdhid), so a device cannot
 * tell this host from a PC: 64-byte first device descriptor read, second
 * reset at low/full speed, 255-byte configuration read, MS OS 0xEE / serial
 * / language / BOS / product strings, no SET_PROTOCOL, report descriptor
 * length + 0x40, keyboard lock-LED output report, ms gaps between requests.
 * Every optional request may STALL, fail or time out. ENUM MIN: the 0.11.3
 * minimal sequence (debugging).
 *
 * Out of scope: hubs (a hub is refused with reason=hub), isochronous,
 * remote wakeup, suspend. */
#include "usbh.h"
#include "strnorm.h"

#include <stdio.h>
#include <string.h>

#include "board.h"
#include "ctl.h"
#include "irq.h"
#include "stm32h7xx_hal.h"
#include "timebase.h"

HCD_HandleTypeDef hhcd;

static struct usbh_info info;
static struct usbh_desc desc; /* DUTINFO: copies of what the enumeration read (no extra requests) */

/* ------------------------------------------------------------ report ring (ISR -> main loop) */
/* 1024 x 80 bytes: 42 ms of reports at 24 kHz (mult 2), 64 ms at 16 kHz,
 * longer than the worst main-loop stall: all CDC writes of one pass wait
 * at most 20 ms together (txpace.h) */
#define RING 1024u
static struct usbh_rpt ring[RING];
static volatile uint32_t r_head, r_tail, lost, resync, pid_odd, q_max;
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
    uint32_t depth = (n + RING - r_tail) % RING;
    if (depth > q_max) q_max = depth;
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
uint32_t usbh_pid_odd(void) { return pid_odd; }
uint32_t usbh_queue_max(void) { return q_max; }
void usbh_queue_max_reset(void) { q_max = 0; }
const struct usbh_info *usbh_info(void) { return &info; }
const struct usbh_desc *usbh_desc(void) { return &desc; }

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
#define PIPE_BUF 1024u /* HAL never writes it (the ISR reads the FIFO): length only */

struct pipe {
    volatile uint8_t active, busy, resubmit, stalled;
    uint8_t ifc, ch;
    uint16_t mps;
    uint8_t ntx;                /* transactions per request: 1, or mult+1 (high-bandwidth) */
    uint8_t toggle;             /* next IN data PID: 0 = DATA0, 1 = DATA1 */
    uint32_t period;            /* (micro)frames */
    uint32_t sched, next_due;   /* SOF counts */
    uint8_t got;                /* DATA packets (zero-length ones too) the current request has received */
    uint8_t halting;            /* high-bandwidth XFRC seen, halt requested: wait for CHH before reuse (2: overdue) */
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
    /* multi count: HAL_HCD_HC_Init writes MC = 1; StartXfer keeps it */
    uint32_t c = HC_REG(p->ch)->HCCHAR & ~(USB_OTG_HCCHAR_MC | USB_OTG_HCCHAR_CHENA | USB_OTG_HCCHAR_CHDIS);
    HC_REG(p->ch)->HCCHAR = c | ((uint32_t)p->ntx << USB_OTG_HCCHAR_MC_Pos);
    hhcd.hc[p->ch].toggle_in = p->toggle; /* data PID from the last accepted packet */
    HAL_HCD_HC_SubmitRequest(&hhcd, p->ch, 1, EP_TYPE_INTR, 1, pipe_buf[p - pipes], (uint16_t)(p->mps * p->ntx), 0);
}

void HAL_HCD_SOF_Callback(HCD_HandleTypeDef *h)
{
    (void)h;
    sof_count++;
    for (int i = 0; i < HID_MAX_IFACES; i++) {
        struct pipe *p = &pipes[i];
        if (!p->active) continue;
        if (p->busy && p->halting && (int32_t)(sof_count - p->sched) > (int32_t)(p->period + 8u)) {
            /* high-bandwidth halt without its CHH (should not happen): the
             * channel may still be live, so never reprogram it; ask again,
             * count it once as a possible loss */
            if (p->halting == 1u) {
                lost++;
                gap_next = 1;
                p->halting = 2;
            }
            (void)USB_HC_Halt(USB1_OTG_HS, p->ch);
            p->sched = sof_count;
            continue;
        }
        if (p->busy && (int32_t)(sof_count - p->sched) > (int32_t)(p->period + 8u)) {
            /* no completion, NAK or error for this request (should not
             * happen): halt and start over, count it as a possible loss */
            HAL_HCD_HC_Halt(&hhcd, p->ch);
            p->busy = 0;
            p->halting = 0;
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
    if (p->halting) {
        /* the CHH of the halt requested at XFRC (HAL reports it as URB_DONE
         * again): the channel is disabled now and may be reprogrammed */
        p->halting = 0;
        p->busy = 0;
        p->next_due = p->sched + p->period;
        p->resubmit = 1;
        return;
    }
    if (u == URB_DONE && p->ntx > 1u) {
        /* RM0433 (OTG host, halting a channel): a high-bandwidth periodic IN
         * channel is not disabled by the core at XFRC (e.g. a short first
         * packet with PKTCNT left); CubeH7's interrupt XFRC path reports
         * URB_DONE without a halt. Disable it and recycle it only at CHH, so
         * HCTSIZ/HCCHAR of the next service are never written while the
         * channel is live. */
        if (!p->got) resync++;
        p->halting = 1;
        (void)USB_HC_Halt(USB1_OTG_HS, p->ch);
        return;
    }
    p->busy = 0;
    p->next_due = p->sched + p->period;
    switch (u) {
    case URB_DONE:
        /* the reports went to the ring at their pops (rx_drain); a completion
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
        if (pktsts != GRXSTS_PKTSTS_IN) continue; /* XFRC/halt markers, toggle errors */
        HCD_HCTypeDef *hc = &hhcd.hc[ch];
        struct pipe *p = pipe_of((uint8_t)ch);
        if (p) {
            /* the core ACKed this packet with this PID, zero-length or not:
             * the endpoint's next one is the other toggle (DATA2/MDATA: not
             * an interrupt PID, keep the toggle). Before the ZLP filter, or
             * the next submit would ask for the PID just used and the
             * device's next report would be dropped as a repeat. */
            uint32_t dpid = (st & USB_OTG_GRXSTSP_DPID) >> USB_OTG_GRXSTSP_DPID_Pos;
            if (dpid == 0u) p->toggle = 1;
            else if (dpid == 2u) p->toggle = 0;
            else pid_odd++;
            int mine = p->busy && !p->halting && p->got < p->ntx; /* a transaction of the request in flight */
            if (mine) {
                p->got++;
                hc->xfer_count += bcnt;
                if (bcnt == p->mps && p->got < p->ntx && (HC_REG(ch)->HCTSIZ & USB_OTG_HCTSIZ_PKTCNT) >> 19) {
                    /* high-bandwidth: more transactions in this microframe,
                     * re-activate the channel (HAL's RXFLVL handler does, after
                     * the read; here before it, so the next IN token is not
                     * held back by up to 256 FIFO word reads: the RX FIFO has
                     * room for the next packet) */
                    uint32_t c = HC_REG(ch)->HCCHAR;
                    c &= ~USB_OTG_HCCHAR_CHDIS;
                    c |= USB_OTG_HCCHAR_CHENA;
                    HC_REG(ch)->HCCHAR = c;
                }
            }
            if (!bcnt) continue; /* zero-length packet: a transaction, no report */
            /* interrupt IN: this packet is one report, on its own */
            (void)USB_ReadPacket(USB1_OTG_HS, rx_pkt, (uint16_t)bcnt);
            if (!mine) resync++; /* no request waiting for it: still reported, never merged */
            ring_push(p->ifc, t, rx_pkt, bcnt);
            continue;
        }
        if (!bcnt) continue;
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
/* CT_PEND: set up, waiting for its start time (the Windows-like profile
 * leaves ms-scale gaps between requests, like a PC's hub driver; MIN sends
 * at once). Data stage IN or OUT (OUT only for SET_REPORT). */
enum { CT_IDLE, CT_PEND, CT_SETUP, CT_DATA, CT_STATUS, CT_OK, CT_STALL, CT_FAIL };
static struct {
    int st;
    uint8_t setup[8];
    uint8_t *buf;
    uint16_t len, got;
    uint8_t in, tries;
    uint64_t deadline, start_at;
} ct;
static uint8_t ctl_buf[1024] __attribute__((aligned(32)));
static uint8_t dev_addr, mps0;

/* a string descriptor the enumeration read (ctl_buf, got bytes): its UTF-16LE payload length
 * (whole code units, cut at USBH_STR_KEEP), -1 if it is not a string descriptor */
static int desc_str_len(uint16_t got)
{
    if (got < 2 || ctl_buf[1] != 3) return -1;
    uint16_t n = ctl_buf[0] < got ? ctl_buf[0] : got;
    n = n >= 2 ? (uint16_t)(n - 2u) : 0u;
    n &= (uint16_t)~1u; /* whole code units */
    return n > USBH_STR_KEEP ? (int)USBH_STR_KEEP : (int)n;
}
/* the serial number, normalized and folded (strnorm.h), only while the string requests run: the
 * product string is compared with it whichever arrives second, then it is wiped (ser_wipe) */
static uint16_t ser_fold[STRNORM_MAX];
static uint8_t ser_fold_n, ser_fold_ok;
static void ser_wipe(void)
{
    memset(ser_fold, 0, sizeof ser_fold);
    ser_fold_n = 0, ser_fold_ok = 0;
}
static void product_vs_serial(void)
{
    if (!desc.product_ok || !ser_fold_ok) return;
    uint16_t p[STRNORM_MAX];
    unsigned pn = strnorm(desc.product, desc.product_len, p, STRNORM_MAX);
    strnorm_fold(p, pn);
    desc.product_is_serial = (uint8_t)strnorm_product_is_serial(p, pn, ser_fold, ser_fold_n);
    if (desc.product_is_serial) { /* it carries the serial: not kept either (product_ok stays: it was read) */
        memset(desc.product, 0, sizeof desc.product);
        desc.product_len = 0;
    }
}
/* the product string: kept as read */
static void desc_keep_product(uint16_t got)
{
    int n = desc_str_len(got);
    if (n < 0) return;
    memcpy(desc.product, ctl_buf + 2, (unsigned)n);
    desc.product_len = (uint8_t)n, desc.product_ok = 1;
    product_vs_serial();
}
/* the serial number string: never kept in usbh_desc (0.11.10), only that it was read and its length;
 * its normalized form waits in ser_fold for the product comparison (0.11.11) */
static void desc_note_serial(uint16_t got)
{
    int n = desc_str_len(got);
    if (n < 0) return;
    desc.serial_len = (uint8_t)n, desc.serial_ok = 1;
    ser_fold_n = (uint8_t)strnorm(ctl_buf + 2, (unsigned)n, ser_fold, STRNORM_MAX);
    strnorm_fold(ser_fold, ser_fold_n);
    ser_fold_ok = 1;
    product_vs_serial();
}

struct opt_req {
    uint8_t rt, req;
    uint16_t val, idx, len;
    uint8_t bos_hdr; /* BOS header: the full BOS (wTotalLength) follows when it is longer */
};
/* enumeration state of the Windows-like profile: what the device descriptor
 * said, the optional hub-driver requests still to send, the counters DUTENUM
 * prints (reqs/stalls/fails count every control transfer, both profiles) */
static struct {
    uint16_t bcd_usb, bcd_dev;
    uint8_t i_product, i_serial, mps0;
    uint8_t reset2;          /* the port reset in progress is the second one: SET_ADDRESS follows */
    /* compatibility fallback (bounded: set once per attach, kept over the
     * retries): the 64-byte device / 255-byte configuration probe failed
     * without a usable prefix, so the retries read 8 then 18 / 9 then
     * wTotalLength like 0.11.3 */
    uint8_t compat_dev, compat_cfg;
    uint16_t cfg_total;
    uint8_t nopt, iopt, bos_full;
    struct opt_req opt[8];
    uint16_t reqs, stalls, fails, resets;
    uint64_t t0;
} we;

/* ------------------------------------------------------------ enumeration profile */
static uint8_t enum_mode = USBH_ENUM_WIN, enum_leds;
static uint8_t act_mode = USBH_ENUM_WIN; /* profile of the enumeration in progress (latched at attach) */
static uint8_t act_leds;                 /* lock-LED byte of the enumeration in progress (latched at attach) */
static uint32_t enum_rng = 0x9E3779B9u; /* xorshift32: gaps and delays of the Windows-like profile */

static uint32_t rnd(void)
{
    uint32_t x = enum_rng;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return enum_rng = x;
}

static uint64_t us_ticks(uint32_t us) { return ms_to_ticks(us / 1000u) + ms_to_ticks(1) * (us % 1000u) / 1000u; }

/* uniform in [lo, hi] microseconds, as timer ticks */
static uint64_t us_rand(uint32_t lo_us, uint32_t hi_us)
{
    return us_ticks(lo_us + (hi_us > lo_us ? rnd() % (hi_us - lo_us + 1u) : 0u));
}

/* Windows-like timing (docs: firmware/h743/ENUMERATION.md). Delays are the
 * USB 2.0 minimum plus 0..15 ms (Windows 8+: "0-15 ms" over the spec);
 * request gaps and the driver-load pause are not published: placeholders to
 * tune against an analyzer capture (hardware/README.md bring-up). */
#define WIN_GAP_US_MIN 1000u   /* between two control transfers */
#define WIN_GAP_US_MAX 3000u
#define WIN_DRV_US_MIN 20000u  /* hub driver done -> class driver's SET_CONFIGURATION */
#define WIN_DRV_US_MAX 60000u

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
        if (ct.in) {
            hhcd.hc[CH_IN0].toggle_in = 1;
            submit_locked(CH_IN0, 1, 1, ct.buf, ct.len);
        } else { /* OUT data (DATA1), one packet: SET_REPORT payloads are short */
            hhcd.hc[CH_OUT0].toggle_out = 1;
            submit_locked(CH_OUT0, 0, 1, ct.buf, ct.len);
        }
        break;
    case CT_STATUS:
        if (ct.in && ct.len) { /* IN data -> zero-length OUT status (DATA1) */
            submit_locked(CH_OUT0, 0, 1, 0, 0);
        } else { /* no data or OUT data -> zero-length IN status (DATA1) */
            hhcd.hc[CH_IN0].toggle_in = 1;
            submit_locked(CH_IN0, 1, 1, ctl_buf, 0);
        }
        break;
    default: break;
    }
}

/* out: OUT data stage payload (len bytes, copied), 0 for IN / no data */
static void ct_start_data(uint8_t rt, uint8_t req, uint16_t val, uint16_t idx, uint16_t len, const uint8_t *out,
                          uint64_t now)
{
    ct.setup[0] = rt, ct.setup[1] = req;
    ct.setup[2] = (uint8_t)val, ct.setup[3] = (uint8_t)(val >> 8);
    ct.setup[4] = (uint8_t)idx, ct.setup[5] = (uint8_t)(idx >> 8);
    ct.setup[6] = (uint8_t)len, ct.setup[7] = (uint8_t)(len >> 8);
    ct.in = (rt & 0x80) != 0;
    ct.buf = ctl_buf;
    ct.len = len > sizeof(ctl_buf) ? sizeof(ctl_buf) : len;
    if (out && !ct.in) memcpy(ctl_buf, out, ct.len);
    ct.got = 0;
    ct.tries = 0;
    we.reqs++;
    if (act_mode == USBH_ENUM_WIN) { /* a PC never sends requests back to back */
        ct.st = CT_PEND;
        ct.start_at = now + us_rand(WIN_GAP_US_MIN, WIN_GAP_US_MAX);
        return;
    }
    ct_stage(CT_SETUP, now);
}

static void ct_start(uint8_t rt, uint8_t req, uint16_t val, uint16_t idx, uint16_t len, uint64_t now)
{
    ct_start_data(rt, req, val, idx, len, 0, now);
}

/* an IN data stage that fails keeps what it delivered so far in ct.got (the
 * longest prefix over its tries): a CT_FAIL / CT_STALL with ct.got > 0 still
 * has those bytes in ctl_buf. Windows reads the first 8 bytes of the device
 * descriptor and tolerates an error after them (E_DEV64). */
static void ct_keep_partial(void)
{
    uint16_t n = (uint16_t)HAL_HCD_HC_GetXferCount(&hhcd, CH_IN0);
    if (n > ct.len) n = ct.len;
    if (n > ct.got) ct.got = n;
}

/* advance the transfer: CT_OK / CT_STALL / CT_FAIL when finished */
static int ct_poll(uint64_t now)
{
    if (ct.st >= CT_OK || ct.st == CT_IDLE) return ct.st;
    if (ct.st == CT_PEND) {
        if (now < ct.start_at) return ct.st;
        ct_stage(CT_SETUP, now);
        return ct.st;
    }
    uint8_t ch = ct.st == CT_SETUP                         ? CH_OUT0
                 : ct.st == CT_DATA                        ? (ct.in ? CH_IN0 : CH_OUT0)
                 : (ct.in && ct.len)                       ? CH_OUT0
                                                           : CH_IN0;
    HCD_URBStateTypeDef u = HAL_HCD_HC_GetURBState(&hhcd, ch);
    if (u == URB_DONE) {
        if (ct.st == CT_SETUP) ct_stage(ct.len ? CT_DATA : CT_STATUS, now);
        else if (ct.st == CT_DATA) {
            ct.got = ct.in ? (uint16_t)HAL_HCD_HC_GetXferCount(&hhcd, CH_IN0) : ct.len;
            ct_stage(CT_STATUS, now);
        } else ct.st = CT_OK;
    } else if (u == URB_STALL) {
        if (ct.st == CT_DATA && ct.in) ct_keep_partial();
        ct.st = CT_STALL;
        we.stalls++;
    } else if (u == URB_ERROR) { /* three transaction errors: redo the stage */
        if (ct.st == CT_DATA && ct.in) ct_keep_partial();
        if (++ct.tries > 3) ct.st = CT_FAIL, we.fails++;
        else ct_stage(ct.st, now);
    } else if (u == URB_NOTREADY && ch == CH_OUT0 && now <= ct.deadline) {
        /* OUT NAKed (OUT data or status stage): send it again, same
         * deadline (IN NAKs are re-activated by HAL) */
        uint64_t d = ct.deadline;
        ct_stage(ct.st, now);
        ct.deadline = d;
    } else if (now > ct.deadline) {
        if (ct.st == CT_DATA && ct.in) ct_keep_partial();
        HAL_HCD_HC_Halt(&hhcd, ch);
        ct.st = CT_FAIL;
        we.fails++;
    }
    return ct.st;
}

/* ------------------------------------------------------------ port and enumeration */
#define HPRT (*(__IO uint32_t *)(USB1_OTG_HS_PERIPH_BASE + USB_OTG_HOST_PORT_BASE))
#define HPRT_W1C (USB_OTG_HPRT_PENA | USB_OTG_HPRT_PCDET | USB_OTG_HPRT_PENCHNG | USB_OTG_HPRT_POCCHNG)

enum {
    E_NONE, E_DEBOUNCE, E_RESET, E_RESET_WAIT, E_DEV8, E_ADDR, E_ADDR_WAIT, E_DEV18, E_CFG9, E_CFG, E_SETCFG,
    E_IF_IDLE, E_IF_PROTO, E_IF_RDESC, E_IF_BOOT, E_IF_BOOT_WAIT, E_START, E_DONE,
    /* Windows-like profile only */
    E_DEV64, E_CFG255, E_OPT, E_DRV_WAIT, E_IF_LED, E_IF_LED_OUT,
};
static const char *const step_name[] = {"none",  "debounce", "reset", "reset", "dev8", "addr",  "addr",
                                        "dev18", "cfg9",     "cfg",   "setcfg", "idle", "proto", "rdesc",
                                        "boot",  "boot",     "start", "done",
                                        "dev64", "cfg255",   "opt",   "drv",   "led",  "led"};
static volatile uint8_t ev_connect, ev_disconnect, ev_enabled;
static int step, cur_if, attempts;
static uint64_t step_at;
static uint8_t reported;
static struct hid_config cfg;


/* VID/PID/bcdDevice seen since boot: Windows asks for the MS OS string
 * descriptor (0xEE) only the first time it sees a VID/PID/revision
 * (cached in the registry, UsbFlags osvc); ENUM forgets them */
#define SEEN_MAX 8
static struct { uint16_t vid, pid, rel; } seen[SEEN_MAX];
static uint8_t nseen, seen_next;

static int seen_check_add(uint16_t vid, uint16_t pid, uint16_t rel)
{
    for (int i = 0; i < nseen; i++)
        if (seen[i].vid == vid && seen[i].pid == pid && seen[i].rel == rel) return 1;
    seen[seen_next].vid = vid, seen[seen_next].pid = pid, seen[seen_next].rel = rel;
    seen_next = (uint8_t)((seen_next + 1u) % SEEN_MAX);
    if (nseen < SEEN_MAX) nseen++;
    return 0;
}

void usbh_set_enum(int mode, uint8_t leds)
{
    enum_mode = (uint8_t)(mode == USBH_ENUM_MIN ? USBH_ENUM_MIN : USBH_ENUM_WIN);
    enum_leds = leds;
    nseen = seen_next = 0;
}
int usbh_enum_mode(void) { return enum_mode; }
uint8_t usbh_enum_leds(void) { return enum_leds; }

static void opt_add(uint8_t rt, uint8_t req, uint16_t val, uint16_t idx, uint16_t len, uint8_t bos_hdr)
{
    if (we.nopt >= sizeof we.opt / sizeof we.opt[0]) return;
    we.opt[we.nopt].rt = rt, we.opt[we.nopt].req = req, we.opt[we.nopt].val = val;
    we.opt[we.nopt].idx = idx, we.opt[we.nopt].len = len, we.opt[we.nopt].bos_hdr = bos_hdr;
    we.nopt++;
}

/* The hub driver's requests after the configuration descriptor, in the
 * order of the Microsoft USB blog ("How does USB stack enumerate a device?",
 * Windows 8 changes for BOS): MS OS string 0xEE (bcdUSB > 0x0110, first
 * sight of VID/PID/rev), serial number (iSerialNumber), language IDs
 * (string 0), BOS (bcdUSB > 0x0200: 5-byte header, then wTotalLength),
 * product string (iProduct). Every one may STALL (or fail): Windows goes
 * on, so does this. */
static void opt_plan(void)
{
    we.nopt = we.iopt = 0;
    if (we.bcd_usb > 0x0110u && !seen_check_add(info.vid, info.pid, we.bcd_dev)) opt_add(0x80, 6, 0x03EE, 0, 0x12, 0);
    if (we.i_serial) opt_add(0x80, 6, (uint16_t)(0x0300u | we.i_serial), 0x0409, 0xFF, 0);
    opt_add(0x80, 6, 0x0300, 0, 0xFF, 0);
    if (we.bcd_usb > 0x0200u) opt_add(0x80, 6, 0x0F00, 0, 5, 1);
    if (we.i_product) opt_add(0x80, 6, (uint16_t)(0x0300u | we.i_product), 0x0409, 0xFF, 0);
}

static void opt_next(uint64_t now)
{
    if (we.iopt >= we.nopt) { /* hub driver done; the HID class driver loads, then configures */
        ser_wipe(); /* the string requests are over: the serial is not held any longer */
        step = E_DRV_WAIT;
        step_at = now + us_rand(WIN_DRV_US_MIN, WIN_DRV_US_MAX);
        return;
    }
    const struct opt_req *o = &we.opt[we.iopt];
    ct_start(o->rt, o->req, o->val, o->idx, o->len, now);
    step = E_OPT;
}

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
        pipes[i].halting = 0;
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

/* the 8 bytes a failed first device descriptor read delivered: a device
 * descriptor with a valid bMaxPacketSize0 (8 at low speed, 64 at high speed) */
static int dev_prefix_ok(void)
{
    uint8_t m = ctl_buf[7];
    if (ctl_buf[0] != 18 || ctl_buf[1] != 1) return 0;
    if (info.speed == HID_SPEED_LOW) return m == 8;
    if (info.speed == HID_SPEED_HIGH) return m == 64;
    return m == 8 || m == 16 || m == 32 || m == 64;
}

static void restart(uint64_t now, const char *why)
{
    if (++attempts > 3) {
        fail(why);
        return;
    }
    we.reset2 = 0; /* a retry starts over at the first reset (Windows: then always two) */
    step = E_RESET;
    step_at = now;
}

static uint8_t rdesc_exact; /* this interface's Report request is the exact-length retry */

static void if_start(uint64_t now)
{
    while (cur_if < info.nif && !info.ifc[cur_if].d.rdesc_len && info.ifc[cur_if].d.subclass != 1) cur_if++;
    if (cur_if >= info.nif) {
        step = E_START;
        return;
    }
    rdesc_exact = 0;
    /* SET_IDLE(0): report on change only (what the PC driver sets) */
    ct_start(0x21, 0x0A, 0, info.ifc[cur_if].d.number, 0, now);
    step = E_IF_IDLE;
}

/* GET_DESCRIPTOR(Report). Windows-like: wDescriptorLength + 0x40, as
 * hidusb asks (USBPcap captures; ENUMERATION.md), the device answers with
 * its real length (a short packet ends the data stage) */
static void rdesc_start(uint64_t now)
{
    uint32_t n = info.ifc[cur_if].d.rdesc_len;
    if (act_mode == USBH_ENUM_WIN && !rdesc_exact) n += 0x40u;
    if (n > 0xFFFFu) n = 0xFFFFu;
    ct_start(0x81, 6, 0x2200, info.ifc[cur_if].d.number, (uint16_t)n, now);
    step = E_IF_RDESC;
}

/* keyboard lock LEDs: the output report kbdhid sends when the keyboard starts
 * (interrupt OUT endpoint if the interface has one, else SET_REPORT(Output)) */
#define CH_LED (CH_INT0 + HID_MAX_IFACES)
static uint8_t led_buf[64] __attribute__((aligned(32)));
static uint16_t led_len;

static int led_wanted(const struct usbh_ifc *f)
{
    return act_mode == USBH_ENUM_WIN && f->layout.has_led && f->layout.led_bytes &&
           f->layout.led_bytes + (f->layout.led_rid ? 1u : 0u) <= sizeof led_buf;
}

/* interrupt OUT LED report: sent after a request gap; a NAK is retried at the
 * endpoint's service interval until LED_OUT_MS after the first submit */
#define LED_OUT_MS 300u
static uint64_t led_deadline, led_sub_at;

static void led_start(uint64_t now)
{
    const struct usbh_ifc *f = &info.ifc[cur_if];
    uint16_t n = 0;
    memset(led_buf, 0, sizeof led_buf);
    if (f->layout.led_rid) led_buf[n++] = f->layout.led_rid;
    /* bit 0 Num, 1 Caps, 2 Scroll (LED page usages 1..3) at the offsets the
     * report descriptor gives them; every other bit (vendor fields, other
     * indicators, padding) 0 */
    for (int k = 0; k < 3; k++) {
        uint16_t b = f->layout.led_bit[k];
        if (b != HID_LED_NONE && (act_leds >> k) & 1u) led_buf[n + b / 8u] |= (uint8_t)(1u << (b % 8u));
    }
    n = (uint16_t)(n + f->layout.led_bytes);
    led_len = n;
    if (f->d.ep_out) { /* interrupt OUT, after a request gap */
        step = E_IF_LED_OUT;
        step_at = now + us_rand(WIN_GAP_US_MIN, WIN_GAP_US_MAX);
        reported = 0;
        return;
    }
    ct_start_data(0x21, 0x09, (uint16_t)(0x0200u | f->layout.led_rid), f->d.number, n, led_buf, now);
    step = E_IF_LED;
}

static void led_out_submit(int first)
{
    const struct usbh_ifc *f = &info.ifc[cur_if];
    uint16_t mps = f->d.mps_out ? f->d.mps_out : 8u;
    uint32_t m = irq_mask_save();
    if (first) {
        HAL_HCD_HC_Init(&hhcd, CH_LED, f->d.ep_out, dev_addr, (uint8_t)info.speed, EP_TYPE_INTR, mps);
        hhcd.hc[CH_LED].toggle_out = 0;
    }
    HAL_HCD_HC_SubmitRequest(&hhcd, CH_LED, 0, EP_TYPE_INTR, 1, led_buf, led_len, 0);
    irq_mask_restore(m);
    if (first) we.reqs++;
}

static void if_next(uint64_t now)
{
    cur_if++;
    if_start(now);
}

/* RX FIFO layout set by usbh_start (words; the OTG_HS FIFO RAM HAL already
 * uses is 0x3E0 words: RX 0x200, NPTX 0x100, PTX 0xE0). Interrupt IN needs
 * no TX FIFO space and control OUT packets are at most 64 bytes, so RX gets
 * the room for one microframe of 3 x 1024 bytes plus status entries. */
#define RXF_WORDS 0x320u
#define NPTXF_WORDS 0x80u
#define PTXF_WORDS 0x40u

#ifndef USBH_HB
#define USBH_HB 1 /* 0: one transaction per microframe, DUTIF says hb=unsupported */
#endif

/* transactions per service interval for an interface (main loop, before the pipes start) */
static void hb_plan(struct usbh_ifc *f)
{
    f->hb = 1;
    f->hb_unsupported = 0;
    if (info.speed != HID_SPEED_HIGH || !f->d.mult) return; /* FS/LS: bits 12..11 are reserved */
    uint32_t n = f->d.mult + 1u, mps = f->d.mps ? f->d.mps : 1u;
    /* mult 3 is reserved (USB 2.0 9.6.6); data plus one status word per packet, plus the
     * completion and halt entries */
    uint32_t words = n * ((mps + 3u) / 4u + 1u) + 2u;
    if (!USBH_HB || n > 3u || words > RXF_WORDS) {
        f->hb_unsupported = 1;
        return;
    }
    f->hb = (uint8_t)n;
}

static uint32_t svc_us(const struct usbh_ifc *f)
{
    return info.poll_frame ? (info.speed == HID_SPEED_HIGH ? 125u : 1000u) : f->period_us;
}

uint32_t usbh_period_ns(const struct usbh_ifc *f) { return svc_us(f) * 1000u / (f->hb ? f->hb : 1u); }

const char *usbh_fmt_us(char *buf, unsigned size, uint32_t ns)
{
    unsigned long us = ns / 1000u, frac = ns % 1000u;
    if (!frac) {
        snprintf(buf, size, "%lu", us);
    } else {
        int w = 3;
        while (frac % 10u == 0) frac /= 10u, w--;
        snprintf(buf, size, "%lu.%0*lu", us, w, frac);
    }
    return buf;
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
        p->ntx = f->hb ? f->hb : 1u;
        p->period = info.poll_frame ? 1u : f->period_us / us_per;
        if (!p->period) p->period = 1;
        HAL_HCD_HC_Init(&hhcd, p->ch, f->d.ep, dev_addr, (uint8_t)info.speed, EP_TYPE_INTR, p->mps);
        hhcd.hc[p->ch].toggle_in = 0;
        p->toggle = 0;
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
        char per[16], hb[4];
        snprintf(hb, sizeof hb, "%u", f->hb);
        /* period_us: report period the host polls for (service interval / transactions);
         * svc_us: service interval (bInterval); hb: transactions per service interval */
        out("DUTIF;if=%u;ep=0x%02x;mps=%u;mult=%u;binterval=%u;period_us=%s;svc_us=%lu;hb=%s;proto=%s;polled=%u;xy=%u;buttons=%u;keys=%u;ids=%u%s%s%s",
            f->d.number, f->d.ep, f->d.mps, f->d.mult, f->d.binterval, usbh_fmt_us(per, sizeof per, usbh_period_ns(f)),
            (unsigned long)svc_us(f), f->hb_unsupported ? "unsupported" : hb,
            f->unusable ? "none" : f->boot ? "boot" : "report", f->polled, f->layout.has_xy, f->layout.has_buttons,
            f->layout.has_keys, f->layout.uses_ids ? f->layout.nid : 0, f->layout.truncated ? ";truncated=1" : "",
            f->unusable ? ";err=" : "", f->unusable ? f->unusable : "");
    }
}

static void report_enum(uint64_t now)
{
    /* separate line: DUT;state=configured keeps its 0.11.x format */
    out("DUTENUM;mode=%s;reqs=%u;stalls=%u;fails=%u;resets=%u;enum_ms=%lu", act_mode == USBH_ENUM_WIN ? "win" : "min",
        we.reqs, we.stalls, we.fails, we.resets, (unsigned long)((now - we.t0) / ms_to_ticks(1)));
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
        memset(&desc, 0, sizeof desc);
        ser_wipe();
        info.poll_frame = pf;
        info.state = USBH_IDLE;
        step = E_NONE;
        return;
    }
    if (ev_connect && step == E_NONE && info.state == USBH_IDLE) {
        ev_connect = 0;
        info.state = USBH_ENUM;
        attempts = 0;
        act_mode = enum_mode; /* an ENUM sent meanwhile applies to the next attach */
        act_leds = enum_leds;
        memset(&we, 0, sizeof we);
        memset(&desc, 0, sizeof desc);
        ser_wipe();
        we.t0 = now;
        enum_rng ^= (uint32_t)now ^ (uint32_t)(now >> 32);
        if (!enum_rng) enum_rng = 0x9E3779B9u;
        step = E_DEBOUNCE;
        /* USB 2.0 7.1.7.3: 100 ms debounce. Windows: 100 ms without a connect
         * change (+0..15 ms, Windows 8+); MIN: 200 ms */
        step_at = now + (act_mode == USBH_ENUM_WIN ? ms_to_ticks(100) + us_rand(0, 15000) : ms_to_ticks(200));
        out("DUT;state=attached");
    }
    const int win = act_mode == USBH_ENUM_WIN;
    int r;
    switch (step) {
    case E_NONE:
    case E_DONE:
        break;
    case E_DEBOUNCE:
        if (now >= step_at) step = E_RESET, step_at = now;
        break;
    case E_RESET: { /* port reset 50 ms (USB 2.0 7.1.7.5: TDRSTR >= 50 ms at a root port) */
        if (now < step_at) break;
        pipes_stop();
        uint32_t h = HPRT & ~HPRT_W1C;
        ev_enabled = 0;
        HPRT = h | USB_OTG_HPRT_PRST;
        step = E_RESET_WAIT;
        step_at = now + ms_to_ticks(50);
        reported = 0;
        we.resets++;
        break;
    }
    case E_RESET_WAIT:
        if (now < step_at) break;
        if (!reported) {
            uint32_t h = HPRT & ~HPRT_W1C;
            HPRT = h & ~USB_OTG_HPRT_PRST;
            reported = 1;
            /* reset recovery TRSTRCY 10 ms. MIN: 20 ms. Windows: 10 ms
             * (+0..15), and 100 ms more when enumeration is being retried */
            step_at = now + (win ? ms_to_ticks(10) + us_rand(0, 15000) + (attempts ? ms_to_ticks(100) : 0)
                                 : ms_to_ticks(20));
            break;
        }
        if (!ev_enabled) {
            if (now > step_at + ms_to_ticks(500)) restart(now, "no_enable");
            break;
        }
        info.speed = (enum hid_speed)HAL_HCD_GetCurrentSpeed(&hhcd);
        dev_addr = 0;
        if (win && we.reset2) { /* second reset done: SET_ADDRESS, EP0 size from the first read */
            we.reset2 = 0;
            mps0 = we.mps0;
            ep0_init();
            ct_start(0x00, 5, 1, 0, 0, now);
            step = E_ADDR;
            break;
        }
        if (win) {
            /* Windows: GET_DESCRIPTOR(Device) wLength 64 at address 0, EP0
             * max packet 8 (low speed) or 64 (full/high speed). Compatibility
             * retry (the 64-byte probe failed before): 8 bytes, as 0.11.3 */
            mps0 = info.speed == HID_SPEED_LOW ? 8 : 64;
            ep0_init();
            ct_start(0x80, 6, 0x0100, 0, we.compat_dev ? 8 : 64, now);
            step = E_DEV64;
            break;
        }
        mps0 = info.speed == HID_SPEED_HIGH ? 64 : 8;
        ep0_init();
        ct_start(0x80, 6, 0x0100, 0, 8, now); /* GET_DESCRIPTOR device, 8 bytes */
        step = E_DEV8;
        break;
    case E_DEV64:
    case E_DEV8:
        if ((r = ct_poll(now)) < CT_OK) break;
        /* Windows needs only the first 8 bytes (bMaxPacketSize0) and goes on
         * to the second reset when the 64-byte read errors after them: a
         * failed read whose 8-byte prefix is a device descriptor counts */
        if (step == E_DEV64 && r != CT_OK && ct.got >= 8 && dev_prefix_ok()) r = CT_OK;
        if (r != CT_OK || ct.got < 8) {
            if (step == E_DEV64 && !we.compat_dev) we.compat_dev = 1; /* retries: 8 bytes */
            restart(now, step == E_DEV64 ? "dev64" : "dev8");
            break;
        }
        if (ctl_buf[4] == 0x09) { /* hub */
            fail("hub");
            break;
        }
        mps0 = ctl_buf[7] ? ctl_buf[7] : 8;
        if (step == E_DEV64 && (info.speed != HID_SPEED_HIGH || attempts)) {
            /* Windows 8+: second port reset for low/full speed only (high
             * speed: none, unless enumeration is being retried) */
            we.mps0 = mps0;
            we.reset2 = 1;
            step = E_RESET;
            step_at = now + us_rand(WIN_GAP_US_MIN, WIN_GAP_US_MAX);
            break;
        }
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
        /* SET_ADDRESS recovery 2 ms (USB 2.0 9.2.6.3). MIN: 5 ms. Windows:
         * "at least 10 ms" (+0..15) */
        step_at = now + (win ? ms_to_ticks(10) + us_rand(0, 15000) : ms_to_ticks(5));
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
        memcpy(desc.dev, ctl_buf, 18);
        desc.dev_ok = 1;
        info.vid = (uint16_t)(ctl_buf[8] | ctl_buf[9] << 8);
        info.pid = (uint16_t)(ctl_buf[10] | ctl_buf[11] << 8);
        we.bcd_usb = (uint16_t)(ctl_buf[2] | ctl_buf[3] << 8);
        we.bcd_dev = (uint16_t)(ctl_buf[12] | ctl_buf[13] << 8);
        we.i_product = ctl_buf[15];
        we.i_serial = ctl_buf[16];
        if (win && !we.compat_cfg) { /* Windows: 255 bytes first ("for compatibility reasons") */
            ct_start(0x80, 6, 0x0200, 0, 0xFF, now);
            step = E_CFG255;
            break;
        }
        /* MIN, or the compatibility retry of WIN: 9 bytes, then wTotalLength */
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
    case E_CFG255:
        if ((r = ct_poll(now)) < CT_OK) break;
        if (ct.got < 9 || ctl_buf[0] < 9 || ctl_buf[1] != 2) {
            we.compat_cfg = 1; /* retries: 9 bytes, then wTotalLength */
            restart(now, "cfg255");
            break;
        }
        we.cfg_total = (uint16_t)(ctl_buf[2] | ctl_buf[3] << 8);
        if (r != CT_OK || we.cfg_total > ct.got) {
            /* longer than 255 (or short read), or an error after the 9-byte
             * header: again with wTotalLength */
            if (we.cfg_total < 9) {
                we.compat_cfg = 1;
                restart(now, "cfg255");
                break;
            }
            ct_start(0x80, 6, 0x0200, 0, we.cfg_total, now);
            step = E_CFG;
            break;
        }
        /* the whole descriptor is in ctl_buf */
        /* fall through */
    case E_CFG:
        if (step == E_CFG && (r = ct_poll(now)) < CT_OK) break;
        if ((step == E_CFG && r != CT_OK) || hid_parse_config(ctl_buf, ct.got, &cfg) != 0) {
            desc.cfg_len = 0;
            restart(now, step == E_CFG255 ? "cfg255" : "cfg");
            break;
        }
        if (!cfg.n) {
            fail("no_hid");
            break;
        }
        desc.cfg_total = (uint16_t)(ctl_buf[2] | ctl_buf[3] << 8);
        desc.cfg_len = (uint16_t)(ct.got < USBH_CFG_KEEP ? ct.got : USBH_CFG_KEEP);
        memcpy(desc.cfg, ctl_buf, desc.cfg_len);
        info.nif = cfg.n;
        for (int i = 0; i < cfg.n; i++) {
            info.ifc[i].d = cfg.ifc[i];
            info.ifc[i].period_us = hid_poll_period_us(info.speed, cfg.ifc[i].binterval);
            hb_plan(&info.ifc[i]);
        }
        if (win) { /* hub driver: strings, MS OS, BOS; then the class driver configures */
            opt_plan();
            opt_next(now);
            break;
        }
        ct_start(0x00, 9, cfg.value, 0, 0, now); /* SET_CONFIGURATION */
        step = E_SETCFG;
        break;
    case E_OPT: { /* optional: a STALL, an error or a timeout only moves on */
        if ((r = ct_poll(now)) < CT_OK) break;
        const struct opt_req *o = &we.opt[we.iopt];
        if (o->bos_hdr && !we.bos_full && r == CT_OK && ct.got >= 5 && ctl_buf[1] == 0x0F) {
            uint16_t total = (uint16_t)(ctl_buf[2] | ctl_buf[3] << 8);
            if (total > 5) {
                we.bos_full = 1;
                ct_start(0x80, 6, 0x0F00, 0, total, now);
                break;
            }
        }
        if (r == CT_OK && o->req == 6 && (o->val >> 8) == 3) { /* keep what the hub-driver strings said */
            uint8_t ix = (uint8_t)o->val;
            if (ix == 0 && ct.got >= 4 && ctl_buf[1] == 3) desc.langid = (uint16_t)(ctl_buf[2] | ctl_buf[3] << 8);
            /* a device that points iProduct at its serial number string (same index) has no
             * product name: that string is the serial and is never kept as the product */
            else if (ix && ix == we.i_product && ix != we.i_serial && o->idx == 0x0409)
                desc_keep_product(ct.got);
            if (ix && ix == we.i_serial && o->idx == 0x0409) desc_note_serial(ct.got);
        }
        we.iopt++;
        opt_next(now);
        break;
    }
    case E_DRV_WAIT:
        if (now < step_at) break;
        ct_start(0x00, 9, cfg.value, 0, 0, now); /* SET_CONFIGURATION (usbccgp / hidusb) */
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
        if (!win && info.ifc[cur_if].d.subclass == 1) { /* MIN: boot interface, make sure it is in report protocol */
            ct_start(0x21, 0x0B, 1, info.ifc[cur_if].d.number, 0, now);
            step = E_IF_PROTO;
            break;
        }
        /* Windows never sends SET_PROTOCOL: report protocol is the default
         * after reset (HID 1.11 7.2.6) */
        /* fall through */
    case E_IF_PROTO:
        if (step == E_IF_PROTO && (r = ct_poll(now)) < CT_OK) break;
        if (info.ifc[cur_if].d.rdesc_len) {
            rdesc_start(now);
        } else {
            step = E_IF_BOOT, step_at = now;
        }
        break;
    case E_IF_RDESC: {
        if ((r = ct_poll(now)) < CT_OK) break;
        struct usbh_ifc *f = &info.ifc[cur_if];
        if (r != CT_OK && win && !rdesc_exact) {
            /* compatibility fallback: a device that refuses the longer
             * Windows-like request gets one retry with exactly the
             * advertised length (what MIN asks for) */
            rdesc_exact = 1;
            rdesc_start(now);
            break;
        }
        if (r == CT_OK) {
            desc.rdesc_len[cur_if] = (uint16_t)(ct.got < USBH_RDESC_KEEP ? ct.got : USBH_RDESC_KEEP);
            memcpy(desc.rdesc[cur_if], ctl_buf, desc.rdesc_len[cur_if]);
            hid_parse_report(ctl_buf, ct.got, &f->layout);
            /* inputs from a short descriptor may be used, but its missing
             * tail can hold more Output fields of the LED report: never
             * write an LED report unless the whole descriptor arrived */
            if (ct.got < f->d.rdesc_len) f->layout.has_led = 0, f->layout.led_rid = 0, f->layout.led_bytes = 0;
        }
        if (!(f->layout.has_xy || f->layout.has_buttons || f->layout.has_keys) && f->d.subclass == 1 &&
            (f->d.protocol == 1 || f->d.protocol == 2)) {
            step = E_IF_BOOT;
            step_at = now;
            break;
        }
        if (led_wanted(f)) {
            led_start(now);
            break;
        }
        if_next(now);
        break;
    }
    case E_IF_LED: /* optional: a STALL or a failure only moves on */
        if ((r = ct_poll(now)) < CT_OK) break;
        if_next(now);
        break;
    case E_IF_LED_OUT: {
        if (!reported) { /* the request gap before the first submit */
            if (now < step_at) break;
            led_out_submit(1);
            reported = 1;
            led_deadline = now + ms_to_ticks(LED_OUT_MS);
            led_sub_at = now;
            break;
        }
        HCD_URBStateTypeDef u = HAL_HCD_HC_GetURBState(&hhcd, CH_LED);
        if (u == URB_DONE || u == URB_STALL || u == URB_ERROR) { /* completion: checked on every pass */
            if (u == URB_STALL) we.stalls++;
            else if (u == URB_ERROR) we.fails++;
            if_next(now);
        } else if (u == URB_NOTREADY) {
            /* NAKed (HAL halted the channel): again one service interval
             * of the endpoint after the last try, as a PC's schedule
             * would, until the deadline */
            const struct usbh_ifc *f = &info.ifc[cur_if];
            if (now > led_deadline) {
                we.fails++;
                if_next(now);
            } else if (now >= led_sub_at + us_ticks(hid_poll_period_us(info.speed, f->d.binterval_out))) {
                led_sub_at = now;
                led_out_submit(0);
            }
        } else if (now > led_deadline) { /* no answer at all: give up on it */
            HAL_HCD_HC_Halt(&hhcd, CH_LED);
            we.fails++;
            if_next(now);
        }
        break;
    }
    case E_IF_BOOT: { /* no usable report descriptor: boot protocol, fixed layout */
        struct usbh_ifc *f = &info.ifc[cur_if];
        if (f->d.subclass != 1 || (f->d.protocol != 1 && f->d.protocol != 2)) {
            if_next(now);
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
        if_next(now);
        break;
    }
    case E_START: {
        pipes_start();
        int any = 0;
        for (int i = 0; i < info.nif; i++) any |= info.ifc[i].polled;
        report_configured(); /* DUTIF lines carry each unusable interface's err= */
        report_enum(now);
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
    memset(&desc, 0, sizeof desc);
    ser_wipe();
    memset(pipes, 0, sizeof(pipes));
    r_head = r_tail = 0;
    q_max = 0;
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
    /* FIFO RAM: RX takes the room the unused periodic TX FIFO had (see RXF_WORDS) */
    USB1_OTG_HS->GRXFSIZ = RXF_WORDS;
    USB1_OTG_HS->DIEPTXF0_HNPTXFSIZ = (NPTXF_WORDS << 16) | RXF_WORDS;
    USB1_OTG_HS->HPTXFSIZ = (PTXF_WORDS << 16) | (RXF_WORDS + NPTXF_WORDS);
    (void)USB_FlushTxFifo(USB1_OTG_HS, 0x10u);
    (void)USB_FlushRxFifo(USB1_OTG_HS);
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
