/* itlubs-bench v0.9 firmware skeleton (STM32H743VIT6).
 *
 * Every timestamp comes from one clock (TIM2, 200 MHz, 64-bit extended);
 * no PC clock is involved. The web page (web/benchmark, Web Serial on the
 * CONTROL port) sends commands and receives text lines. The OTG_HS core is
 * the DUT host from boot (USB3300 wired straight to the USB-A DUT port).
 *
 * Commands (one per line):
 *   STATUS
 *   CLOSE | OPEN | PULSE <ms>                      the closer (J7 "클릭·키 직결") by hand (0.11.5: PULSE
 *                                                  1..max_ms, CLOSE = PULSE max_ms, it opens itself;
 *                                                  refused during a run (busy), without duty credit
 *                                                  (ERR;reason=duty;wait_ms=) or while the guard is
 *                                                  latched (reason=guard); PULSE over max_ms:
 *                                                  ERR;cmd=PULSE;reason=hold_ms;max_ms=)
 *   CLOSERLIM [SWITCH | HALL | <max_ms> <duty_pct>]  closer limits for every closer path (0.11.5, ctl.h):
 *                                                  per-closure maximum and rolling duty; SWITCH
 *                                                  (boot) 498 ms / 50 %, HALL 20 ms / 10 % (push-pull
 *                                                  hall output; physical <= 22 ms, guard cutoff; the
 *                                                  current is qualified first, hardware README 4.4.7),
 *                                                  duty on physical on-time; custom only tighter
 *                                                  than SWITCH. Refused during a run or a closure.
 *                                                  Reply CLOSERLIM;profile=;max_ms=;duty_pct=
 *   HEARTBEAT [<ms>]                               host silence (no byte) that stops an active run or
 *                                                  closure, 2000..60000, default 10000 (0.11.5)
 *   SOLRUN <interval_ms> <duration_ms> <count>     sensor jig run (mouse-move-latch): the
 *                                                  solenoid pushes the plate; EMRUN = alias;
 *                                                  commanded duration <= 498 ms (hardware cutoff
 *                                                  duration + 2 ms <= 500 ms, guard.c),
 *                                                  interval <= 60000 ms (0.11.3; as CLICKRUN)
 *   EMOUT FWD | REV | OFF                          EM OUT H-bridge by hand (use unknown); exactly one token
 *   CLICKCH <b<n>|k<usage>|off> [gnd|vcc|matrix] [sense|act]
 *                                                  set up the closer for click/key runs: target
 *                                                  button n / key usage, how the leads sit on the
 *                                                  switch (ctl.h), onset (default sense; matrix
 *                                                  release is always act). Refused during a run.
 *   CLICKRUN <interval_ms> <hold_ms> <count>       click/key run (CLICKCH first; 0.11.5: hold <= max_ms
 *                                                  else reason=hold, hold/interval (RAND: mean of the
 *                                                  ranges) <= duty_pct else reason=duty). Each cycle:
 *                                                  closer on -> SENSE edge to the closed level ->
 *                                                  first report with the target down; closer off
 *                                                  -> edge to the open level -> ... up
 *   STIM [OFF | FIXED | RAND <iv_min_ms> <iv_max_ms> <hold_min_ms> <hold_max_ms> [seed]
 *        | AB|ABX <block> <iv_min_ms> <iv_max_ms> <hold_min_ms> <hold_max_ms> [seed]]
 *                                                  stimulus timing of the NEXT CLICKRUN / SOLRUN
 *                                                  (one-shot; STOP disarms; refused during a run;
 *                                                  no argument prints what is armed). RAND: every
 *                                                  cycle draws interval, hold (us resolution) and
 *                                                  a 0..999 us phase; AB: blocks of <block> cycles,
 *                                                  blocks 2p, 2p+1 = one A and one B in a random
 *                                                  order per pair; A = the run's interval/hold with
 *                                                  a random 0..999 us phase (ABX: phase 0, exact
 *                                                  legacy pattern), B = RAND (STIMULUS.md). Ranges
 *                                                  and block are clamped to the limits (hold <=
 *                                                  498 ms, interval_min > hold_max, interval <=
 *                                                  60000 ms, block <= 100000). Seed: hardware RNG unless
 *                                                  given (decimal or 0x hex). stim.h
 *   DUTPOLL BINTERVAL | FRAME                      poll like a PC (default) or every (micro)frame
 *   ENUM [WIN [<leds>] | MIN]                      DUT enumeration profile from the next attach (0.11.4):
 *                                                  WIN (default) = request sequence and timing of a
 *                                                  Windows 10/11 PC, leds 0..7 = lock-LED byte sent
 *                                                  to keyboards; MIN = the 0.11.3 minimal sequence
 *                                                  (debugging). No argument prints it. ENUMERATION.md
 *   DUTINFO                                        send the DUT information lines again (0.11.9, devinfo.h):
 *                                                  descriptors the enumeration already read, nothing is
 *                                                  requested from the DUT; also sent once by itself when a
 *                                                  DUT becomes configured. ERR;cmd=DUTINFO;reason=nodut |
 *                                                  busy (run, POLLRATE or MCAP active) | args
 *   RPTLOG ON | OFF                                print DUT reports (debug): a line is printed only
 *                                                  when the CDC is free, else skipped and counted
 *                                                  (STATE rptlog_skipped); never stalls the report
 *                                                  queue (at 8-24k reports/s most are skipped)
 *   POLLRATE <n> | OFF                             polling-rate capture: timestamp n (10..4000) consecutive
 *                                                  reports of the moving interface, then print the
 *                                                  intervals (pollrate.h); OFF prints what is in; STOP
 *                                                  discards it
 *   MCAP <ms> | OFF                                motion capture stream (0.11.7): every report of the moving
 *                                                  interface for ms (100..20000) with its board timestamp and
 *                                                  dx/dy/wheel/buttons, streamed as packed MCD lines while it
 *                                                  runs (mcap.h); refused (busy) during a run or POLLRATE, and
 *                                                  SOLRUN/CLICKRUN/POLLRATE are refused while it is busy; STOP
 *                                                  discards it
 *   STOP                                           always handled, even if other lines are
 *                                                  queued or dropped; discards every line sent
 *                                                  before it, drives the solenoid, EM OUT and
 *                                                  the closer off, then acknowledged with STOPPED
 * Output lines:
 *   EV;src=<sense|motion|sol>;node=<low|high>;t_us=<float>
 *   EV;src=slide;node=<open|closed>;t_us=<float>   slide-start contact (0.11.8, board v1.1 J21)
 *                                                  (sol = solenoid drain SW; low = drive on)
 *   ACT;on=<0|1>;t_us=<float>                      closer command edge
 *   SOL;n=<i>;on=<0|1>;t_us=<float>                solenoid gate command edge
 *   DUT;state=<attached|configured|detached|error>;...   DUT host state (configured: vid, pid, speed)
 *   DUTENUM;mode=<win|min>;reqs=;stalls=;fails=;resets=;enum_ms=   after DUT;state=configured (0.11.4+):
 *                                                  control transfers sent, STALLed (optional ones
 *                                                  are allowed to), failed; port resets; attach to
 *                                                  configured in ms
 *   ENUM;mode=<win|min>;leds=<n>                   ENUM reply
 *   DUTDESC;vid=;pid=;...;product=<hex>;serial=<present|none>  (0.11.9; 0.11.10: no serial text) device info,
 *   DUTRAW;kind=<dev|cfg|rdesc>;...;off=;hex=      raw descriptors and DUTINFO;state=done;lines=<n>:
 *                                                  once after DUTENUM when nothing measures, and on
 *                                                  DUTINFO (devinfo.h has the fields)
 *   DUTIF;if=<n>;ep=;mps=;mult=;binterval=;period_us=;svc_us=;hb=;proto=;polled=;xy=;buttons=;keys=
 *                                                  per HID interface. period_us = report period polled for
 *                                                  (svc_us / hb, may have decimals: 62.5); svc_us = service
 *                                                  interval; hb = transactions per interval (1; 2 or 3 for HS
 *                                                  high-bandwidth, mult+1) or "unsupported" (one is used)
 *   DUTRATE;if=<n>;n=<reports>;mean_us=;min_us=;max_us=;period_us=<svc>;hb=;report_period_us=
 *                                                  measured report interval, once a second
 *   RPT;if=<n>;len=<n>;t_us=<float>;data=<hex>     DUT report (RPTLOG ON)
 *   POLLRATE;state=<armed|dumping|idle>;n=<n>      POLLRATE replies
 *   PRD;i=<first index>;d=<ticks>,<ticks>,...      captured report intervals (timer ticks, tb_hz), 20 per line
 *   POLLRATE;state=done;n=;want=;skipped=;if=;tb_hz=   end of the interval dump
 *   MCAP;state=<armed|capture|ending|idle|done>;...   MCAP replies and the end of the stream (mcap.h)
 *   MCD;s=<line seq>;i=<first sample>;n=<samples>;t=<ticks>;b=<base64>   packed motion samples (mcap.h)
 *   RES;<index>,<latency_us>,<flag>;motion_us=<f>;total_us=<f>;drive=<sense|cmd>;drive_us=<f>;<cycle>;
 *       slide=<contact|none|ambiguous>;slide_us=<f>;e2e_us=<f>;wake_us=<f>   (0.11.8, board v1.1 J21:
 *       slide_us = slide start - drive start, e2e_us = report - slide start (end-to-end sensor latency),
 *       wake_us = MOTION - slide start (motion sync wait, sensor wake: e2e_us - latency); -1 = none;
 *       ambiguous = contact data unreliable (slide.h: no measured home, a transient before the
 *       departure, an overcapture or missed edge): the MOTION-based fields stand, no e2e)
 *       ;gap_us=<f> last on every RES (sensor and click, 0.11.8): measured idle time before the
 *       window's actuator edge (previous off -> this on; release: the hold), -1 on the first cycle
 *   RES;<index>,<latency_us>,<flag>;edge=<press|release>;onset=<sense|act>;onset_us=<f>;total_us=<f>;target=<b1|k4..>;<cycle>
 *     <cycle> = stim=<fixed|rand>;blk=<n>;iv_us=<n>;hold_us=<n>;phase_us=<n>;dt_us=<f>   (0.11.3+)
 *                                                  this cycle's plan (interval, commanded hold, phase
 *                                                  before the next cycle, A/B block) and the measured
 *                                                  actuator-on to actuator-on time since the previous
 *                                                  cycle (-1 on the first)
 *                                                  flags: 0 ok, 1 no onset edge, 2 no report, 3 no DUT,
 *                                                  4 report lost, 5 target already in that state
 *   CLICKCH;target=<b1|k4..|off>;wiring=<gnd|vcc|matrix>;onset=<sense|act>
 *   RUN;...;capture=board-host;stim=fixed | ;stim=<rand|ab|abx>;seed=0x<8 hex>;seed_src=<hw|tim|cmd>;block=;
 *        iv_min_ms=;iv_max_ms=;hold_min_ms=;hold_max_ms=;phase_max_us=999;clamped=<0|1>     (0.11.3+)
 *   DONE;count=<n>;capture=board-host;stim=<fixed|rand|ab|abx>[;seed=0x<8 hex>]
 *   STIM;mode=fixed | STIM;mode=<rand|ab|abx>;block=;iv_min_ms=;iv_max_ms=;hold_min_ms=;hold_max_ms=;
 *        phase_max_us=999;seed=<0x..|hw>;clamped=<0|1>    STIM reply (ERR;cmd=STIM;reason=args|busy;
 *                                                  ERR;cmd=CLICKRUN|SOLRUN;reason=hold: AB/ABX with a
 *                                                  base hold over 498 ms)
 *   STOPPED                                        STOP acknowledgement (retried until sent)
 *   STATE;...   ERR;...                            ERR;cmd=RX;reason=overflow;dropped=<n>
 *                                                  ERR;cmd=GUARD;reason=<pulse|max_on>;trips=<n>
 *                                                  (hardware guard forced the actuators off, guard.c)
 *                                                  ERR;cmd=FAILSAFE;reason=<heartbeat|usb|port|dut|guard>
 *                                                  then STOPPED: the board stopped by itself (0.11.5,
 *                                                  ctl.c): host silent for hb_ms, CDC unconfigured,
 *                                                  DTR dropped, DUT gone mid-run, guard trip in a run
 *   STATE;... (0.11.5 appends) ;closer_lim=;closer_max_ms=;closer_duty_pct=;closer_waits=;hb_ms=;
 *        failsafes=;failsafe=<last reason|none>;reset=<por|pin|bor|sw|iwdg|wwdg|lpwr|other>
 * The CSV part of RES is the existing result row format "index,latency,flag".
 */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "cdc_if.h"
