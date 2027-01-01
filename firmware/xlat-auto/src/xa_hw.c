/*
 * xa_hw: board glue of the xlat-itlubs-auto variant (STM32F746G-DISCO / XLAT).
 *
 * Copyright (c) 2027 lubydubybubu
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * The auto engine runs in the VCP command task and only ever schedules edges ahead of time:
 * the output edge is made by the TIM5 compare unit at the exact tick written to CCR4, so the
 * task's own timing (1 ms RTOS tick, UART writes) never reaches the measurement.
 */
#include "main.h"
#include "cmsis_os.h"
#include "stdio_glue.h"
#include "xlat.h"
#include "xa_core.h"
#include "xa_hw.h"

#include <stdio.h>
#include <string.h>

/* ---- shared with interrupts --------------------------------------------------------------- */

#define RING 16u                               /* power of two */
typedef struct { volatile uint32_t t[RING]; volatile uint32_t head; } ring_t;

static ring_t cap_ring;                        /* A0 captures (TIM5_CH1) */
static ring_t exti_ring;                       /* D12 EXTI stamps */
static volatile uint32_t cap_overrun;

static volatile uint32_t btn_t[RING];
static volatile uint8_t btn_v[RING];
static volatile uint32_t btn_head;
static volatile uint8_t btn_state;             /* last decoded button bit (0 until a report) */

static volatile uint32_t sof_last;             /* TIM5 at the last SOF interrupt */
static volatile uint32_t sof_win_start, sof_win_n;
static volatile uint8_t sof_started;
static volatile uint32_t sof_period;           /* ticks per (micro)frame over 1024 SOFs, 0 = unknown */

#define URB_CH 16u
static volatile uint32_t urb_hr[URB_CH], urb_us[URB_CH];
static volatile uint8_t urb_armed[URB_CH];
volatile uint32_t xa_report_ts_hr;

static volatile uint8_t d11_press_pending;     /* CC4 interrupt: level to mirror on D11 */
static volatile uint32_t cc4_hits;             /* compare matches seen by the interrupt */
static volatile uint8_t d11_mirror;

static volatile bool engine_active;

static inline void ring_push(ring_t *r, uint32_t t)
{
    uint32_t h = r->head;
    r->t[h & (RING - 1u)] = t;
    r->head = h + 1u;
}

/* copy the entries pushed since `from` (at most RING, discard on overflow) */
static unsigned ring_since(const ring_t *r, uint32_t from, uint32_t *out)
{
    taskENTER_CRITICAL();
    uint32_t h = r->head;
    uint32_t n = h - from;
    if (n > RING) {
        n = 0;
    }
    for (uint32_t i = 0; i < n; i++) {
        out[i] = r->t[(h - n + i) & (RING - 1u)];
    }
    taskEXIT_CRITICAL();
    return (unsigned)n;
}

uint32_t xa_now(void) { return TIM5->CNT; }

/* ---- hardware set-up ---------------------------------------------------------------------- */

#define OCM_FORCE_LOW   (4u << TIM_CCMR2_OC4M_Pos)
#define OCM_FORCE_HIGH  (5u << TIM_CCMR2_OC4M_Pos)
#define OCM_HIGH_ON_CC  (1u << TIM_CCMR2_OC4M_Pos)
#define OCM_LOW_ON_CC   (2u << TIM_CCMR2_OC4M_Pos)

static void oc4_mode(uint32_t mode)
{
    TIM5->CCMR2 = (TIM5->CCMR2 & ~(TIM_CCMR2_OC4M | TIM_CCMR2_CC4S)) | mode;
}

static void a0_pull(bool up)
{
    GPIO_InitTypeDef g = {0};
    g.Pin = ARDUINO_A0_Pin;
    g.Mode = GPIO_MODE_AF_PP;
    g.Pull = up ? GPIO_PULLUP : GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    g.Alternate = GPIO_AF2_TIM5;
    HAL_GPIO_Init(ARDUINO_A0_GPIO_Port, &g);
}

