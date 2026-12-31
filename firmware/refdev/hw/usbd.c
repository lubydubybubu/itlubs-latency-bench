/* USBHS device controller (internal 480 Mbit/s PHY, PB6/PB7). Register use
 * follows the USBHS chapter of the CH32FV2x_V3x reference manual and the
 * sequence WCH's USBHS HID examples use (no WCH code is included):
 * USBHS_UC_INT_BUSY makes the controller NAK every token while an interrupt
 * flag is pending, single buffer per IN endpoint, manual DATA0/DATA1 toggle
 * after each completed IN.
 *
 * IN endpoints (EP1 mouse, EP2 keyboard): a report is "armed" by building
 * it into the buffer, writing TX_LEN, taking the arm time and patching the
 * timing fields (ref_ep_stamp), then writing the response ACK (handoff()).
 * The transfer-complete interrupt acknowledges it to the engine and arms
 * the next one (stream mode: always; event mode: only when an edge is
 * waiting or the HID idle duration ran out, else NAK).
 *
 * What the arm time is and is not (README "Timing fields"): it is taken
 * after the report is complete, a few stores before the ACK write
 * (g_arm_slack_max bounds that gap: arm time -> ACK written, measured on
 * every arm). With INT_BUSY the controller still NAKs every token while a
 * UIF_TRANSFER flag is pending, so a report armed in the completion ISR
 * (or while another endpoint's completion waits for its ISR) becomes
 * eligible only when that flag is cleared at the end of the USB ISR
 * (g_arm_held counts such edge arms). Arm is never "first eligible IN".
 *
 * Edge while a stale stream report is armed (usbd_kick): NAK the endpoint,
 * make sure the SIE is not sending that buffer and no completion of this
 * endpoint is waiting for its ISR, then rewrite the buffer and ACK again.
 * If the buffer is in use, the edge report is armed by the completion
 * interrupt instead. Event mode never rewrites an armed buffer. */
#include <string.h>

#include "app.h"
#include "ch32v305.h"
#include "tclock.h"

static __attribute__((aligned(4))) uint8_t ep0_buf[64];
static __attribute__((aligned(4))) uint8_t ep_buf[REF_NEP][REF_REPORT_MAX];
static uint8_t ctl_buf[REF_CTL_BUF];

enum { EP0_IDLE, EP0_DATA_IN, EP0_STATUS_OUT, EP0_DATA_OUT, EP0_STATUS_IN };
static uint8_t ep0_state;
static uint16_t ep0_len, ep0_off, ep0_out_len;
static uint8_t ep0_zlp;

static volatile uint8_t configured, speed_hs;
volatile uint8_t g_mode_request = 0xFF;
volatile uint32_t g_usb_resets, g_usb_suspends, g_kick_busy;
volatile uint32_t g_arm_slack_max, g_arm_held;

static volatile uint8_t *const tx_ctrl[REF_NEP] = {&USBHSD->UEP1_TX_CTRL, &USBHSD->UEP2_TX_CTRL};
static volatile uint16_t *const tx_len[REF_NEP] = {&USBHSD->UEP1_TX_LEN, &USBHSD->UEP2_TX_LEN};

uint8_t usbd_configured(void) { return configured; }
uint8_t usbd_hs(void) { return speed_hs; }

static uint8_t log_speed(void)
{
    switch (USBHSD->SPEED_TYPE & USBHS_USB_SPEED_TYPE) {
    case USBHS_USB_SPEED_HIGH: return REF_SPEED_HS;
    case USBHS_USB_SPEED_FULL: return REF_SPEED_FS;
    case USBHS_USB_SPEED_LOW: return REF_SPEED_LS;
    default: return REF_SPEED_UNKNOWN;
    }
}

static void set_res(uint8_t i, uint8_t res) { *tx_ctrl[i] = (uint8_t)((*tx_ctrl[i] & ~USBHS_UEP_T_RES_MASK) | res); }

/* Hand the built report of endpoint i (n bytes) to the controller: TX_LEN,
 * arm time + timing fields, then the response (ACK, or STALL kept while
 * halted). Nothing but these stores lies between the stamp and the ACK. */