#include "cmdq.h"
#include "ctl.h"
#include "devinfo.h"
#include "dutrate.h"
#include "events.h"
#include "guard.h"
#include "irq.h"
#include "loop.h"
#include "mcap.h"
#include "pollrate.h"
#include "timebase.h"
#include "txpace.h"
#include "usbd_cdc.h"
#include "usbd_core.h"
#include "usbd_desc.h"
#include "rngseed.h"
#include "usbh.h"
#include "iwdg.h"

#define FW_VERSION "0.11.11"

USBD_HandleTypeDef usbd_ctl; /* CONTROL: OTG_FS, CDC */

static const char *reset_cause = "other"; /* read_reset_cause() at boot */

/* ------------------------------------------------------------ port (ctl.h) */
/* BASEPRI, never PRIMASK: the guard IRQs stay live (irq.h). port_sol,
 * port_em, port_marker and port_guard_pulse are in guard.c. */
uint32_t port_irq_save(void) { return irq_mask_save(); }
void port_irq_restore(uint32_t s) { irq_mask_restore(s); }
int port_write(const char *s, uint16_t n)
{
    /* every write of one main-loop pass shares one wait budget (txpace.h) */
    uint32_t allow = txpace_allow_ms(), t0 = HAL_GetTick();
    int r = cdc_write(s, n, allow);
    txpace_spent_ms(HAL_GetTick() - t0);
    if (r && !allow) txpace_refuse();
    return r;
}