void xa_hw_init(void)
{
    __HAL_RCC_TIM5_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOI_CLK_ENABLE();

    TIM5->CR1 = 0;
    TIM5->PSC = 0;                             /* APB1 timer clock 100 MHz -> 10 ns */
    TIM5->ARR = 0xFFFFFFFFu;
    /* CH1: input capture from TI1 on both edges, digital filter N=8 at f_CK_INT (80 ns) */
    TIM5->CCMR1 = (1u << TIM_CCMR1_CC1S_Pos) | (3u << TIM_CCMR1_IC1F_Pos);
    /* CH4: output compare, held low until an edge is scheduled */
    TIM5->CCMR2 = OCM_FORCE_LOW;
    TIM5->CCER = TIM_CCER_CC1E | TIM_CCER_CC1P | TIM_CCER_CC1NP | TIM_CCER_CC4E;
    TIM5->EGR = TIM_EGR_UG;
    TIM5->SR = 0;
    TIM5->DIER = TIM_DIER_CC1IE;
    DBGMCU->APB1FZ |= DBGMCU_APB1_FZ_DBG_TIM5_STOP;
    TIM5->CR1 = TIM_CR1_CEN;

    /* D5 (PI0) was a debug output in XLAT: now the TIM5_CH4 trigger output */
    GPIO_InitTypeDef g = {0};
    g.Pin = ARDUINO_D5_Pin;
    g.Mode = GPIO_MODE_AF_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    g.Alternate = GPIO_AF2_TIM5;
    HAL_GPIO_Init(ARDUINO_D5_GPIO_Port, &g);
    /* A0 (PA0): TIM5_CH1 sense input, no pull (the mouse's own pull-up sets the level) */
    a0_pull(false);

    HAL_NVIC_SetPriority(TIM5_IRQn, 5, 0);
    HAL_NVIC_EnableIRQ(TIM5_IRQn);
}

/* ---- interrupt hooks ---------------------------------------------------------------------- */

void xa_tim5_irq(void)
{
    uint32_t sr = TIM5->SR;
    if (sr & TIM_SR_CC1IF) {
        ring_push(&cap_ring, TIM5->CCR1);      /* reading CCR1 clears CC1IF */
        if (TIM5->SR & TIM_SR_CC1OF) {
            cap_overrun++;
            TIM5->SR = ~TIM_SR_CC1OF;
        }
    }
    if ((sr & TIM_SR_CC4IF) && (TIM5->DIER & TIM_DIER_CC4IE)) {
        TIM5->SR = ~TIM_SR_CC4IF;
        cc4_hits++;
        if (d11_mirror) {
            /* XLAT's legacy trigger on D11: open drain, level set by TRIGGER_LEVEL */
            bool high = xlat_auto_trigger_level_is_high();
            bool pressed = d11_press_pending != 0;
            HAL_GPIO_WritePin(ARDUINO_D11_GPIO_Port, ARDUINO_D11_Pin,
                              (pressed == high) ? GPIO_PIN_SET : GPIO_PIN_RESET);
        }
    }
}

void xa_on_sof(void)
{
    uint32_t t = TIM5->CNT;
    uint32_t prev = sof_last;
    sof_last = t;
    /* period over 1024 intervals; a gap (> 2 ms: detach, port reset) restarts the window */
    if (!sof_started || t - prev > xa_us_to_ticks(2000)) {
        sof_started = 1;
        sof_win_start = t;
        sof_win_n = 0;
        return;
    }
    if (++sof_win_n == 1024u) {
        sof_period = (t - sof_win_start + 512u) / 1024u;
        sof_win_start = t;
        sof_win_n = 0;
    }
}

void xa_urb_arm(uint8_t ch)
{
    if (ch < URB_CH) {
        urb_armed[ch] = 1;
    }
}