static void handoff(uint8_t i, uint16_t n, uint8_t res)
{
    *tx_len[i] = n;
    uint64_t t = ticks_now_isr();
    ref_ep_stamp(&g_eng, i, ep_buf[i], t);
    set_res(i, res);
    uint32_t slack = (uint32_t)(ticks_now_isr() - t);
    if (slack > g_arm_slack_max) g_arm_slack_max = slack;
    if (g_eng.ep[i].armed_edge) {
        if (USBHSD->INT_FG & USBHS_UIF_TRANSFER) g_arm_held++; /* INT_BUSY: NAK until the flag is cleared */
        if (i == 0) GPIOB->OUTDR ^= 1u << PIN_MARK; /* TP4: the mouse edge report was handed over */
    }
}

/* build and hand the next report of endpoint i to the controller */
static void arm(uint8_t i)
{
    uint16_t n = ref_ep_build(&g_eng, i, ticks_now_isr(), ep_buf[i]);
    if (!n) {
        set_res(i, USBHS_UEP_T_RES_NAK);
        return;
    }
    handoff(i, n, USBHS_UEP_T_RES_ACK);
}

static int done_pending(uint8_t i)
{
    return (USBHSD->INT_FG & USBHS_UIF_TRANSFER) &&
           (USBHSD->INT_ST & (USBHS_UIS_TOKEN_MASK | USBHS_UIS_ENDP_MASK)) == (USBHS_UIS_TOKEN_IN | (i + 1u));
}

static int sie_free(void) { return (USBHSD->MIS_ST & USBHS_UMS_SIE_FREE) != 0; }

void usbd_kick(uint8_t i)
{
    if (!configured || (g_ctl.halted >> i & 1u) || !ref_ep_wants_kick(&g_eng, i)) return;
    if (g_eng.ep[i].armed) {
        if (done_pending(i)) return; /* the completion ISR arms the edge */
        uint64_t limit = ticks_now_isr() + 10u * REF_TICKS_PER_US;
        while (!sie_free() && ticks_now_isr() < limit) { /* another packet on the wire (~1 us at HS) */
        }
        set_res(i, USBHS_UEP_T_RES_NAK);
        if (!sie_free() || done_pending(i)) {
            /* the host took this buffer before the NAK: leave it; its
             * completion arms the edge report */
            set_res(i, USBHS_UEP_T_RES_ACK);
            g_kick_busy++;
            return;
        }
        ref_ep_unarm(&g_eng, i);
    }
    arm(i); /* also starts an idle stream endpoint (TX STREAM from event mode) */
}

/* SET_PROTOCOL changed the format: the armed report (same seq, same edge)
 * is rebuilt before the status stage. Runs in the SETUP interrupt, where
 * INT_BUSY NAKs every token, so no IN can take the buffer meanwhile. */
static void rebuild(uint8_t i)
{
    if (!configured || !g_eng.ep[i].armed) return;
    uint8_t halted = (g_ctl.halted >> i) & 1u;
    uint8_t res = halted ? USBHS_UEP_T_RES_STALL : USBHS_UEP_T_RES_ACK;
    set_res(i, halted ? USBHS_UEP_T_RES_STALL : USBHS_UEP_T_RES_NAK);
    if (done_pending(i)) {
        /* the host took the old-format report before the request; its
         * completion builds the next one in the new format */
        set_res(i, res);
        return;
    }
    handoff(i, ref_ep_rebuild(&g_eng, i, ep_buf[i]), res);
}

void usbd_kick_all(void)
{
    for (uint8_t i = 0; i < REF_NEP; i++) usbd_kick(i);
}

void usbd_idle_poll(void)
{
    if (!configured) return;
    uint64_t now = ticks_now_isr();
    for (uint8_t i = 0; i < REF_NEP; i++)
        if (!((g_ctl.halted >> i) & 1u) && ref_ep_idle_due(&g_eng, i, now)) arm(i);
}