/* ------------------------------------------------------------ closer */
/* Timestamp and pin change back to back with interrupts off. The pin and its
 * MARKER mirror are written by guard.c (guard_closer: pulse cutoff, 500 ms
 * max-on, latch); every limit (per-closure maximum, duty) is ctl.c's. */
static uint64_t closer(int on)
{
    struct event e = {0};
    e.kind = EV_ACT;
    e.level = (uint8_t)on;
    uint32_t m = irq_mask_save();
    e.t = tb_now();
    guard_closer(on);
    irq_mask_restore(m);
    ev_push(&e);
    return e.t;
}

uint64_t port_closer(int on) { return closer(on); }

/* ------------------------------------------------------------ seed (STIM, stim.h) */
/* Hardware RNG (kernel clock: RCC D2CCIP2R RNGSEL reset value = HSI48, on
 * since clock_config), with the RM0433 error recovery (rngseed.c: latched
 * SEIS / CEIS cleared, pipeline flushed, RNG restarted) before each of at
 * most RNGSEED_TRIES attempts of ~1 ms. If none gives a word, TIM2, SysTick
 * and the 96-bit UID are mixed together (still different per run; *hw = 0
 * says so in the RUN line). */
static uint32_t rng_rd(int reg) { return reg == RNGSEED_CR ? RNG->CR : reg == RNGSEED_SR ? RNG->SR : RNG->DR; }
static void rng_wr(int reg, uint32_t v)
{
    if (reg == RNGSEED_CR) RNG->CR = v;
    else if (reg == RNGSEED_SR) RNG->SR = v;
}

uint32_t port_rng_seed(int *hw)
{
    const struct rngseed_port p = {rng_rd, rng_wr, tb_now, ms_to_ticks(1)};
    __HAL_RCC_RNG_CLK_ENABLE();
    uint32_t v;
    *hw = rngseed_hw(&p, &v);
    if (*hw) return v;
    uint32_t x = (uint32_t)tb_now() ^ SysTick->VAL ^ *(const volatile uint32_t *)UID_BASE ^
                 (*(const volatile uint32_t *)(UID_BASE + 4u) << 7) ^ (*(const volatile uint32_t *)(UID_BASE + 8u) << 13);
    for (int i = 0; i < 4; i++) { /* xorshift32 rounds */
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
    }
    return x ? x : 0x6d2b79f5u;
}

/* ------------------------------------------------------------ DUT host (usbh.c) */
static int rpt_log;
static uint32_t rpt_log_skipped, rpt_cyc_max;
uint32_t usbh_isr_max_cycles(void); /* stm32h7xx_it.c */
uint32_t usbh_isr_count(void);
uint64_t usbh_isr_cycles(void);
static struct hid_state dut_st[HID_MAX_IFACES], dut_merged;
static uint32_t dut_lost_seen;
static enum usbh_state dut_state_seen;
struct rate {
    uint64_t last_t, sum;
    uint32_t n, min, max;
};
static struct rate dut_rate[HID_MAX_IFACES];
static uint64_t dut_rate_at;
static struct dutrate_sched dut_rate_sched;
static struct devinfo dut_info; /* DUTINFO lines (devinfo.h) */
_Static_assert(DEVINFO_LINE_MAX <= CTL_LINE_MAX, "a DUTINFO line fits out()");

static void dut_info_send(const char *line) { out("%s", line); }
/* nothing is measuring: DUTINFO lines never go out during a run, POLLRATE or MCAP */
static int dut_info_quiet(void) { return !ctl_run_active() && !pr_busy() && !mcap_busy(); }