void xa_on_urb_done(uint8_t ch)
{
    if (ch < URB_CH && urb_armed[ch]) {
        urb_hr[ch] = TIM5->CNT;
        urb_us[ch] = xlat_counter_1mhz_get();
        urb_armed[ch] = 0;
    }
}

uint32_t xa_urb_ts_hr(uint8_t ch) { return ch < URB_CH ? urb_hr[ch] : TIM5->CNT; }
uint32_t xa_urb_ts_us(uint8_t ch) { return ch < URB_CH ? urb_us[ch] : xlat_counter_1mhz_get(); }

void xa_on_exti(void)
{
    ring_push(&exti_ring, TIM5->CNT);
}

void xa_on_button(uint32_t ts_hr, uint8_t pressed)
{
    taskENTER_CRITICAL();
    uint32_t h = btn_head;
    btn_t[h & (RING - 1u)] = ts_hr;
    btn_v[h & (RING - 1u)] = pressed ? 1u : 0u;
    btn_head = h + 1u;
    btn_state = pressed ? 1u : 0u;
    taskEXIT_CRITICAL();
}

bool xa_active(void) { return engine_active; }

/* ---- engine ------------------------------------------------------------------------------- */

#define LEAD_TICKS   xa_us_to_ticks(2000)     /* an edge is never scheduled closer than this */

typedef enum { ST_IDLE, ST_WAIT_RELEASED, ST_ARMED, ST_SELF_ARMED } state_t;

static struct {
    state_t st;
    bool selftest, opto;
    bool press;            /* edge currently scheduled */
    bool measure;          /* wait for a report of this edge */
    uint32_t target;       /* trials (auto) or edges per direction (self test) */
    uint32_t trial;        /* auto: 1-based trial; self test: edges done */
    uint32_t t_oc, t_prev;
    uint32_t cap0, exti0, btn0, overrun0;
    uint32_t deadline;
    uint32_t consec_miss;
    xa_summary_t sum;
    xa_selftest_t self;
} eng;

static xa_config_t cfg;
static xa_rng_t rng;
static int32_t cal_press = -1, cal_release = -1;   /* opto delay, ticks; -1 = none */
static char line[640];

static void rx_poll(void);

static void say(const char *s)
{
    vcp_writestr((char *)s);
    rx_poll();             /* a command byte that arrived during the write must not be overrun */
}

static void err(const char *what)
{
    snprintf(line, sizeof(line), "ERR;auto;%s\r\n", what);
    say(line);
}

static void schedule(bool press, uint32_t delay)
{
    uint32_t now = TIM5->CNT;
    uint32_t t = eng.t_prev + delay;
    if (xa_tdiff(t, now + LEAD_TICKS) < 0) {
        t = now + LEAD_TICKS;
    }
    eng.press = press;
    eng.overrun0 = cap_overrun;
    eng.cap0 = cap_ring.head;
    eng.exti0 = exti_ring.head;
    eng.btn0 = btn_head;
    d11_press_pending = press ? 1u : 0u;
    TIM5->SR = ~TIM_SR_CC4IF;
    uint32_t hits = cc4_hits;
    TIM5->CCR4 = t;
    oc4_mode(press ? OCM_HIGH_ON_CC : OCM_LOW_ON_CC);
    bool fired = (TIM5->SR & TIM_SR_CC4IF) || cc4_hits != hits;
    if (xa_tdiff(t, TIM5->CNT) <= 0 && !fired) {
        /* cannot happen with a 2 ms lead unless the task stalled: make the edge now */
        oc4_mode(press ? OCM_FORCE_HIGH : OCM_FORCE_LOW);
        t = TIM5->CNT;
    }
    eng.t_oc = t;
    eng.t_prev = t;
}

static void poll_fields(xa_poll_t *p)
{
    xlat_get_polling(&p->hz, &p->avg_us, &p->config_hz, &p->samples);
}