static void ep_init(void)
{
    USBHSD->ENDP_CONFIG = USBHS_UEP0_T_EN | USBHS_UEP0_R_EN | USBHS_UEP1_T_EN | USBHS_UEP2_T_EN;
    USBHSD->BUF_MODE = 0;
    USBHSD->UEP0_MAX_LEN = REF_EP0_MPS;
    USBHSD->UEP1_MAX_LEN = ref_desc_at(&g_desc, 0)->mps_bytes[0]; /* set again for the negotiated speed at SET_CONFIGURATION */
    USBHSD->UEP2_MAX_LEN = ref_desc_at(&g_desc, 0)->mps_bytes[1];
    USBHSD->UEP0_DMA = (uint32_t)ep0_buf;
    USBHSD->UEP1_TX_DMA = (uint32_t)ep_buf[0];
    USBHSD->UEP2_TX_DMA = (uint32_t)ep_buf[1];
    USBHSD->UEP0_TX_CTRL = USBHS_UEP_T_RES_NAK;
    USBHSD->UEP0_RX_CTRL = USBHS_UEP_R_RES_ACK;
    USBHSD->UEP1_TX_CTRL = USBHS_UEP_T_RES_NAK;
    USBHSD->UEP2_TX_CTRL = USBHS_UEP_T_RES_NAK;
    ep0_state = EP0_IDLE;
}

static void endpoints_configured(void)
{
    speed_hs = log_speed() == REF_SPEED_HS; /* settled by now (the reset's chirp is over) */
    const struct ref_desc_speed *d = ref_desc_at(&g_desc, speed_hs);
    USBHSD->UEP1_MAX_LEN = d->mps_bytes[0]; /* FS: never more than 64 bytes, no high-bandwidth packets */
    USBHSD->UEP2_MAX_LEN = d->mps_bytes[1];
    ref_bus_reset(&g_eng, speed_hs, d->report_len, ticks_now_isr());
    for (uint8_t i = 0; i < REF_NEP; i++) {
        *tx_ctrl[i] = USBHS_UEP_T_TOG_DATA0 | USBHS_UEP_T_RES_NAK;
        arm(i);
    }
    configured = 1;
}

static void endpoints_off(void)
{
    configured = 0;
    ref_bus_reset(&g_eng, speed_hs, ref_desc_at(&g_desc, speed_hs)->report_len, ticks_now_isr());
    for (uint8_t i = 0; i < REF_NEP; i++) *tx_ctrl[i] = USBHS_UEP_T_TOG_DATA0 | USBHS_UEP_T_RES_NAK;
}

static void ep0_send_chunk(void)
{
    uint16_t n = (uint16_t)(ep0_len - ep0_off);
    if (n > REF_EP0_MPS) n = REF_EP0_MPS;
    memcpy(ep0_buf, ctl_buf + ep0_off, n);
    ep0_off = (uint16_t)(ep0_off + n);
    USBHSD->UEP0_TX_LEN = n;
    USBHSD->UEP0_TX_CTRL = (uint8_t)((USBHSD->UEP0_TX_CTRL & USBHS_UEP_T_TOG_MASK) | USBHS_UEP_T_RES_ACK);
}

static void ep0_stall(void)
{
    USBHSD->UEP0_TX_CTRL = USBHS_UEP_T_TOG_DATA1 | USBHS_UEP_T_RES_STALL;
    USBHSD->UEP0_RX_CTRL = USBHS_UEP_R_TOG_DATA1 | USBHS_UEP_R_RES_STALL;
    ep0_state = EP0_IDLE;
}

static void ep0_status_in(void)
{
    USBHSD->UEP0_TX_LEN = 0;
    USBHSD->UEP0_TX_CTRL = USBHS_UEP_T_TOG_DATA1 | USBHS_UEP_T_RES_ACK;
    ep0_state = EP0_STATUS_IN;
}