int port_dut_ready(void) { return usbh_info()->state == USBH_RUN; }

static void dut_report(const struct usbh_rpt *r)
{
    const struct usbh_info *in = usbh_info();
    if (r->ifc >= in->nif) return;
    struct hid_delta d;
    uint16_t len = r->len > USBH_RPT_MAX ? USBH_RPT_MAX : r->len;
    hid_apply(&in->ifc[r->ifc].layout, r->data, len, &dut_st[r->ifc], &d);
    memset(&dut_merged, 0, sizeof(dut_merged));
    for (int i = 0; i < in->nif; i++) hid_state_merge(&dut_merged, &dut_st[i]);
    struct dut_report rep = {.t = r->t, .gap = r->gap, .motion = d.motion, .dx = d.dx, .dy = d.dy, .state = &dut_merged};
    ctl_report(&rep);
    pr_report(r->ifc, in->ifc[r->ifc].d.number, r->t, d.motion, r->gap);
    mcap_report(r->ifc, in->ifc[r->ifc].d.number, r->t, d.dx, d.dy, d.wheel, dut_st[r->ifc].buttons, r->gap);

    /* measured report interval (meaningful while the device keeps reporting,
     * e.g. the mouse is moving: an idle device NAKs and sends nothing) */
    struct rate *k = &dut_rate[r->ifc];
    if (k->last_t && r->t > k->last_t) {
        uint64_t dt = (r->t - k->last_t) / (TB_HZ / 1000000u);
        if (dt < 1000000u) {
            k->sum += dt;
            if (!k->n || dt < k->min) k->min = (uint32_t)dt;
            if (dt > k->max) k->max = (uint32_t)dt;
            k->n++;
        }
    }
    k->last_t = r->t;

    if (rpt_log && cdc_busy()) {
        rpt_log_skipped++; /* waiting here would stall the report queue (8-24k reports/s) */
    } else if (rpt_log) {
        char hex[2 * 16 + 1];
        uint16_t n = len > 16 ? 16 : len;
        for (uint16_t i = 0; i < n; i++) snprintf(hex + 2 * i, 3, "%02x", r->data[i]);
        hex[2 * n] = 0;
        out("RPT;if=%u;len=%u;t_us=%.3f;gap=%u;dx=%ld;dy=%ld;buttons=%lx;data=%s", in->ifc[r->ifc].d.number, r->len,
            tb_us(r->t), r->gap, (long)d.dx, (long)d.dy, (unsigned long)dut_st[r->ifc].buttons, hex);
    }
}

static int dut_rate_busy(void *ctx)
{
    (void)ctx;
    return cdc_busy();
}

static void dut_rate_send(void *ctx, int i)
{
    const struct usbh_info *in = ctx;
    struct rate *k = &dut_rate[i];
    if (!k->n) return;
    char per[16];
    /* period_us stays the service interval (bInterval) the page has always read;
     * report_period_us = period_us / hb (high-bandwidth: 62.5) */
    out("DUTRATE;if=%u;n=%lu;mean_us=%.3f;min_us=%lu;max_us=%lu;period_us=%lu"
        ";hb=%u;report_period_us=%s",
        in->ifc[i].d.number, (unsigned long)k->n, (double)k->sum / k->n, (unsigned long)k->min,
        (unsigned long)k->max, (unsigned long)in->ifc[i].period_us, in->ifc[i].hb,
        usbh_fmt_us(per, sizeof per, usbh_period_ns(&in->ifc[i])));
    k->n = 0, k->sum = 0, k->min = k->max = 0;
}

static void dut_poll(uint64_t now)
{
    usbh_poll(now);
    const struct usbh_info *in = usbh_info();
    if (in->state != dut_state_seen) { /* new device or gone: fresh state */
        dut_state_seen = in->state;
        memset(dut_st, 0, sizeof(dut_st));
        memset(&dut_merged, 0, sizeof(dut_merged));
        memset(dut_rate, 0, sizeof(dut_rate));
        dutrate_reset(&dut_rate_sched);
        ctl_dut_reset();
        /* a newly configured DUT sends its descriptors once (DUTINFO); gone: nothing pending */
        if (in->state == USBH_RUN) devinfo_arm(&dut_info);
        else devinfo_disarm(&dut_info);
        pr_cancel();
        mcap_dut_gone(); /* MCAP: ends (why=dut), what is buffered still goes out */
    }
    if (usbh_lost() != dut_lost_seen) {
        dut_lost_seen = usbh_lost();
        ctl_dut_lost(now);
    }
    if (now >= dut_rate_at) {
        dut_rate_at = now + ms_to_ticks(1000);
        uint32_t have = 0;
        for (int i = 0; i < in->nif && in->state == USBH_RUN; i++)
            if (dut_rate[i].n) have |= 1u << i;
        dutrate_mark(&dut_rate_sched, have);
    }
    /* telemetry never waits for a busy CDC: pending interfaces go out on later
     * passes as it frees (round-robin, dutrate.c); the interval keeps accumulating */
    if (in->state == USBH_RUN)
        dutrate_service(&dut_rate_sched, in->nif, dut_rate_busy, dut_rate_send, (void *)in);
    pr_poll(ctl_run_active()); /* POLLRATE dump: one line per pass, never during a run */
    /* MCAP stream: at most one line per pass and only when the CDC is free, so
     * the DUT report ring keeps draining (runs are refused while MCAP is busy) */
    mcap_poll(now, !cdc_busy());
    /* DUTINFO: one line per pass, only while the CDC is free and nothing measures */
    devinfo_poll(&dut_info, in, usbh_desc(), in->state == USBH_RUN && !cdc_busy() && dut_info_quiet(), dut_info_send);
}

/* ------------------------------------------------------------ commands
 * The USB ISR assembles lines into a small queue (cmdq.c); ctl.c takes STOP
 * or one line per main-loop pass. STOP never goes through the queue and
 * discards every line received before it, so nothing sent ahead of a STOP
 * can run after STOPPED. Lines that do not fit are reported as
 * ERR;cmd=RX;reason=overflow. */