static void finish(const char *why)
{
    oc4_mode(OCM_FORCE_LOW);
    d11_mirror = 0;
    xlat_auto_trigger_turn_off_action();
    TIM5->DIER &= ~TIM_DIER_CC4IE;
    if (eng.selftest) {
        a0_pull(false);
        uint32_t window = xa_us_to_ticks(cfg.window_us);
        if (xa_fmt_selftest(line, sizeof(line), &eng.self, window) > 0) {
            say(line);
        }
        if (eng.opto && xa_selftest_pass(&eng.self, window)) {
            cal_press = (int32_t)xa_stats_mean(&eng.self.rise);
            cal_release = (int32_t)xa_stats_mean(&eng.self.fall);
            char a[16], b[16];
            xa_fmt_us_signed(a, sizeof(a), cal_press);
            xa_fmt_us_signed(b, sizeof(b), cal_release);
            snprintf(line, sizeof(line), "CAL;press_us=%s;release_us=%s\r\n", a, b);
            say(line);
        }
    } else {
        eng.sum.frame_ticks = sof_period;
        eng.sum.jitter_us = cfg.jitter_us;
        xa_poll_t p;
        poll_fields(&p);
        eng.sum.poll_interval_us = p.samples >= 16 ? p.avg_us : 0;
        if (xa_fmt_summary(line, sizeof(line), &eng.sum) > 0) {
            say(line);
        }
    }
    snprintf(line, sizeof(line), "DONE;%s;reason=%s\r\n", eng.selftest ? "selftest" : "auto", why);
    say(line);
    eng.st = ST_IDLE;
    engine_active = false;
}

static void start_auto(uint32_t n)
{
    if (engine_active) {
        err("busy");
        return;
    }
    if (!xlat_initialized || !xlat_get_button_location()->found) {
        err("no_mouse");   /* no HID mouse enumerated, or no button in its report */
        return;
    }
    if (xlat_get_mode() != XLAT_MODE_CLICK) {
        err("mode_not_click");
        return;
    }
    memset(&eng, 0, sizeof(eng));
    xa_hist_reset(&eng.sum.phase);
    xa_stats_reset(&eng.sum.press);
    xa_stats_reset(&eng.sum.release);
    xa_rng_seed(&rng, TIM5->CNT ^ (xlat_counter_1mhz_get() << 7));
    eng.target = n;
    eng.trial = 1;
    eng.t_prev = TIM5->CNT;
    d11_mirror = cfg.drive_d11 ? 1u : 0u;
    TIM5->SR = ~TIM_SR_CC4IF;
    TIM5->DIER |= TIM_DIER_CC4IE;
    engine_active = true;
    eng.deadline = TIM5->CNT + xa_us_to_ticks(1000000);
    eng.st = ST_WAIT_RELEASED;
    snprintf(line, sizeof(line), "AUTO;state=running;trials=%lu\r\n", (unsigned long)n);
    say(line);
}

static void start_selftest(bool opto, uint32_t n)
{
    if (engine_active) {
        err("busy");
        return;
    }
    memset(&eng, 0, sizeof(eng));
    eng.selftest = true;
    eng.opto = opto;
    eng.self.opto = opto;
    eng.self.n = n ? n : 200u;
    xa_stats_reset(&eng.self.rise);
    xa_stats_reset(&eng.self.fall);
    xa_stats_reset(&eng.self.exti);
    xa_rng_seed(&rng, TIM5->CNT);
    a0_pull(true);                              /* opto output is open collector */
    d11_mirror = 0;                             /* never touch the mouse in a self test */
    engine_active = true;
    eng.t_prev = TIM5->CNT;
    eng.press = false;                          /* first edge is a rise */
    schedule(true, LEAD_TICKS + xa_rng_below(&rng, xa_us_to_ticks(1000)));
    eng.st = ST_SELF_ARMED;
}