static void ep0_setup(void)
{
    uint8_t pkt[8];
    memcpy(pkt, ep0_buf, 8);
    ref_setuplog_add(&g_log, REF_LOG_SETUP, log_speed(), tclock_us32(ticks_now_isr()), pkt);
    USBHSD->UEP0_TX_CTRL = USBHS_UEP_T_TOG_DATA1 | USBHS_UEP_T_RES_NAK;
    USBHSD->UEP0_RX_CTRL = USBHS_UEP_R_TOG_DATA1 | USBHS_UEP_R_RES_NAK;

    uint16_t len = 0;
    g_ctl.hs = log_speed() == REF_SPEED_HS; /* descriptors for the speed in use (settled once SETUPs arrive) */
    uint8_t r = ref_ctl_setup(&g_ctl, pkt, ctl_buf, &len);
    uint16_t wlen = (uint16_t)(pkt[6] | pkt[7] << 8);
    uint8_t act = g_ctl.act;
    if (act & REF_ACT_CONFIGURED) endpoints_configured();
    if (act & REF_ACT_UNCONFIGURED) endpoints_off();
    for (uint8_t i = 0; i < REF_NEP; i++) {
        if (!(g_ctl.ep_mask >> i & 1u)) continue;
        if (act & REF_ACT_HALT) {
            set_res(i, USBHS_UEP_T_RES_STALL);
        } else if (act & REF_ACT_UNHALT) { /* DATA0; the armed report (if any) is still in the buffer */
            *tx_ctrl[i] = (uint8_t)(USBHS_UEP_T_TOG_DATA0 | (g_eng.ep[i].armed ? USBHS_UEP_T_RES_ACK : USBHS_UEP_T_RES_NAK));
            if (configured && !g_eng.ep[i].armed) arm(i);
        }
        if (act & REF_ACT_PROTOCOL) rebuild(i);
    }
    switch (r) {
    case REF_CTL_IN:
        /* a reply shorter than wLength that ends on a full packet needs a
         * zero-length packet (an empty reply is itself that packet) */
        ep0_len = len, ep0_off = 0;
        ep0_zlp = len && len < wlen && len % REF_EP0_MPS == 0;
        ep0_state = EP0_DATA_IN;
        ep0_send_chunk();
        break;
    case REF_CTL_OUT:
        ep0_out_len = 0;
        ep0_state = EP0_DATA_OUT;
        USBHSD->UEP0_RX_CTRL = USBHS_UEP_R_TOG_DATA1 | USBHS_UEP_R_RES_ACK;
        break;
    case REF_CTL_STATUS: ep0_status_in(); break;
    default: ep0_stall(); break;
    }
}

static void ep0_in_done(void)
{
    if (ep0_state == EP0_DATA_IN) {
        USBHSD->UEP0_TX_CTRL ^= USBHS_UEP_T_TOG_DATA1;
        if (ep0_off < ep0_len || ep0_zlp) {
            if (ep0_off >= ep0_len) ep0_zlp = 0; /* this one is the zero-length packet */
            ep0_send_chunk();
            return;
        }
        USBHSD->UEP0_TX_CTRL = (uint8_t)((USBHSD->UEP0_TX_CTRL & ~USBHS_UEP_T_RES_MASK) | USBHS_UEP_T_RES_NAK);
        USBHSD->UEP0_RX_CTRL = USBHS_UEP_R_TOG_DATA1 | USBHS_UEP_R_RES_ACK; /* status OUT */
        ep0_state = EP0_STATUS_OUT;
    } else if (ep0_state == EP0_STATUS_IN) {
        if (g_ctl.act & REF_ACT_SET_ADDRESS) USBHSD->DEV_AD = g_ctl.address; /* after the status stage */
        if (g_ctl.act & REF_ACT_MODE) g_mode_request = g_ctl.new_mode;
        g_ctl.act = 0;
        USBHSD->UEP0_TX_CTRL = USBHS_UEP_T_TOG_DATA1 | USBHS_UEP_T_RES_NAK;
        USBHSD->UEP0_RX_CTRL = USBHS_UEP_R_TOG_DATA1 | USBHS_UEP_R_RES_ACK;
        ep0_state = EP0_IDLE;
    }
}

static void ep0_out_done(uint8_t intst)
{
    if (!(intst & USBHS_UIS_TOG_OK)) return;
    uint16_t n = USBHSD->RX_LEN;
    if (ep0_state == EP0_DATA_OUT) {
        uint16_t wlen = (uint16_t)(g_ctl.pkt[6] | g_ctl.pkt[7] << 8);
        if (n > REF_CTL_BUF - ep0_out_len) n = (uint16_t)(REF_CTL_BUF - ep0_out_len);
        memcpy(ctl_buf + ep0_out_len, ep0_buf, n);
        ep0_out_len = (uint16_t)(ep0_out_len + n);
        USBHSD->UEP0_RX_CTRL ^= USBHS_UEP_R_TOG_DATA1;
        if (ep0_out_len >= wlen || n < REF_EP0_MPS) {
            if (ref_ctl_out_data(&g_ctl, ctl_buf, ep0_out_len)) ep0_status_in();
            else ep0_stall();
        }
    } else if (ep0_state == EP0_STATUS_OUT) {
        ep0_state = EP0_IDLE;
        USBHSD->UEP0_RX_CTRL = USBHS_UEP_R_TOG_DATA1 | USBHS_UEP_R_RES_ACK;
    }
}