void cmd_rx_byte(uint8_t c) { cmdq_rx_byte(c); } /* USB interrupt context */
_Static_assert(CMD_CLOSED_PORT == CMDQ_WHY_PORT && CMD_CLOSED_USB == CMDQ_WHY_USB, "close reasons");
void cmd_port_closed(uint8_t why) { cmdq_port_closed(why); } /* USB interrupt context, same as cmd_rx_byte */

void port_stop_board(void)
{
    pr_cancel(); /* STOP discards a POLLRATE capture or dump (ctl.c opened the closer) */
    mcap_cancel(); /* ... and an MCAP capture or its stream */
}

int port_capture_busy(void) { return mcap_busy(); }

void mcap_port_ifc(uint8_t ifc, uint32_t *period_ns, uint8_t *hb)
{
    const struct usbh_info *in = usbh_info();
    *period_ns = ifc < in->nif ? usbh_period_ns(&in->ifc[ifc]) : 0;
    *hb = ifc < in->nif ? in->ifc[ifc].hb : 0;
}

void port_command(char *cmd, char *a1, char *a2, char *a3)
{
    (void)a3;
    if (!strcmp(cmd, "STATUS")) {
        static const char *const dst[] = {"off", "idle", "enum", "configured", "error"};
        const struct usbh_info *in = usbh_info();
        const struct usbh_ifc *f = 0; /* main interface: the first polled one */
        for (int i = 0; i < in->nif && !f; i++)
            if (in->ifc[i].polled) f = &in->ifc[i];
        char per[16], line[CTL_LINE_MAX + 1];
        uint32_t isr_n = usbh_isr_count();
        struct ctl_safety sf;
        ctl_safety(&sf);
        struct ctl_state st = {
            .fw = FW_VERSION,
            .tb_hz = TB_HZ,
            .ctl = usbd_ctl.dev_state,
            .run = ctl_run_active(),
            .drops = ev_drops(),
            .guard_latched = guard_latched(),
            .guard_crit_cyc = guard_crit_cycles(),
            .dut = dst[in->state],
            .vid = in->vid,
            .pid = in->pid,
            .speed = in->state == USBH_RUN
                         ? (in->speed == HID_SPEED_HIGH ? "high" : in->speed == HID_SPEED_FULL ? "full" : "low")
                         : "none",
            .binterval = f ? f->d.binterval : 0,
            .period_us = f ? f->period_us : 0,
            .lost = usbh_lost(),
            .resync = usbh_resync(),
            .hb = !f ? "0" : f->hb_unsupported ? "unsupported" : f->hb >= 3 ? "3" : f->hb == 2 ? "2" : "1",
            .report_period_us = f ? usbh_fmt_us(per, sizeof per, usbh_period_ns(f)) : "0",
            .pid_odd = usbh_pid_odd(),
            .q_max = usbh_queue_max(),
            .isr_max_cyc = usbh_isr_max_cycles(),
            .isr_mean_cyc = isr_n ? (unsigned long)(usbh_isr_cycles() / isr_n) : 0,
            .rpt_max_cyc = rpt_cyc_max,
            .rptlog_skipped = rpt_log_skipped,
            .tx_refused = txpace_refused(),
            .closer_lim = sf.closer_lim,
            .closer_max_ms = sf.closer_max_ms,
            .closer_duty_pct = sf.closer_duty_pct,
            .closer_waits = sf.closer_waits,
            .hb_ms = sf.hb_ms,
            .failsafes = sf.failsafes,
            .failsafe = sf.failsafe,
            .reset = reset_cause,
            .sol_lim = sf.sol_lim,
            .sol_max_ms = sf.sol_max_ms,
            .sol_duty_pct = sf.sol_duty_pct,
            .sol_waits = sf.sol_waits,
        };
        ctl_format_state(line, sizeof line, &st);
        out("%s", line);
    } else if (!strcmp(cmd, "DUTPOLL")) {
        if (a1 && (!strcmp(a1, "FRAME") || !strcmp(a1, "BINTERVAL"))) {
            usbh_set_poll_frame(a1[0] == 'F');
            out("DUTPOLL;mode=%s", a1[0] == 'F' ? "frame" : "binterval");
        } else {
            out("ERR;cmd=DUTPOLL;reason=args");
        }
    } else if (!strcmp(cmd, "ENUM")) {
        char *end = 0;
        long leds = a2 ? strtol(a2, &end, 0) : 0; /* omitted: 0 (all lock LEDs off) */
        if (!a1 && !a2) {
            out("ENUM;mode=%s;leds=%u", usbh_enum_mode() == USBH_ENUM_MIN ? "min" : "win", usbh_enum_leds());
        } else if (a1 && !a3 && ((!strcmp(a1, "WIN") && (!a2 || (*end == 0 && leds >= 0 && leds <= 7))) ||
                                 (!strcmp(a1, "MIN") && !a2))) {
            usbh_set_enum(a1[0] == 'M' ? USBH_ENUM_MIN : USBH_ENUM_WIN, a1[0] == 'M' ? 0 : (uint8_t)leds);
            out("ENUM;mode=%s;leds=%u", usbh_enum_mode() == USBH_ENUM_MIN ? "min" : "win", usbh_enum_leds());
        } else {
            out("ERR;cmd=ENUM;reason=args");
        }
    } else if (!strcmp(cmd, "POLLRATE")) {
        if (mcap_busy() && !(a1 && !strcmp(a1, "OFF")))
            out("ERR;cmd=POLLRATE;reason=busy");
        else
            pr_command(a1, a2, port_dut_ready());
    } else if (!strcmp(cmd, "MCAP")) {
        mcap_command(a1, a2, port_dut_ready(), ctl_run_active() || pr_busy());
    } else if (!strcmp(cmd, "DUTINFO")) {
        /* send the DUT information lines again (devinfo.h); nothing is asked of the device */
        if (a1) out("ERR;cmd=DUTINFO;reason=args");
        else if (!port_dut_ready()) out("ERR;cmd=DUTINFO;reason=nodut");
        else if (!dut_info_quiet()) out("ERR;cmd=DUTINFO;reason=busy");
        else devinfo_arm(&dut_info);
    } else if (!strcmp(cmd, "RPTLOG")) {
        rpt_log = a1 && !strcmp(a1, "ON");
        out("RPTLOG;on=%d", rpt_log);
    } else {
        out("ERR;cmd=%s;reason=unknown", cmd);
    }
}