static void publish_edge(bool press, uint32_t lat, xa_ref_t ref)
{
    xa_stats_t *s = press ? &eng.sum.press : &eng.sum.release;
    xa_stats_add(s, lat);
    eng.sum.ref_count[ref.kind]++;

    xa_edge_line_t e = {0};
    e.press = press;
    e.trial = eng.trial;
    e.count = s->n;
    e.latency_ticks = lat;
    e.avg_ticks = xa_stats_mean(s);
    e.sd_ticks = xa_stats_sd(s);
    e.ref = ref.kind;
    uint32_t period = sof_period;
    if (period) {
        e.phase_valid = true;
        e.phase_ticks = xa_phase(ref.t, sof_last, period);
        xa_hist_add(&eng.sum.phase, e.phase_ticks, period);
    }
    xa_poll_t p;
    poll_fields(&p);
    if (xa_fmt_edge_line(line, sizeof(line), &e, &p) > 0) {
        say(line);
    }
    xlat_auto_publish((lat + XA_TICKS_PER_US / 2u) / XA_TICKS_PER_US,
                      press ? LATENCY_GPIO_TO_USB_PRESS : LATENCY_GPIO_TO_USB_RELEASE);
}

static void miss(bool press, xa_miss_t why)
{
    eng.sum.miss++;
    eng.consec_miss++;
    if (xa_fmt_miss_line(line, sizeof(line), eng.trial, press, why) > 0) {
        say(line);
    }
}

/* the edge just handled: schedule the next one or finish */
static void advance(bool pressed_now)
{
    if (eng.press) {
        /* release next; only wait for its report if the press was seen */
        eng.measure = pressed_now;
        schedule(false, xa_next_delay_ticks(&cfg, &rng, false));
    } else {
        eng.sum.trials_done = eng.trial;
        if (eng.trial >= eng.target) {
            finish("complete");
            return;
        }
        eng.trial++;
        eng.measure = true;
        schedule(true, xa_next_delay_ticks(&cfg, &rng, true));
    }
    eng.deadline = eng.t_oc + xa_us_to_ticks(cfg.timeout_us);
    eng.st = ST_ARMED;
}

static void engine_auto(void)
{
    uint32_t now = TIM5->CNT;
    if (eng.st == ST_WAIT_RELEASED) {
        if (!btn_state) {
            eng.measure = true;
            eng.press = true;
            schedule(true, xa_next_delay_ticks(&cfg, &rng, true));
            eng.deadline = eng.t_oc + xa_us_to_ticks(cfg.timeout_us);
            eng.st = ST_ARMED;
        } else if (xa_tdiff(now, eng.deadline) >= 0) {
            miss(true, XA_MISS_STUCK);
            finish("button_stuck");
        }
        return;
    }

    if (xa_tdiff(now, eng.t_oc) < 0) {
        return;                                 /* edge not made yet */
    }
    if (!eng.measure) {
        advance(false);
        return;
    }

    /* the first button change to the driven state since the edge was scheduled */
    uint32_t t_rep = 0;
    int found = 0;                              /* 1 = report, -1 = early */
    taskENTER_CRITICAL();
    uint32_t h = btn_head;
    uint32_t from = (h - eng.btn0 > RING) ? h - RING : eng.btn0;
    for (uint32_t i = from; i != h; i++) {
        if (btn_v[i & (RING - 1u)] == (eng.press ? 1u : 0u)) {
            t_rep = btn_t[i & (RING - 1u)];
            found = xa_tdiff(t_rep, eng.t_oc) < 0 ? -1 : 1;
            break;
        }
    }
    taskEXIT_CRITICAL();

    if (found == -1) {
        /* the button changed before the output edge: not ours (hand, chatter) */
        miss(eng.press, XA_MISS_EARLY);
        advance(false);
        return;
    }
    if (found == 1) {
        uint32_t caps[RING], extis[RING];
        unsigned nc = cfg.sense_a0 ? ring_since(&cap_ring, eng.cap0, caps) : 0;
        if (cap_overrun != eng.overrun0) nc = 0;
        unsigned ne = cfg.sense_d12 ? ring_since(&exti_ring, eng.exti0, extis) : 0;
        int32_t cal = eng.press ? cal_press : cal_release;
        xa_ref_t ref = xa_pick_ref(eng.t_oc, t_rep, xa_us_to_ticks(cfg.window_us),
                                   caps, nc, extis, ne, cal);
        if (xa_tdiff(t_rep, ref.t) < 0) {       /* calibration larger than this latency */
            ref.t = eng.t_oc;
            ref.kind = XA_REF_OC;
        }
        eng.consec_miss = 0;
        publish_edge(eng.press, (uint32_t)xa_tdiff(t_rep, ref.t), ref);
        advance(eng.press);
        return;
    }
    if (xa_tdiff(now, eng.deadline) >= 0) {
        miss(eng.press, XA_MISS_TIMEOUT);
        if (eng.consec_miss >= 10u) {
            finish("no_reports");   /* trigger not wired, mouse asleep or unplugged */
            return;
        }
        advance(false);
    }
}