static void ep_in_done(uint8_t i)
{
    ref_ep_acked(&g_eng, i, ticks_now_isr()); /* completion observed (prev_edge_to_ack): ISR entry, after the host's handshake */
    *tx_ctrl[i] ^= USBHS_UEP_T_TOG_DATA1;
    if ((g_ctl.halted >> i) & 1u) return;
    arm(i); /* arm time taken at the hand-off, not at the completion */
}

void USBHS_IRQHandler(void) __attribute__((interrupt));
void USBHS_IRQHandler(void)
{
    uint8_t fg = USBHSD->INT_FG, st = USBHSD->INT_ST;
    if (fg & USBHS_UIF_TRANSFER) {
        uint8_t ep = st & USBHS_UIS_ENDP_MASK;
        switch (st & USBHS_UIS_TOKEN_MASK) {
        case USBHS_UIS_TOKEN_IN:
            if (ep == 0) ep0_in_done();
            else if (ep <= REF_NEP) ep_in_done((uint8_t)(ep - 1u));
            break;
        case USBHS_UIS_TOKEN_OUT:
            if (ep == 0) ep0_out_done(st);
            break;
        default: break;
        }
        USBHSD->INT_FG = USBHS_UIF_TRANSFER;
    } else if (fg & USBHS_UIF_SETUP_ACT) {
        ep0_setup();
        USBHSD->INT_FG = USBHS_UIF_SETUP_ACT;
    } else if (fg & USBHS_UIF_BUS_RST) {
        g_usb_resets++;
        USBHSD->DEV_AD = 0;
        uint8_t sp = log_speed();
        speed_hs = sp == REF_SPEED_HS;
        ref_setuplog_add(&g_log, REF_LOG_RESET, sp, tclock_us32(ticks_now_isr()), 0);
        ref_ctl_bus_reset(&g_ctl, speed_hs);
        ep_init();
        endpoints_off();
        USBHSD->INT_FG = USBHS_UIF_BUS_RST;
    } else if (fg & USBHS_UIF_SUSPEND) {
        USBHSD->INT_FG = USBHS_UIF_SUSPEND;
        if (USBHSD->MIS_ST & USBHS_UMS_SUSPEND) {
            g_usb_suspends++;
            ref_setuplog_add(&g_log, REF_LOG_SUSPEND, log_speed(), tclock_us32(ticks_now_isr()), 0);
        }
    } else {
        USBHSD->INT_FG = fg;
    }
}

void usbd_connect(int on)
{
    if (on) {
        ref_setuplog_add(&g_log, REF_LOG_CONNECT, REF_SPEED_UNKNOWN, tclock_us32(ticks_now()), 0);
        USBHSD->CONTROL |= USBHS_UC_DEV_PU_EN;
    } else {
        USBHSD->CONTROL &= (uint8_t)~USBHS_UC_DEV_PU_EN;
        irq_off();
        endpoints_off();
        irq_on();
    }
}

static void delay_ticks(uint32_t t)
{
    uint64_t end = ticks_now() + t;
    while (ticks_now() < end) {
    }
}

void usbd_init(uint8_t mode)
{
    NVIC_DisableIRQ(USBHS_IRQn);
    ref_desc_build(mode, &g_desc);
    g_eng.cfg.mode = mode;
    ref_ctl_init(&g_ctl, &g_desc, g_serial, &g_eng, &g_log);

    RCC->AHBPCENR |= RCC_USBHSEN;
    USBHSD->CONTROL = USBHS_UC_CLR_ALL | USBHS_UC_RESET_SIE;
    delay_ticks(10u * REF_TICKS_PER_US);
    USBHSD->CONTROL = 0;
    USBHSD->HOST_CTRL = USBHS_UH_PHY_SUSPENDM;
    USBHSD->CONTROL = USBHS_UC_DMA_EN | USBHS_UC_INT_BUSY | (ref_mode_is_hs(mode) ? USBHS_UC_SPEED_HIGH : USBHS_UC_SPEED_FULL);
    USBHSD->INT_EN = USBHS_UIE_SETUP_ACT | USBHS_UIE_TRANSFER | USBHS_UIE_DETECT | USBHS_UIE_SUSPEND;
    ep_init();
    speed_hs = 0;
    endpoints_off();
    NVIC_SetPriority(USBHS_IRQn, IRQ_PRIO);
    NVIC_EnableIRQ(USBHS_IRQn);
}