/* ------------------------------------------------------------ events -> text */
static void print_event(const struct event *e)
{
    double t = tb_us(e->t);
    switch (e->kind) {
    case EV_SENSE:
        out("EV;src=sense;node=%s;t_us=%.3f", e->level ? "low" : "high", t);
        break;
    case EV_MOTION:
        out("EV;src=motion;node=%s;t_us=%.3f", e->level ? "low" : "high", t);
        break;
    case EV_SLIDE: /* v1.1 J21 slide-start contact: high = open = slide off its home stop */
        out("EV;src=slide;node=%s;t_us=%.3f", e->level ? "open" : "closed", t);
        break;
    case EV_SOLSENSE: /* divided drain, not inverted: level = SW node level */
        out("EV;src=sol;node=%s;t_us=%.3f", e->level ? "high" : "low", t);
        break;
    case EV_ACT:
        out("ACT;on=%u;t_us=%.3f", e->level, t);
        break;
    case EV_SOL:
        out("SOL;n=%u;on=%u;t_us=%.3f", e->ch, e->level, t);
        break;
    }
}

/* ------------------------------------------------------------ main-loop input (loop.c) */
static void loop_event(const struct event *e)
{
    ctl_event(e);
    print_event(e);
}
static int loop_rpt_peek_t(uint64_t *t) { return usbh_peek_t(t); }
static void loop_rpt_take(void)
{
    struct usbh_rpt r;
    if (!usbh_pop(&r)) return;
    uint32_t c0 = DWT->CYCCNT;
    dut_report(&r); /* decode, matcher, POLLRATE (RPTLOG's line, if any, included) */
    uint32_t d = DWT->CYCCNT - c0;
    if (d > rpt_cyc_max) rpt_cyc_max = d;
}
static const struct loop_src loop_src = {ev_peek, ev_pop, loop_event, loop_rpt_peek_t, loop_rpt_take};

/* ------------------------------------------------------------ init */
static void clock_config(void)
{
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};
    RCC_PeriphCLKInitTypeDef per = {0};

    HAL_PWREx_ConfigSupply(PWR_LDO_SUPPLY);
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);
    while (!__HAL_PWR_GET_FLAG(PWR_FLAG_VOSRDY)) {
    }

    /* HSE 25 MHz / 5 = 5 MHz, x160 = 800 MHz VCO, /2 = 400 MHz SYSCLK. HSI48 for OTG_FS. */
    osc.OscillatorType = RCC_OSCILLATORTYPE_HSE | RCC_OSCILLATORTYPE_HSI48;
    osc.HSEState = RCC_HSE_ON;
    osc.HSI48State = RCC_HSI48_ON;
    osc.PLL.PLLState = RCC_PLL_ON;
    osc.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    osc.PLL.PLLM = 5;
    osc.PLL.PLLN = 160;
    osc.PLL.PLLP = 2;
    osc.PLL.PLLQ = 8;
    osc.PLL.PLLR = 2;
    osc.PLL.PLLRGE = RCC_PLL1VCIRANGE_2;
    osc.PLL.PLLVCOSEL = RCC_PLL1VCOWIDE;
    osc.PLL.PLLFRACN = 0;
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) for (;;) {}

    clk.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2 |
                    RCC_CLOCKTYPE_D3PCLK1 | RCC_CLOCKTYPE_D1PCLK1;
    clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clk.SYSCLKDivider = RCC_SYSCLK_DIV1;
    clk.AHBCLKDivider = RCC_HCLK_DIV2;      /* 200 MHz */
    clk.APB3CLKDivider = RCC_APB3_DIV2;     /* 100 MHz */
    clk.APB1CLKDivider = RCC_APB1_DIV2;     /* 100 MHz -> TIM2 kernel 200 MHz */
    clk.APB2CLKDivider = RCC_APB2_DIV2;
    clk.APB4CLKDivider = RCC_APB4_DIV2;
    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_2) != HAL_OK) for (;;) {}

    per.PeriphClockSelection = RCC_PERIPHCLK_USB;
    per.UsbClockSelection = RCC_USBCLKSOURCE_HSI48;
    HAL_RCCEx_PeriphCLKConfig(&per);
    HAL_PWREx_EnableUSBVoltageDetector();
}

static void gpio_out(GPIO_TypeDef *port, uint32_t pins)
{
    GPIO_InitTypeDef g = {0};
    HAL_GPIO_WritePin(port, pins, GPIO_PIN_RESET);
    g.Pin = pins;
    g.Mode = GPIO_MODE_OUTPUT_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(port, &g);
}

static void gpio_edge_in(GPIO_TypeDef *port, uint32_t pin)
{
    GPIO_InitTypeDef g = {0};
    g.Pin = pin;
    g.Mode = GPIO_MODE_IT_RISING_FALLING;
    g.Pull = GPIO_NOPULL; /* push-pull comparator outputs */
    HAL_GPIO_Init(port, &g);
}