static void engine_selftest(void)
{
    uint32_t now = TIM5->CNT;
    uint32_t window = xa_us_to_ticks(cfg.window_us);
    if (xa_tdiff(now, eng.t_oc + window + xa_us_to_ticks(100)) < 0) {
        return;
    }
    uint32_t caps[RING], extis[RING];
    unsigned nc = ring_since(&cap_ring, eng.cap0, caps);
    if (cap_overrun != eng.overrun0) nc = 0;
    unsigned ne = ring_since(&exti_ring, eng.exti0, extis);
    xa_stats_t *s = eng.press ? &eng.self.rise : &eng.self.fall;
    uint32_t best = 0;
    bool got = false;
    for (unsigned i = 0; i < nc; i++) {
        int32_t d = xa_tdiff(caps[i], eng.t_oc);
        if (d >= 0 && (uint32_t)d <= window && (!got || (uint32_t)d < best)) {
            best = (uint32_t)d;
            got = true;
        }
    }
    char us[16];
    if (got) {
        xa_stats_add(s, best);
        xa_fmt_us(us, sizeof(us), best);
    } else {
        eng.self.lost++;
        strcpy(us, "lost");
    }
    for (unsigned i = 0; i < ne; i++) {
        int32_t d = xa_tdiff(extis[i], eng.t_oc);
        if (d >= 0 && (uint32_t)d <= window) {
            xa_stats_add(&eng.self.exti, (uint32_t)d);
            eng.self.exti_n++;
            break;
        }
    }
    eng.trial++;
    snprintf(line, sizeof(line), "SELF;i=%lu;edge=%s;delay_us=%s\r\n", (unsigned long)eng.trial,
             eng.press ? "rise" : "fall", us);
    say(line);
    if (eng.trial >= 2u * eng.self.n) {
        finish("complete");
        return;
    }
    /* from the last edge: window + 4 ms + U[0, 1 ms) stays ahead of now, so the random part
     * survives the LEAD clamp */
    schedule(!eng.press, window + 2u * LEAD_TICKS + xa_rng_below(&rng, xa_us_to_ticks(1000)));
}

static void engine_poll(void)
{
    if (eng.st == ST_IDLE) {
        return;
    }
    if (eng.selftest) {
        engine_selftest();
    } else {
        engine_auto();
    }
}

/* ---- commands ----------------------------------------------------------------------------- */

int xa_status_fields(char *buf, size_t n)
{
    char c[200], a[16], b[16];
    xa_fmt_config(c, sizeof(c), &cfg);
    if (cal_press >= 0) {
        xa_fmt_us_signed(a, sizeof(a), cal_press);
        xa_fmt_us_signed(b, sizeof(b), cal_release);
    } else {
        strcpy(a, "none");
        strcpy(b, "none");
    }
    char frame[16];
    xa_fmt_us(frame, sizeof(frame), sof_period);
    return snprintf(buf, n, ";fw=%s-%s;auto=%s;%s;out=D5;sense=A0;cal_press_us=%s;cal_release_us=%s;frame_us=%s",
                    XA_FW_NAME, XA_FW_VERSION,
                    engine_active ? (eng.selftest ? "selftest" : "running") : "idle",
                    c, a, b, frame);
}

static void handle(const char *cmdline, void (*legacy)(const char *line))
{
    xa_cmd_t c = xa_parse_command(cmdline);
    const char *bad;
    switch (c.kind) {
        case XA_CMD_NONE:
            legacy(cmdline);
            break;
        case XA_CMD_START:
            start_auto(cfg.trials);
            break;
        case XA_CMD_RUN:
            start_auto(c.n);
            break;
        case XA_CMD_STOP:
            if (engine_active) {
                finish("stopped");
            } else {
                oc4_mode(OCM_FORCE_LOW);
                xlat_auto_trigger_turn_off_action();
            }
            break;
        case XA_CMD_SELFTEST:
        case XA_CMD_SELFTEST_OPTO:
            start_selftest(c.kind == XA_CMD_SELFTEST_OPTO, c.n);
            break;
        case XA_CMD_CAL_CLEAR:
            cal_press = cal_release = -1;
            say("CAL;press_us=none;release_us=none\r\n");
            break;
        case XA_CMD_CFG:
            if (engine_active) {
                err("busy");
                break;
            }
            if (xa_config_apply(&cfg, c.args, &bad) != 0) {
                snprintf(line, sizeof(line), "ERR;cfg;at=%.24s\r\n", bad ? bad : "");
                say(line);
                break;
            }
            /* fall through: print the configuration */
        case XA_CMD_AUTO: {
            int w = snprintf(line, sizeof(line), "AUTO");
            xa_status_fields(line + w, sizeof(line) - (size_t)w - 2u);
            strcat(line, "\r\n");
            say(line);
            break;
        }
        case XA_CMD_BAD:
        default:
            err("bad_command");
            break;
    }
}

/* VCP input: read straight from USART1 (no HAL receive, no timeout busy-wait), polled from the
 * task loop and after every write; complete lines wait in a small queue for the task loop */
#define CMD_LEN 64u
#define CMD_Q 4u
static char rx_buf[CMD_LEN];
static size_t rx_len;
static char cmd_q[CMD_Q][CMD_LEN];
static uint32_t cmd_head, cmd_tail;

static void rx_poll(void)
{
    USART_TypeDef *u = huart1.Instance;
    for (int guard = 0; guard < 64; guard++) {
        uint32_t isr = u->ISR;
        if (isr & USART_ISR_ORE) {
            u->ICR = USART_ICR_ORECF;
        }
        if (!(isr & USART_ISR_RXNE)) {
            return;
        }
        char ch = (char)(u->RDR & 0xFFu);
        if (ch == '\r' || ch == '\n') {
            if (rx_len > 0 && cmd_head - cmd_tail < CMD_Q) {
                memcpy(cmd_q[cmd_head % CMD_Q], rx_buf, rx_len);
                cmd_q[cmd_head % CMD_Q][rx_len] = '\0';
                cmd_head++;
            }
            rx_len = 0;
        } else if (rx_len < CMD_LEN - 1u) {
            rx_buf[rx_len++] = ch;
        } else {
            rx_len = 0;    /* overlong line: dropped */
        }
    }
}

void xa_task(void (*legacy)(const char *line))
{
    xa_config_default(&cfg);
    for (;;) {
        rx_poll();
        while (cmd_tail != cmd_head) {
            char cmd[CMD_LEN];
            memcpy(cmd, cmd_q[cmd_tail % CMD_Q], CMD_LEN);
            cmd_tail++;
            handle(cmd, legacy);
        }
        engine_poll();
        /* edges are made by the compare unit, so 1 ms polling costs no accuracy */
        osDelay(1);
    }
}