static void gpio_init(void)
{
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_GPIOE_CLK_ENABLE();
    __HAL_RCC_SYSCFG_CLK_ENABLE();
    gpio_out(CTRL_PORT, CTRL_PIN); /* closer open */
    gpio_out(EM_PORT, EM_IN1_PIN | EM_IN2_PIN);
    gpio_out(SOL_PORT, SOL_IN_PIN); /* solenoid off (also 100k pulldowns on the board) */
    gpio_out(MARKER_PORT, MARKER_PIN);
    gpio_out(LED_PORT, LED_PIN);
    gpio_out(ULPI_RST_PORT, ULPI_RST_PIN);

    gpio_edge_in(SOL_SENSE_PORT, SOL_SENSE_PIN);
    HAL_NVIC_SetPriority(EXTI15_10_IRQn, IRQ_PRIO_EXTI, 0);
    HAL_NVIC_EnableIRQ(EXTI15_10_IRQn);

    /* USB3300 reset pulse */
    HAL_GPIO_WritePin(ULPI_RST_PORT, ULPI_RST_PIN, GPIO_PIN_SET);
    HAL_Delay(2);
    HAL_GPIO_WritePin(ULPI_RST_PORT, ULPI_RST_PIN, GPIO_PIN_RESET);
    HAL_Delay(2);
}

static void usb_init(void)
{
    USBD_Init(&usbd_ctl, &CTL_Desc, DEVICE_FS);
    USBD_RegisterClass(&usbd_ctl, &USBD_CDC);
    USBD_CDC_RegisterInterface(&usbd_ctl, &cdc_fops);
    USBD_Start(&usbd_ctl);

    usbh_start(); /* OTG_HS: DUT host from boot */
}

/* Every actuator output and the closer driven low as the first thing the
 * core does after reset. Reset_Handler (framework startup_stm32h743xx.S)
 * sets SP and then calls ExitRun0Mode, SystemInit, the .data copy, the .bss
 * fill, the static constructors and main. The link wraps the first of those
 * (platformio.ini: -Wl,--wrap=ExitRun0Mode), so this runs before the power
 * supply setup, SystemInit and the C runtime init.
 *
 * Until the supply is ready (PWR_CSR1.ACTVOSRDY) the core is in Run* mode
 * and RAM must not be written (RM0433 6.4.1), and that includes the stack.
 * So this is a naked assembly routine, the same in every build type: no
 * push, no stack and no RAM access, only loads and stores to RCC and GPIO
 * registers through r0-r2 (caller-saved; Reset_Handler keeps nothing in
 * them). LR is never touched, and the routine ends in a tail branch, b, to
 * the real ExitRun0Mode. That function (CMSIS system_stm32h7xx.c, built with
 * USE_PWR_LDO_SUPPLY from platformio.ini) enables the LDO, waits for
 * ACTVOSRDY and returns to Reset_Handler through the same LR. Only then do
 * SystemInit and the .data/.bss init touch RAM. clock_config's
 * HAL_PWREx_ConfigSupply(PWR_LDO_SUPPLY) later finds the supply locked with
 * the same setting and returns HAL_OK.
 *
 * While NRST is held, and from reset to here (a few instructions at the
 * 64 MHz HSI), the pins are in their reset state, analog (high impedance),
 * and only the board pulldowns hold them low (no MCU drive at all):
 *   CTRL1 (PE8)  100k: TMUX1101 SEL / photoMOS LED off (closer open)
 *   SOL_IN (PE13) 100k + gate 100k: solenoid MOSFET off
 *   EM IN1/IN2 (PE9/PE11): DRV8871 internal pulldowns (coast)
 *   MARKER (PD8): J3 only (a probe input), no load.
 * Here each becomes a driven-low push-pull output (BSRR reset bits first,
 * then MODER = 01; OTYPER reset 0 = push-pull). gpio_init in main repeats
 * it and guard_init hands PE9/11/13 to TIM1. Faults: guard_fault_off
 * (guard.c). The constants are plain numbers (a naked function takes only
 * basic asm) and are checked against the CMSIS definitions below. */
#define BOOT_RCC_AHB4ENR 0x580244E0
#define BOOT_GPIOD 0x58020C00
#define BOOT_GPIOE 0x58021000
#define BOOT_AHB4_EN 0x18            /* GPIODEN | GPIOEEN */
#define BOOT_E_BSRR_LOW 0x2B000000   /* reset PE8/9/11/13 */
#define BOOT_E_MODER_CLR 0x0CCF0000  /* MODER8/9/11/13 */
#define BOOT_E_MODER_OUT 0x04450000  /* 01 for each */
#define BOOT_D_BSRR_LOW 0x01000000   /* reset PD8 */
#define BOOT_D_MODER_CLR 0x00030000  /* MODER8 */
#define BOOT_D_MODER_OUT 0x00010000
#define BOOT_S_(x) #x
#define BOOT_S(x) BOOT_S_(x)
void __real_ExitRun0Mode(void);
void __wrap_ExitRun0Mode(void) __attribute__((naked, used));
void __wrap_ExitRun0Mode(void)
{
    __asm__ volatile("ldr   r0, =" BOOT_S(BOOT_RCC_AHB4ENR) "\n" /* RCC->AHB4ENR */
                     "ldr   r1, [r0]        \n"
                     "orr   r1, r1, #" BOOT_S(BOOT_AHB4_EN) "\n" /* GPIODEN | GPIOEEN */
                     "str   r1, [r0]        \n"
                     "ldr   r1, [r0]        \n" /* read back: clock on before the first port access */
                     "dsb                   \n"
                     "ldr   r0, =" BOOT_S(BOOT_GPIOE) "\n" /* GPIOE */
                     "ldr   r1, =" BOOT_S(BOOT_E_BSRR_LOW) "\n"
                     "str   r1, [r0, #0x18] \n" /* BSRR: PE8/9/11/13 low */
                     "ldr   r1, [r0]        \n" /* MODER */
                     "ldr   r2, =" BOOT_S(BOOT_E_MODER_CLR) "\n"
                     "bic   r1, r1, r2      \n"
                     "ldr   r2, =" BOOT_S(BOOT_E_MODER_OUT) "\n"
                     "orr   r1, r1, r2      \n"
                     "str   r1, [r0]        \n"
                     "ldr   r0, =" BOOT_S(BOOT_GPIOD) "\n" /* GPIOD */
                     "ldr   r1, =" BOOT_S(BOOT_D_BSRR_LOW) "\n"
                     "str   r1, [r0, #0x18] \n" /* BSRR: PD8 low */
                     "ldr   r1, [r0]        \n" /* MODER */
                     "bic   r1, r1, #" BOOT_S(BOOT_D_MODER_CLR) "\n"
                     "orr   r1, r1, #" BOOT_S(BOOT_D_MODER_OUT) "\n"
                     "str   r1, [r0]        \n"
                     "dsb                   \n"
                     "b     __real_ExitRun0Mode \n" /* LR unchanged: returns to Reset_Handler */
                     ".ltorg                \n");
}
_Static_assert(CTRL_PIN == GPIO_PIN_8 && EM_IN1_PIN == GPIO_PIN_9 && EM_IN2_PIN == GPIO_PIN_11 && SOL_IN_PIN == GPIO_PIN_13 &&
                   MARKER_PIN == GPIO_PIN_8,
               "boot output-low masks assume PE8/9/11/13 and PD8 (board.h)");
_Static_assert(RCC_BASE + offsetof(RCC_TypeDef, AHB4ENR) == BOOT_RCC_AHB4ENR && GPIOD_BASE == BOOT_GPIOD && GPIOE_BASE == BOOT_GPIOE &&
                   offsetof(GPIO_TypeDef, BSRR) == 0x18u && offsetof(GPIO_TypeDef, MODER) == 0u &&
                   (RCC_AHB4ENR_GPIODEN | RCC_AHB4ENR_GPIOEEN) == BOOT_AHB4_EN,
               "boot asm: register addresses");
_Static_assert(((uint32_t)(CTRL_PIN | EM_IN1_PIN | EM_IN2_PIN | SOL_IN_PIN) << 16) == BOOT_E_BSRR_LOW &&
                   ((uint32_t)MARKER_PIN << 16) == BOOT_D_BSRR_LOW &&
                   ((3u << 16) | (3u << 18) | (3u << 22) | (3u << 26)) == BOOT_E_MODER_CLR &&
                   ((1u << 16) | (1u << 18) | (1u << 22) | (1u << 26)) == BOOT_E_MODER_OUT && (3u << 16) == BOOT_D_MODER_CLR &&
                   (1u << 16) == BOOT_D_MODER_OUT,
               "boot asm: pin masks");

/* Reset cause (RCC_RSR), read once at boot and cleared: STATE reset=. A
 * fault halts with the outputs off (guard.c) and the IWDG resets it: iwdg. */
static void read_reset_cause(void)
{
    uint32_t r = RCC->RSR;
    reset_cause = (r & RCC_RSR_IWDG1RSTF)   ? "iwdg"
                  : (r & RCC_RSR_WWDG1RSTF) ? "wwdg"
                  : (r & RCC_RSR_LPWRRSTF)  ? "lpwr"
                  : (r & RCC_RSR_SFTRSTF)   ? "sw"
                  : (r & RCC_RSR_PORRSTF)   ? "por"
                  : (r & RCC_RSR_BORRSTF)   ? "bor"
                  : (r & RCC_RSR_PINRSTF)   ? "pin"
                                            : "other";
    RCC->RSR |= RCC_RSR_RMVF;
}

/* Independent watchdog (IWDG1, LSI 32 kHz, iwdg.h): refreshed once per
 * main-loop pass. A pass normally takes microseconds and at most a few tens
 * of ms (TXPACE_PASS_MS CDC budget, RNG seed retries); the window is
 * >= IWDG_MIN_TIMEOUT_MS at the fastest LSI. A hung loop or a halted fault
 * handler (outputs already off) resets the board. Frozen while the core is
 * halted by a debugger (DBGMCU), so stepping does not reset it. */
static void iwdg_start(void)
{
    DBGMCU->APB4FZ1 |= DBGMCU_APB4FZ1_DBG_IWDG1;
    IWDG1->KR = 0xCCCCu; /* start (LSI turns on) */
    IWDG1->KR = 0x5555u; /* unlock PR / RLR */
    IWDG1->PR = IWDG_PR_VALUE;
    IWDG1->RLR = IWDG_RELOAD;
    uint32_t t0 = HAL_GetTick();
    while (IWDG1->SR && HAL_GetTick() - t0 < 50u) {
    }
    IWDG1->KR = 0xAAAAu;
}
static inline void iwdg_kick(void) { IWDG1->KR = 0xAAAAu; }

int main(void)
{
    /* outputs already low: __wrap_ExitRun0Mode, before the C runtime init */
    read_reset_cause();
    SCB_EnableICache();
    HAL_Init();
    clock_config();
    gpio_init();
    tb_init();
    guard_init();
    ctl_reset(); /* closer limits SWITCH, heartbeat CTL_HB_MS, fail-safe state */
    ctl_slide_line(tb_slide_level(), tb_now()); /* slide-start contact at boot (slide.h home) */
    usb_init();
    guard_audit(); /* every IRQ is configured now */
    iwdg_start();

    for (;;) {
        uint64_t now = tb_now();
        iwdg_kick();
        txpace_pass();
        /* host link first: an unplug, suspend or closed port stops before any queued line runs */
        ctl_link(usbd_ctl.dev_state == USBD_STATE_CONFIGURED, cdc_dtr());
        ctl_commands(); /* STOP (all actuators off, then STOPPED) or one command line */
        dut_poll(now);
        /* edges and DUT reports up to now in timestamp order, then the run
         * timing (loop.c: no window times out with its match still queued;
         * match.c also copes with a report handed in before the onset that
         * precedes it) */
        loop_inputs(&loop_src, now);
        guard_report();
        HAL_GPIO_WritePin(LED_PORT, LED_PIN, (HAL_GetTick() / 500) & 1 ? GPIO_PIN_SET : GPIO_PIN_RESET);
    }
}
