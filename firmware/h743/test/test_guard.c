/* Register-level host test for the actuator guard: src/guard.c, src/ctl.c and
 * src/cmdq.c linked unchanged against fake/stm32h7xx_hal.h.
 * Build and run: make -C firmware/h743/test
 *
 * The simulator below is the "hardware". Registers are plain memory that
 * guard.c reads and writes; at every synchronisation point (__DSB, __ISB,
 * PRIMASK/BASEPRI changes, every simulated time step) the simulator
 *   - applies GPIO BSRR writes to ODR and computes every pin level into IDR
 *     (GPIO output: ODR; TIM1 alternate function: the TIM1 channel output
 *     from CCMR/CCER/BDTR/CNT/CCR; input or analog: the board pulldown, 0);
 *   - runs TIM1/TIM6/TIM7 at the 200 MHz kernel clock through their
 *     prescalers: up-counting, update at CNT == ARR, one-pulse mode clears
 *     CEN, UIF set at the update;
 *   - takes a pending guard interrupt only when the NVIC would: PRIMASK clear,
 *     priority above BASEPRI, and above (or tail-chain-winning against) a
 *     running capture interrupt. Priorities are the ones guard_init() set
 *     and IRQ_PRIO_CAPTURE (irq.h, used by timebase.c).
 * Time also advances inside the code under test: at hook k (the k-th
 * __disable_irq, __DSB, __ISB or port_irq_save from a chosen point) the
 * simulator jumps to the next timer update, so an expiry lands at every
 * possible point of a guard or command path, masked or not.
 *
 * Checked everywhere: no actuator pin (and no EM coil, IN1 or IN2) stays high
 * longer than CTL_MAX_ON_MS; no UIF is ever cleared outside its own ISR; no
 * pin is high while the guard latch is set; no TIM1 pin is high while TIM1
 * is stopped (only a running counter, which ends itself, may drive one).
 *
 *   ./test_guard                 all groups
 *   ./test_guard hw|masked|repeat|solrun|closer|load|mask|latch|stall|fuzz|fault   one group */
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "cmdq.h"
#include "ctl.h"
#include "guard.h"
#include "irq.h"
#include "stm32h7xx_hal.h"

TIM_TypeDef fake_tim1, fake_tim6, fake_tim7;
GPIO_TypeDef fake_gpiod, fake_gpioe;
DWT_Type fake_dwt;
CoreDebug_Type fake_coredebug;

void TIM1_UP_IRQHandler(void);
void TIM6_DAC_IRQHandler(void);
void TIM7_IRQHandler(void);

#ifdef OLD_GUARD_API /* the guard.c of 5526714, for the revert check */
void guard_write(GPIO_TypeDef *port, uint16_t pin, int on);
void port_sol(int on) { guard_write(SOL_PORT, SOL_IN_PIN, on); }
void port_em(int in1, int in2)
{
    guard_write(EM_PORT, EM_IN1_PIN, in1);
    guard_write(EM_PORT, EM_IN2_PIN, in2);
}
void port_marker(int on) { guard_write(MARKER_PORT, MARKER_PIN, on); }
void guard_audit(void) {}
uint32_t guard_latched(void) { return 0; }
uint32_t guard_crit_cycles(void) { return 0; }
void TIM1_UP_IRQHandler(void) {}
#endif

#define CLK_HZ 200000000ull /* timer kernel clock = TB_HZ */
#define TICK 2000ull        /* one guard tick (PSC 1999) */
#define MS(x) ((uint64_t)((x) * 200000.0))
#define US(x) ((uint64_t)((x) * 200.0))
#define MAX_ON MS(CTL_MAX_ON_MS)

static double tms(uint64_t t) { return (double)t / 200000.0; }

/* ------------------------------------------------------------ CPU, NVIC */
static uint64_t now;
static uint32_t primask, basepri;
static int isr_dead;              /* guard ISRs never run: hardware path alone */
static uint64_t load_until;       /* sustained capture IRQ traffic until then */
static uint8_t nv_prio[160], nv_en[160];
static uint32_t systick_prio = 15;
static uint64_t max_isr_latency;  /* UIF set -> its ISR entered */

void HAL_NVIC_SetPriority(IRQn_Type irq, uint32_t pre, uint32_t sub)
{
    (void)sub;
    if ((int)irq < 0) systick_prio = pre;
    else nv_prio[irq] = (uint8_t)pre;
}
void HAL_NVIC_EnableIRQ(IRQn_Type irq) { nv_en[irq] = 1; }
uint32_t NVIC_GetEnableIRQ(IRQn_Type irq) { return (int)irq >= 0 ? nv_en[irq] : 0; }
uint32_t NVIC_GetPriority(IRQn_Type irq) { return (int)irq >= 0 ? nv_prio[irq] : systick_prio; }

void HAL_GPIO_Init(GPIO_TypeDef *port, GPIO_InitTypeDef *g)
{
    for (int pin = 0; pin < 16; pin++) {
        if (!(g->Pin & (1u << pin))) continue;
        port->MODER = (port->MODER & ~(3u << (2 * pin))) | ((g->Mode & 3u) << (2 * pin));
        port->AFR[pin >> 3] = (port->AFR[pin >> 3] & ~(15u << (4 * (pin & 7)))) | (g->Alternate << (4 * (pin & 7)));
    }
}

/* ------------------------------------------------------------ timers */
struct simtim {
    TIM_TypeDef *t;
    IRQn_Type irq;
    void (*handler)(void);
    uint32_t psc;     /* prescaler counter */
    uint32_t prev_uif;
    uint64_t uif_at;
};
static struct simtim tims[3] = {
    {&fake_tim1, TIM1_UP_IRQn, TIM1_UP_IRQHandler, 0, 0, 0},
    {&fake_tim6, TIM6_DAC_IRQn, TIM6_DAC_IRQHandler, 0, 0, 0},
    {&fake_tim7, TIM7_IRQn, TIM7_IRQHandler, 0, 0, 0},
};
static struct simtim *in_isr;
static int uif_cleared_outside;

static int running(const struct simtim *s) { return (s->t->CR1 & TIM_CR1_CEN) != 0; }
static uint64_t until_tick(const struct simtim *s) { return (uint64_t)s->t->PSC + 1 - s->psc; }
static uint64_t until_update(const struct simtim *s)
{
    uint32_t cnt = s->t->CNT, arr = s->t->ARR;
    uint64_t ticks = cnt <= arr ? (uint64_t)(arr - cnt) : (uint64_t)(0xFFFFu - cnt);
    return until_tick(s) + ticks * ((uint64_t)s->t->PSC + 1);
}

static void tick(struct simtim *s)
{
    TIM_TypeDef *t = s->t;
    int upd;
    if (t->CNT == t->ARR) {
        t->CNT = 0;
        upd = 1;
    } else {
        t->CNT = (t->CNT + 1) & 0xFFFFu;
        upd = t->CNT == 0;
    }
    if (upd) {
        if (!(t->SR & TIM_SR_UIF)) s->uif_at = now;
        t->SR |= TIM_SR_UIF;
        if (t->CR1 & TIM_CR1_OPM) t->CR1 &= ~TIM_CR1_CEN;
    }
}

/* ------------------------------------------------------------ pins */
enum { P_EM1, P_EM2, P_SOL, P_MARKER, P_COIL, P_CLOSER, NP };
static const char *pname[NP] = {"EM_IN1", "EM_IN2", "SOL_IN", "MARKER", "EM coil", "CLOSER"};
static int lvl[NP];
static uint64_t on_since[NP], max_on[NP], periods[NP];
static int high_while_latched;
static int high_while_stopped; /* a TIM1 pin high while TIM1's counter is stopped */
static uint32_t stuck_high_idr; /* pad forced high from outside (latch test) */

static int tim1_out(int ch)
{
    TIM_TypeDef *t = &fake_tim1;
    if (!(t->CCER & (1u << (4 * (ch - 1))))) return 0; /* not driven: pulldown */
    if (!(t->BDTR & TIM_BDTR_MOE)) return 0;           /* OSSI, OISx = 0: idle low */
    uint32_t reg = ch <= 2 ? t->CCMR1 : t->CCMR2;
    int k = (ch - 1) & 1;
    uint32_t m = ((reg >> (4 + 8 * k)) & 7u) | (((reg >> (16 + 8 * k)) & 1u) << 3);
    uint32_t ccr = ch == 1 ? t->CCR1 : ch == 2 ? t->CCR2 : t->CCR3;
    switch (m) {
    case 5: return 1;
    case 6: return t->CNT < ccr;
    case 7: return t->CNT >= ccr;
    default: return 0; /* 4 forced inactive; frozen/others unused here */
    }
}

static int pin_level(GPIO_TypeDef *p, int pin, int ch)
{
    uint32_t mode = (p->MODER >> (2 * pin)) & 3u;
    if (mode == 1) return (p->ODR >> pin) & 1;
    if (mode == 2) return ch && ((p->AFR[pin >> 3] >> (4 * (pin & 7))) & 15u) == 1 ? tim1_out(ch) : 0;
    return 0; /* input or analog (reset state): board pulldown */
}

static void observe(void)
{
    int v[NP];
    v[P_EM1] = pin_level(&fake_gpioe, 9, 1);
    v[P_EM2] = pin_level(&fake_gpioe, 11, 2);
    v[P_SOL] = pin_level(&fake_gpioe, 13, 3);
    v[P_MARKER] = pin_level(&fake_gpiod, 8, 0);
    v[P_COIL] = v[P_EM1] || v[P_EM2];
    v[P_CLOSER] = pin_level(&fake_gpioe, 8, 0);
    fake_gpioe.IDR = (uint32_t)(v[P_EM1] << 9 | v[P_EM2] << 11 | v[P_SOL] << 13 | v[P_CLOSER] << 8) | (stuck_high_idr & 0xFFFFu);
    fake_gpiod.IDR = (uint32_t)(v[P_MARKER] << 8);
    for (int i = 0; i < NP; i++) {
        if (v[i] && !lvl[i]) on_since[i] = now;
        if (!v[i] && lvl[i]) {
            uint64_t d = now - on_since[i];
            if (d > max_on[i]) max_on[i] = d;
            periods[i]++;
        }
        lvl[i] = v[i];
    }
    if (guard_latched() && (v[P_EM1] || v[P_EM2] || v[P_SOL] || v[P_MARKER] || v[P_CLOSER])) high_while_latched++;
    if (!(fake_tim1.CR1 & TIM_CR1_CEN) && (v[P_EM1] || v[P_EM2] || v[P_SOL])) high_while_stopped++;
}

static uint64_t on_max(int i)
{
    uint64_t m = max_on[i];
    if (lvl[i] && now - on_since[i] > m) m = now - on_since[i];
    return m;
}

static void sync(void)
{
    GPIO_TypeDef *ports[2] = {&fake_gpiod, &fake_gpioe};
    for (int i = 0; i < 2; i++) {
        uint32_t b = ports[i]->BSRR;
        if (b) {
            ports[i]->ODR = (ports[i]->ODR & ~(b >> 16)) | (b & 0xFFFFu); /* set wins */
            ports[i]->BSRR = 0;
        }
    }
    for (int i = 0; i < 3; i++) {
        struct simtim *s = &tims[i];
        if (s->t->EGR & TIM_EGR_UG) {
            s->t->CNT = 0;
            s->psc = 0;
            s->t->EGR = 0;
        }
        s->t->SR &= TIM_SR_UIF; /* rc_w0: the stored ~UIF patterns mean "leave others" */
        uint32_t u = s->t->SR & TIM_SR_UIF;
        if (s->prev_uif && !u && in_isr != s) uif_cleared_outside++;
        s->prev_uif = u;
    }
    observe();
}

/* ------------------------------------------------------------ interrupts */
static int can_take(IRQn_Type irq)
{
    if (isr_dead || primask || in_isr) return 0;
    uint32_t p = nv_prio[irq];
    if (basepri && (p << (8u - IRQ_NVIC_PRIO_BITS)) >= basepri) return 0;
    if (load_until > now) { /* the capture handler runs back to back */
        if (p > IRQ_PRIO_CAPTURE) return 0;
        if (p == IRQ_PRIO_CAPTURE && irq > TIM2_IRQn) return 0; /* loses every tail-chain arbitration */
    }
    return 1;
}

static void dispatch(void)
{
    for (;;) {
        struct simtim *best = NULL;
        for (int i = 0; i < 3; i++) {
            struct simtim *s = &tims[i];
            if (!(s->t->SR & TIM_SR_UIF) || !(s->t->DIER & TIM_DIER_UIE) || !nv_en[s->irq] || !can_take(s->irq))
                continue;
            if (!best || nv_prio[s->irq] < nv_prio[best->irq] ||
                (nv_prio[s->irq] == nv_prio[best->irq] && s->irq < best->irq))
                best = s;
        }
        if (!best) return;
        if (now - best->uif_at > max_isr_latency) max_isr_latency = now - best->uif_at;
        in_isr = best;
        best->handler();
        sync();
        in_isr = NULL;
        best->prev_uif = best->t->SR & TIM_SR_UIF;
    }
}

static void advance_to(uint64_t end)
{
    sync();
    dispatch();
    while (now < end) {
        uint64_t step = end - now;
        int run[3];
        for (int i = 0; i < 3; i++) {
            run[i] = running(&tims[i]);
            if (run[i] && until_tick(&tims[i]) < step) step = until_tick(&tims[i]);
        }
        if (load_until > now && load_until - now < step) step = load_until - now;
        now += step;
        for (int i = 0; i < 3; i++) {
            if (!run[i]) continue;
            tims[i].psc += (uint32_t)step;
            if (tims[i].psc == tims[i].t->PSC + 1) {
                tims[i].psc = 0;
                tick(&tims[i]);
            }
        }
        sync();
        dispatch();
    }
}

/* ------------------------------------------------------------ hooks */
static long hook_n, hook_at = -1;
static int hook_fired;
static int jump_all; /* 0: to the first update; 1: past every update within 1 ms of it */

static void jump_to_next_expiry(void)
{
    uint64_t best = 0, last = 0;
    for (int i = 0; i < 3; i++) {
        if (!running(&tims[i])) continue;
        uint64_t u = until_update(&tims[i]);
        if (!best || u < best) best = u;
    }
    for (int i = 0; i < 3 && jump_all; i++) {
        if (!running(&tims[i])) continue;
        uint64_t u = until_update(&tims[i]);
        if (u <= best + MS(1) && u > last) last = u;
    }
    if (last > best) best = last;
    if (best) advance_to(now + best);
}

static void hook(void)
{
    if (in_isr) return;
    hook_n++;
    if (hook_n == hook_at) {
        hook_fired = 1;
        jump_to_next_expiry();
    }
}

/* GUARD_TEST_POINT: between two register writes of guard.c's TIM1 arm
 * sequence. At point tp_at the core stalls for tp_halt (PRIMASK held: no
 * ISR, only the hardware runs). */
static long tp_n, tp_at = -1;
static uint64_t tp_halt;
void fake_test_point(void)
{
    sync();
    if (in_isr) return;
    if (++tp_n == tp_at) advance_to(now + tp_halt);
}

uint32_t __get_PRIMASK(void) { return primask; }
void __disable_irq(void)
{
    primask = 1;
    sync();
    hook();
}
void __set_PRIMASK(uint32_t v)
{
    sync();
    primask = v;
    if (!v) dispatch();
}
void __enable_irq(void) { __set_PRIMASK(0); }
uint32_t __get_BASEPRI(void) { return basepri; }
void __set_BASEPRI(uint32_t v)
{
    sync();
    basepri = v;
    dispatch();
}
void __set_BASEPRI_MAX(uint32_t v)
{
    if (v && (!basepri || v < basepri)) basepri = v;
}
void __DSB(void)
{
    sync();
    hook();
}
void __ISB(void)
{
    sync();
    hook();
}

/* ------------------------------------------------------------ ctl ports */
static char log_buf[1 << 16];
static size_t log_len;
static int cdc_fail;

uint32_t port_irq_save(void) { return irq_mask_save(); } /* = main.c */
void port_irq_restore(uint32_t s) { irq_mask_restore(s); }
int port_write(const char *s, uint16_t n)
{
    if (cdc_fail) return -1;
    if (log_len + n + 1 < sizeof log_buf) {
        memcpy(log_buf + log_len, s, n);
        log_len += n;
        log_buf[log_len] = 0;
    }
    return 0;
}
void port_stop_board(void) {}
int port_dut_ready(void) { return 1; }
int port_capture_busy(void) { return 0; }
uint32_t port_rng_seed(int *hw) { *hw = 1; return 0x1234abcdu; }
uint64_t tb_now(void);
/* = main.c closer(): timestamp and the guarded pin write (guard_closer) */
uint64_t port_closer(int on)
{
    uint32_t m = irq_mask_save();
    uint64_t t = tb_now();
    guard_closer(on);
    irq_mask_restore(m);
    return t;
}
void port_command(char *cmd, char *a1, char *a2, char *a3)
{
    (void)a1, (void)a2, (void)a3;
    out("ERR;cmd=%s;reason=unknown", cmd);
}
uint64_t tb_now(void) { return now; }
void ev_push(const struct event *e) { (void)e; }
uint32_t ev_drops(void) { return 0; }

/* ------------------------------------------------------------ board */
static void board_reset(void)
{
    memset(&fake_tim1, 0, sizeof fake_tim1);
    memset(&fake_tim6, 0, sizeof fake_tim6);
    memset(&fake_tim7, 0, sizeof fake_tim7);
    memset(&fake_gpiod, 0, sizeof fake_gpiod);
    memset(&fake_gpioe, 0, sizeof fake_gpioe);
    fake_gpiod.MODER = fake_gpioe.MODER = 0xFFFFFFFFu; /* reset: analog */
    for (int i = 0; i < 3; i++) tims[i].psc = tims[i].prev_uif = 0, tims[i].uif_at = 0;
    memset(nv_prio, 0, sizeof nv_prio);
    memset(nv_en, 0, sizeof nv_en);
    systick_prio = 15;
    now = 0;
    primask = basepri = 0;
    isr_dead = 0;
    load_until = 0;
    max_isr_latency = 0;
    in_isr = NULL;
    uif_cleared_outside = high_while_latched = high_while_stopped = 0;
    tp_n = 0;
    tp_at = -1;
    stuck_high_idr = 0;
    memset(lvl, 0, sizeof lvl);
    memset(max_on, 0, sizeof max_on);
    memset(periods, 0, sizeof periods);
    hook_n = 0;
    hook_at = -1;
    jump_all = 0;
    hook_fired = 0;
    log_len = 0;
    log_buf[0] = 0;
    cdc_fail = 0;
    observe();

    /* main.c gpio_init: actuator pins and the closer (PE8) GPIO outputs, low */
    const int epins[4] = {9, 11, 13, 8};
    for (int i = 0; i < 4; i++) fake_gpioe.MODER = (fake_gpioe.MODER & ~(3u << (2 * epins[i]))) | (1u << (2 * epins[i]));
    fake_gpiod.MODER = (fake_gpiod.MODER & ~(3u << 16)) | (1u << 16);
    /* timebase.c / main.c priorities */
    nv_prio[TIM2_IRQn] = IRQ_PRIO_CAPTURE, nv_en[TIM2_IRQn] = 1;
    nv_prio[40] = IRQ_PRIO_EXTI, nv_en[40] = 1; /* EXTI15_10 */
    nv_prio[77] = IRQ_PRIO_USBH, nv_en[77] = 1; /* OTG_HS (DUT host) */
    nv_prio[101] = 6, nv_en[101] = 1;           /* OTG_FS */
    cmdq_reset();
    guard_init();
    ctl_reset(); /* after guard_init, as in main.c (trip count baseline) */
    /* these cases test the guard with pulses up to 498 ms and repeated EMOUT,
     * which the 0.11.6 solenoid / EM OUT limits refuse: limiter at 498 ms /
     * 100 % (never binds); prod_limits() restores the production limits */
    ctl_test_limits(CTL_MAX_ON_MS - CTL_GUARD_MARGIN_MS, 100, 100);
    guard_audit();
    sync();
}

static void prod_limits(void) { ctl_reset(); }

static void loop_pass(void)
{
    ctl_commands();
    ctl_poll(now);
    guard_report();
}

static void feed(const char *s)
{
    while (*s) cmdq_rx_byte((uint8_t)*s++);
}

static void cmd(const char *s)
{
    feed(s);
    feed("\r\n");
    loop_pass();
}

/* main loop passes every `step` until `end` */
static void run_until(uint64_t end, uint64_t step)
{
    while (now < end) {
        advance_to(now + step < end ? now + step : end);
        if (load_until <= now) loop_pass();
    }
}

static int count(const char *needle)
{
    int n = 0;
    for (const char *p = log_buf; (p = strstr(p, needle)) != NULL; p++) n++;
    return n;
}

/* ------------------------------------------------------------ checks */
static void fail(const char *what, const char *fmt, ...) __attribute__((format(printf, 2, 3), noreturn));
static void fail(const char *what, const char *fmt, ...)
{
    va_list ap;
    fprintf(stderr, "FAIL %s: ", what);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n--- log ---\n%s", log_buf);
    exit(1);
}

/* the invariants that hold in every test */
static void check_common(const char *what, uint64_t marker_slack)
{
    sync();
    for (int i = 0; i < NP; i++) {
        uint64_t lim = MAX_ON + (i == P_MARKER ? marker_slack : 0);
        if (on_max(i) > lim) fail(what, "%s on for %.3f ms (limit %.3f)", pname[i], tms(on_max(i)), tms(lim));
    }
    if (uif_cleared_outside) fail(what, "a pending UIF was cleared outside its ISR (%d)", uif_cleared_outside);
    if (high_while_latched) fail(what, "an output was high while the guard latch was set (%d)", high_while_latched);
    if (high_while_stopped) fail(what, "a TIM1 pin was high while TIM1 was stopped (%d)", high_while_stopped);
}

static int any_high(void) { return lvl[P_EM1] || lvl[P_EM2] || lvl[P_SOL] || lvl[P_MARKER]; }

/* A TIM1 run starts at CNT = 0 and drives its pins from CNT = 1: a fresh
 * drive is visible at the pad within one guard tick. */
static void settle(void) { advance_to(now + TICK); }

/* ------------------------------------------------------------ groups */
/* Hardware path alone: no guard ISR ever runs and the main loop is stuck. */
static int g_hw(void)
{
    board_reset();
    if (((fake_gpioe.MODER >> 18) & 3u) != 2 || ((fake_gpioe.MODER >> 26) & 3u) != 2)
        fail("hw", "PE9/PE13 not handed to TIM1");
    isr_dead = 1;
    cmd("EMOUT FWD");
    settle();
    if (!lvl[P_EM1]) fail("hw EMOUT", "IN1 not high");
    advance_to(MS(900));
    if (lvl[P_EM1] || max_on[P_EM1] > MAX_ON || max_on[P_EM1] + TICK < MAX_ON)
        fail("hw EMOUT", "IN1 high for %.3f ms, still high=%d", tms(on_max(P_EM1)), lvl[P_EM1]);
    check_common("hw EMOUT", 0);
    uint64_t em_on = max_on[P_EM1];

    board_reset();
    cmd("SOLRUN 300 150 1");
    while (!lvl[P_SOL] && now < MS(100)) run_until(now + US(100), US(100));
    if (!lvl[P_SOL]) fail("hw SOLRUN", "pulse not on");
    isr_dead = 1;
    advance_to(now + MS(600)); /* main loop stuck mid-pulse */
    uint64_t lim = MS(150 + CTL_GUARD_MARGIN_MS);
    if (lvl[P_SOL] || max_on[P_SOL] > lim || max_on[P_SOL] + TICK < lim)
        fail("hw SOLRUN", "SOL high for %.3f ms (cutoff %.3f)", tms(on_max(P_SOL)), tms(lim));
    check_common("hw SOLRUN", MS(1000)); /* MARKER is ISR-guarded: not cut without the ISR */

    /* production limits (0.11.6): the longest accepted pulse is cut by TIM1
     * at 100 + 2 ms with the main loop stuck */
    board_reset();
    prod_limits();
    cmd("SOLRUN 300 150 1");
    if (!count("ERR;cmd=SOLRUN;reason=hold;max_ms=100;duty_pct=20")) fail("hw SOLRUN prod", "150 ms accepted");
    cmd("SOLRUN 500 100 1");
    while (!lvl[P_SOL] && now < MS(100)) run_until(now + US(100), US(100));
    if (!lvl[P_SOL]) fail("hw SOLRUN prod", "pulse not on");
    isr_dead = 1;
    advance_to(now + MS(600));
    lim = MS(CTL_SOL_MAX_MS + CTL_GUARD_MARGIN_MS);
    if (lvl[P_SOL] || max_on[P_SOL] > lim || max_on[P_SOL] + TICK < lim)
        fail("hw SOLRUN prod", "SOL high for %.3f ms (cutoff %.3f)", tms(on_max(P_SOL)), tms(lim));
    check_common("hw SOLRUN prod", MS(1000));
    printf("hw: TIM1 cuts IN1 at %.3f ms and SOL_IN at %.3f ms with no ISR and no main loop\n", tms(em_on),
           tms(max_on[P_SOL]));
    return 0;
}

/* PR #32 review (0.11.6): EMOUT FWD sent in the initial delay of a sensor
 * run let SOL_IN join EM OUT's 500 ms TIM1 run, so with the ISRs dead SOL
 * stayed high 490 ms instead of <= 102 ms. Production limits, main loop
 * stuck and ISRs dead once SOL is on; EMOUT sent in the initial delay, in
 * each inter-pulse gap and mid-pulse. Then the guard itself: SOL_IN asked
 * on while an EM run holds TIM1 is refused (trip), never joined. */
static void mixed_check(const char *what)
{
    uint64_t lim = MS(CTL_SOL_MAX_MS + CTL_GUARD_MARGIN_MS);
    if (lvl[P_SOL] || on_max(P_SOL) > lim)
        fail(what, "SOL high for %.3f ms (cutoff %.3f), still high=%d", tms(on_max(P_SOL)), tms(lim), lvl[P_SOL]);
    if (max_on[P_EM1] || max_on[P_EM2]) fail(what, "EM driven during the sensor run");
    check_common(what, MS(1000));
}

static int g_mixed(void)
{
    char what[64];
    int cases = 0;
    /* the review's sequence: EMOUT FWD right after SOLRUN (initial delay) */
    board_reset();
    prod_limits();
    cmd("SOLRUN 500 100 1");
    cmd("EMOUT FWD");
    if (!count("ERR;cmd=EMOUT;reason=busy") || count("EMOUT;state=FWD")) fail("mixed delay", "EMOUT accepted");
    while (!lvl[P_SOL] && now < MS(100)) run_until(now + US(100), US(100));
    if (!lvl[P_SOL]) fail("mixed delay", "pulse not on");
    cmd("EMOUT REV"); /* mid-pulse */
    isr_dead = 1;
    advance_to(now + MS(600));
    mixed_check("mixed delay");
    cases++;
    /* EMOUT in the k-th inter-pulse gap, then the main loop and ISRs die
     * in the next pulse */
    for (int k = 1; k <= 3; k++) {
        snprintf(what, sizeof what, "mixed gap %d", k);
        board_reset();
        prod_limits();
        cmd("SOLRUN 500 100 5");
        for (int p = 0; p < k; p++) {
            while (!lvl[P_SOL] && now < MS(3000)) run_until(now + US(100), US(100));
            while (lvl[P_SOL] && now < MS(3000)) run_until(now + US(100), US(100));
        }
        run_until(now + MS(50), US(100)); /* well inside the gap */
        if (lvl[P_SOL]) fail(what, "not in a gap");
        cmd(k & 1 ? "EMOUT FWD" : "EMOUT REV");
        if (!count("ERR;cmd=EMOUT;reason=busy") || count("EMOUT;state=")) fail(what, "EMOUT accepted in a gap");
        cmd("EMOUT OFF"); /* always allowed */
        if (!count("EMOUT;state=OFF")) fail(what, "EMOUT OFF refused");
        while (!lvl[P_SOL] && now < MS(5000)) run_until(now + US(100), US(100));
        if (!lvl[P_SOL]) fail(what, "next pulse not on");
        isr_dead = 1;
        advance_to(now + MS(600));
        mixed_check(what);
        cases++;
    }
    /* SOLRUN while EM OUT is on: refused; after EMOUT OFF it runs */
    board_reset();
    prod_limits();
    cmd("EMOUT FWD");
    cmd("SOLRUN 500 100 1");
    settle();
    if (!count("ERR;cmd=SOLRUN;reason=em_on") || count("RUN;mode=")) fail("mixed em on", "SOLRUN accepted with EM on");
    if (!lvl[P_EM1]) fail("mixed em on", "refused SOLRUN changed EM");
    cmd("EMOUT OFF");
    cmd("SOLRUN 500 100 1");
    if (!count("RUN;mode=")) fail("mixed em on", "SOLRUN refused after EMOUT OFF");
    cases++;
    /* ... and once EM OUT's 500 ms run is over, without an OFF */
    board_reset();
    prod_limits();
    cmd("EMOUT FWD");
    run_until(MS(520), US(500));
    cmd("SOLRUN 500 100 1");
    if (count("reason=em_on") || !count("RUN;mode=")) fail("mixed em over", "SOLRUN refused after the EM run ended");
    cases++;
    /* the guard alone: SOL_IN on while EM holds TIM1 never joins its run */
    board_reset();
    cmd("EMOUT FWD");
    settle();
    port_guard_pulse((CTL_SOL_MAX_MS + CTL_GUARD_MARGIN_MS) * 1000u);
    port_sol(1);
    settle();
    if (lvl[P_SOL] || lvl[P_EM1] || !guard_latched()) fail("mixed guard", "SOL joined EM's TIM1 run (SOL=%d EM=%d)", lvl[P_SOL], lvl[P_EM1]);
    isr_dead = 1;
    advance_to(now + MS(900));
    if (max_on[P_SOL]) fail("mixed guard", "SOL was high %.3f ms", tms(on_max(P_SOL)));
    check_common("mixed guard", MS(1000));
    cases++;
    printf("mixed: %d EM/SOL interleavings, SOL never joins an EM run, cut by %u ms with ISRs dead\n", cases,
           CTL_SOL_MAX_MS + CTL_GUARD_MARGIN_MS);
    return 0;
}

/* The reviewed sequence: a repeated EMOUT FWD arrives as the cutoff of the
 * first expires. The expiry is injected at every hook of the repeat's
 * command path (inside the guard's PRIMASK sections, where its ISR cannot
 * run, and inside ctl's BASEPRI section), for several lead times. The
 * output must go low at 500 ms, the trip must be latched and reported, and
 * the host keeps repeating EMOUT FWD every 20 ms afterwards. */
static int g_masked(void)
{
    static const double lead_us[] = {0, 3, 10, 25, 100};
    int cases = 0;
    for (int all = 1; all >= 0; all--)
    for (size_t l = 0; l < sizeof lead_us / sizeof lead_us[0]; l++) {
        for (long k = 1;; k++) {
            char what[96];
            snprintf(what, sizeof what, "masked %s lead=%.0fus hook=%ld", all ? "all-expire" : "first-expires", lead_us[l], k);
            board_reset();
            jump_all = all;
            cmd("EMOUT FWD");
            uint64_t t0 = on_since[P_EM1];
            run_until(t0 + MAX_ON - US(lead_us[l]) - US(500), US(500));
            advance_to(t0 + MAX_ON - US(lead_us[l]));
            hook_at = hook_n + k;
            cmd("EMOUT FWD");
            int fired = hook_fired;
            hook_at = -1;
            for (int i = 0; i < 40; i++) {
                run_until(now + MS(20), US(250));
                cmd("EMOUT FWD");
            }
            check_common(what, 0);
            if (!count("ERR;cmd=GUARD;reason=")) fail(what, "no GUARD trip reported");
            if (periods[P_EM1] < 2) fail(what, "IN1 never went low and back (periods=%llu)", (unsigned long long)periods[P_EM1]);
            cases++;
            if (!fired) break;
        }
    }
    printf("masked: %d expiry placements in a repeated EMOUT, none extended IN1 past %u ms\n", cases, CTL_MAX_ON_MS);
    return 0;
}

/* Repeats before the expiry never extend; FWD -> REV joins the run. */
static int g_repeat(void)
{
    board_reset();
    cmd("EMOUT FWD");
    static const int at[] = {100, 200, 300, 400, 450, 490, 499};
    for (size_t i = 0; i < sizeof at / sizeof at[0]; i++) {
        run_until(MS(at[i]), US(250));
        cmd("EMOUT FWD");
    }
    run_until(MS(520), US(250));
    check_common("repeat FWD", 0);
    if (lvl[P_EM1] || count("ERR;cmd=GUARD;reason=max_on;trips=1") != 1)
        fail("repeat FWD", "IN1 high=%d, on %.3f ms", lvl[P_EM1], tms(on_max(P_EM1)));
    run_until(MS(600), US(250));
    if (guard_latched()) fail("repeat FWD", "latch not cleared after the report");
    cmd("EMOUT FWD");
    settle();
    if (!lvl[P_EM1]) fail("repeat FWD", "EMOUT refused after the latch cleared");
    cmd("EMOUT OFF");
    if (any_high()) fail("repeat FWD", "EMOUT OFF left an output high");

    board_reset();
    cmd("EMOUT FWD");
    run_until(MS(300), US(250));
    cmd("EMOUT REV");
    if (lvl[P_EM1] || !lvl[P_EM2]) fail("repeat REV", "IN1=%d IN2=%d", lvl[P_EM1], lvl[P_EM2]);
    run_until(MS(900), US(250));
    check_common("repeat REV", 0);
    if (on_max(P_COIL) > MAX_ON || lvl[P_COIL]) fail("repeat REV", "coil on %.3f ms", tms(on_max(P_COIL)));
    printf("repeat: EMOUT repeats and FWD->REV keep the coil within %.3f ms\n", tms(on_max(P_COIL)));
    return 0;
}

/* Normal runs never trip and pulses keep their width. */
static int g_solrun(void)
{
    board_reset();
    cmd("SOLRUN 300 150 12");
    run_until(MS(3900), US(200));
    check_common("solrun", 0);
    if (count("ERR;cmd=GUARD")) fail("solrun", "guard tripped on a normal run");
    if (!count("DONE;count=12")) fail("solrun", "no DONE");
    if (periods[P_SOL] != 12 || max_on[P_SOL] > MS(150) + US(200) || max_on[P_SOL] + TICK < MS(150)) /* rises on TIM1's first tick */
        fail("solrun", "%llu pulses, longest %.3f ms", (unsigned long long)periods[P_SOL], tms(max_on[P_SOL]));
    if (guard_latched() || any_high()) fail("solrun", "latched=%u", (unsigned)guard_latched());

    board_reset();
    cmd("SOLRUN 600 498 2"); /* longest accepted pulse: 498 + 2 = the max-on */
    run_until(MS(1300), US(200));
    check_common("solrun 498", 0);
    if (count("ERR;cmd=GUARD") || periods[P_SOL] != 2) fail("solrun 498", "tripped or pulses=%llu", (unsigned long long)periods[P_SOL]);
    printf("solrun: 12 + 2 pulses, no trip, widths exact\n");
    return 0;
}

/* The closer (0.11.5): ISR-guarded like MARKER, with the per-closure maximum
 * and duty from ctl.c. A stuck main loop cannot keep it closed past the
 * pulse cutoff (hold + 2 ms) or the 500 ms max-on; a live loop opens it at
 * the commanded time and never trips the guard. */
static int g_closer(void)
{
    /* CLOSE = a 498 ms closure; main loop stuck right after it */
    board_reset();
    cmd("CLOSE");
    sync();
    if (!lvl[P_CLOSER] || !lvl[P_MARKER]) fail("closer close", "closer %d marker %d", lvl[P_CLOSER], lvl[P_MARKER]);
    advance_to(now + MS(2000));
    check_common("closer close", 0);
    if (lvl[P_CLOSER] || max_on[P_CLOSER] > MS(CTL_CLOSER_MAX_MS + CTL_GUARD_MARGIN_MS))
        fail("closer close", "closer on %.3f ms, still %d", tms(on_max(P_CLOSER)), lvl[P_CLOSER]);
    if (!guard_latched()) fail("closer close", "no trip latched for a closure the loop never ended");
    loop_pass();
    loop_pass();
    if (!count("ERR;cmd=GUARD;reason=pulse") || guard_latched()) fail("closer close", "trip not reported / latch kept");
    /* the release came due during the stall too: the trip is still a
     * fail-safe stop, reported once (ctl.c records it when the closure ends) */
    if (count("ERR;cmd=FAILSAFE;reason=guard\r\nSTOPPED") != 1) fail("closer close", "no FAILSAFE guard + STOPPED for the cut closure");
    double stuck = tms(max_on[P_CLOSER]);

    /* HALL: PULSE 20 with the loop stuck: open at 20 + 2 ms */
    board_reset();
    cmd("CLOSERLIM HALL");
    cmd("PULSE 20");
    advance_to(now + MS(1000));
    check_common("closer hall", 0);
    if (lvl[P_CLOSER] || max_on[P_CLOSER] > MS(CTL_HALL_MAX_MS + CTL_GUARD_MARGIN_MS) || periods[P_CLOSER] != 1)
        fail("closer hall", "closer on %.3f ms (limit %u + %u)", tms(max_on[P_CLOSER]), CTL_HALL_MAX_MS, CTL_GUARD_MARGIN_MS);
    run_until(now + MS(10), US(100));
    if (count("ERR;cmd=FAILSAFE;reason=guard\r\nSTOPPED") != 1) fail("closer hall", "no FAILSAFE guard for the cut PULSE");
    double hall = tms(max_on[P_CLOSER]);

    /* the same with the loop alive: opened on time, no trip */
    board_reset();
    cmd("CLOSERLIM HALL");
    cmd("PULSE 20");
    run_until(now + MS(300), US(100));
    check_common("closer hall live", 0);
    if (count("ERR;cmd=GUARD") || periods[P_CLOSER] != 1 || max_on[P_CLOSER] > MS(20) + US(100) || max_on[P_CLOSER] < MS(20))
        fail("closer hall live", "periods %llu, on %.3f ms", (unsigned long long)periods[P_CLOSER], tms(max_on[P_CLOSER]));

    /* click run: every closure exact, no trip */
    board_reset();
    cmd("CLICKCH b1 gnd act");
    cmd("CLICKRUN 100 40 10");
    run_until(now + MS(1200), US(100));
    check_common("closer clickrun", 0);
    if (count("ERR;cmd=GUARD") || count("FAILSAFE") || periods[P_CLOSER] != 10 || max_on[P_CLOSER] > MS(40) + US(100) ||
        !count("DONE;count=10"))
        fail("closer clickrun", "periods %llu, on %.3f ms", (unsigned long long)periods[P_CLOSER], tms(max_on[P_CLOSER]));

    /* a click run whose loop stalls mid-closure: the guard opens the closer,
     * ctl.c stops the run (FAILSAFE guard) and nothing closes again */
    board_reset();
    cmd("CLICKCH b1 gnd act");
    cmd("CLICKRUN 100 40 10");
    run_until(now + MS(30), US(100));
    if (!lvl[P_CLOSER]) fail("closer stall", "not closed at 30 ms");
    advance_to(now + MS(300)); /* stall */
    run_until(now + MS(1500), US(100));
    check_common("closer stall", 0);
    if (!count("ERR;cmd=FAILSAFE;reason=guard\r\nSTOPPED") || periods[P_CLOSER] != 1 || ctl_run_active() ||
        max_on[P_CLOSER] > MS(40 + CTL_GUARD_MARGIN_MS))
        fail("closer stall", "periods %llu, on %.3f ms, run %d", (unsigned long long)periods[P_CLOSER], tms(max_on[P_CLOSER]),
             ctl_run_active());
    printf("closer: CLOSE stuck loop cut at %.3f ms, HALL PULSE 20 cut at %.3f ms, live loop exact, stalled run stopped\n",
           stuck, hall);
    return 0;
}

/* Sustained capture interrupts (TIM2 back to back) must not delay the
 * ISR-guarded cutoffs; the TIM1 pins do not depend on any interrupt. */
static int g_load(void)
{
    board_reset();
    port_marker(1); /* MARKER: GPIO, ISR-guarded */
    load_until = MS(3000);
    advance_to(MS(3100));
    check_common("load MARKER", US(20));
    if (lvl[P_MARKER]) fail("load MARKER", "still high");
    uint64_t lat = max_isr_latency, marker_on = max_on[P_MARKER];

    board_reset();
    cmd("EMOUT FWD");
    isr_dead = 1; /* even if no guard ISR could run */
    load_until = MS(3000);
    advance_to(MS(3100));
    check_common("load EMOUT", 0);
    if (lvl[P_EM1]) fail("load EMOUT", "IN1 still high");

    if (!(IRQ_PRIO_GUARD < IRQ_PRIO_CAPTURE && IRQ_PRIO_CAPTURE < IRQ_PRIO_EXTI))
        fail("load prio", "guard %u capture %u exti %u", IRQ_PRIO_GUARD, IRQ_PRIO_CAPTURE, IRQ_PRIO_EXTI);

    board_reset();
    for (int i = 0; i < 160; i++)
        if (nv_en[i] && i != TIM1_UP_IRQn && i != TIM6_DAC_IRQn && i != TIM7_IRQn && nv_prio[i] <= nv_prio[TIM7_IRQn])
            fail("load prio", "IRQ %d at priority %u shares the guard level", i, nv_prio[i]);
    loop_pass();
    if (count("reason=prio")) fail("load prio", "guard_audit flagged a correct table");

    board_reset();
    nv_prio[77] = 0; /* someone sets OTG_HS to the guard level */
    guard_audit();
    loop_pass();
    if (!count("ERR;cmd=GUARD;reason=prio;irq=77")) fail("load audit", "IRQ 77 at the guard level not reported");
    printf("load: MARKER cut at %.3f ms under sustained capture IRQs (ISR latency %.3f us); IN1 cut by TIM1\n",
           tms(marker_on), (double)lat / 200.0);
    return 0;
}

/* A long irq_mask_save() section (main loop or ctl) does not delay the guard. */
static int g_mask(void)
{
    if ((IRQ_BASEPRI_MASK >> (8u - IRQ_NVIC_PRIO_BITS)) != IRQ_PRIO_CAPTURE)
        fail("mask", "BASEPRI 0x%x does not mask capture", (unsigned)IRQ_BASEPRI_MASK);
    board_reset();
    port_marker(1);
    advance_to(MS(480));
    uint32_t s = port_irq_save();
    advance_to(MS(560)); /* 80 ms inside the critical section */
    port_irq_restore(s);
    check_common("mask", US(20));
    if (lvl[P_MARKER]) fail("mask", "MARKER still high");
    printf("mask: MARKER cut at %.3f ms during an 80 ms irq_mask_save section\n", tms(max_on[P_MARKER]));
    return 0;
}

/* The latch holds until the trip is reported and the pads read low. */
static int g_latch(void)
{
    board_reset();
    cmd("EMOUT FWD");
    advance_to(MS(600)); /* expiry, main loop stuck */
    if (!guard_latched()) fail("latch", "not latched after the expiry");
    cdc_fail = 1;
    for (int i = 0; i < 20; i++) run_until(now + MS(5), US(500));
    cmd("EMOUT FWD");
    settle();
    if (lvl[P_EM1] || !guard_latched()) fail("latch", "drive allowed before the trip was reported");
    cdc_fail = 0;
    stuck_high_idr = EM_IN1_PIN; /* pad reads high: driver fault or short */
    loop_pass();
    if (!count("ERR;cmd=GUARD;reason=max_on;trips=1")) fail("latch", "trip not reported");
    if (!guard_latched()) fail("latch", "cleared while a pad read high");
    cmd("EMOUT FWD");
    settle();
    if (lvl[P_EM1]) fail("latch", "drive allowed while latched");
    stuck_high_idr = 0;
    loop_pass();
    if (guard_latched()) fail("latch", "not cleared once reported and low");
    cmd("EMOUT FWD");
    settle();
    if (!lvl[P_EM1]) fail("latch", "drive refused after the latch cleared");
    run_until(now + MS(700), US(500));
    check_common("latch", 0);
    printf("latch: holds until reported and every pad reads low\n");
    return 0;
}

/* A core stall (600 ms, PRIMASK held, no ISR) between every pair of
 * register writes of the TIM1 arm sequence, for a drive from idle, a drive
 * after a software stop mid-run (CNT left non-zero) and a SOLRUN pulse. No
 * TIM1 pin may be high while the counter is stopped (checked at every
 * write), and with the ISRs dead the pin must be low by 900 ms. */
static void stall_setup(int c)
{
    board_reset();
    if (c == 2) {
        cmd("EMOUT FWD");
        run_until(MS(100), US(500));
        cmd("EMOUT OFF");
    }
    if (c == 3) cmd("SOLRUN 300 150 1");
}

static int tim1_high(void) { return lvl[P_EM1] || lvl[P_EM2] || lvl[P_SOL]; }

static void stall_action(int c)
{
    if (c == 0) cmd("EMOUT FWD");
    if (c == 1) cmd("EMOUT REV");
    if (c == 2) cmd("EMOUT REV");
    for (uint64_t end = now + MS(100); !tim1_high() && now < end;) run_until(now + US(100), US(100));
}

static int g_stall(void)
{
    static const char *name[] = {"EMOUT FWD", "EMOUT REV", "REV after OFF mid-run", "SOLRUN pulse"};
    int cases = 0;
    for (int c = 0; c < 4; c++) {
        stall_setup(c); /* dry run: how many points the arm sequence has */
        long n0 = tp_n;
        stall_action(c);
        long np = tp_n - n0;
        if (!tim1_high() || np < 6) fail(name[c], "dry run: high=%d, %ld test points", tim1_high(), np);
        for (long k = 1; k <= np; k++) {
            char what[64];
            snprintf(what, sizeof what, "stall %s at point %ld/%ld", name[c], k, np);
            stall_setup(c);
            uint64_t t0 = now;
            tp_at = tp_n + k;
            tp_halt = MS(600);
            stall_action(c);
            if (tp_n < tp_at) fail(what, "stall point not reached");
            isr_dead = 1; /* main loop and ISRs gone: the hardware alone */
            advance_to(t0 + MS(900));
            if (tim1_high()) fail(what, "a TIM1 pin still high at 900 ms (IN1=%d IN2=%d SOL=%d)", lvl[P_EM1], lvl[P_EM2], lvl[P_SOL]);
            check_common(what, MS(1000));
            cases++;
        }
    }
    printf("stall: %d stall placements in the TIM1 arm sequence, no pin high without a running counter\n", cases);
    return 0;
}

/* Random command streams with expiries injected at random hooks, stalls,
 * capture bursts and long critical sections. */
static uint64_t rng = 0x2545F4914F6CDD1Dull;
static uint32_t rnd(uint32_t n)
{
    rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17;
    return (uint32_t)(rng % n);
}

static int g_fuzz(void)
{
    int trips = 0, n = 300;
    for (int it = 0; it < n; it++) {
        char what[64], line[48];
        snprintf(what, sizeof what, "fuzz it=%d", it);
        board_reset();
        uint32_t du = 20 + rnd(470), iv = du + 5 + rnd(200);
        while (now < MS(3000)) {
            if (rnd(4) == 0) hook_at = hook_n + 1 + rnd(40), jump_all = (int)rnd(2);
            switch (rnd(12)) {
            case 0: cmd("EMOUT FWD"); break;
            case 1: cmd("EMOUT REV"); break;
            case 2: cmd("EMOUT OFF"); break;
            case 3:
                snprintf(line, sizeof line, "SOLRUN %u %u %u", iv, du, 1 + rnd(5));
                cmd(line);
                break;
            case 4: feed("STOP\r\n"); loop_pass(); break;
            case 5: port_marker(1); break;
            case 6: port_marker(0); break;
            case 7: advance_to(now + MS(rnd(700))); break;          /* main loop stalled */
            case 8: load_until = now + MS(rnd(400)); advance_to(load_until); break;
            case 9: {
                uint32_t s = port_irq_save();
                advance_to(now + US(rnd(20000)));
                port_irq_restore(s);
                break;
            }
            default: run_until(now + MS(rnd(120)), US(500)); break;
            }
            hook_at = -1;
        }
        run_until(MS(3700), US(500));
        check_common(what, US(20));
        /* every SOL pulse is armed with du + margin and TIM6 only moves earlier while on */
        if (on_max(P_SOL) > MS(du + CTL_GUARD_MARGIN_MS) + TICK)
            fail(what, "SOL_IN on %.3f ms, pulse %u ms", tms(on_max(P_SOL)), du);
        if (count("ERR;cmd=GUARD")) trips++;
    }
    printf("fuzz: %d random streams, guard tripped in %d, invariants held\n", n, trips);
    return 0;
}

/* NMI and every fault vector: each actuator output and the closer read
 * low at the pad right after the handler, from any state (closer closed,
 * SOL pulse, EM forward, MARKER on), with interrupts masked or not. STOP
 * opens the closer through main.c; a fault must do it itself. */
#ifndef OLD_GUARD_API
static jmp_buf fault_jb;
void fake_fault_halt(void) { longjmp(fault_jb, 1); }

static int closer_pads(void) { return pin_level(&fake_gpioe, __builtin_ctz(CTRL_PIN), 0); }

static int g_fault(void)
{
    static void (*const vec[])(void) = {NMI_Handler, HardFault_Handler, MemManage_Handler, BusFault_Handler,
                                        UsageFault_Handler};
    static const char *const vname[] = {"NMI", "HardFault", "MemManage", "BusFault", "UsageFault"};
    volatile int cases = 0;
    for (volatile unsigned v = 0; v < sizeof vec / sizeof vec[0]; v++) {
        for (volatile int st = 0; st < 3; st++) {
            char what[64];
            snprintf(what, sizeof what, "fault %s state %d", vname[v], st);
            board_reset();
            guard_closer(1); /* closer closed (guarded since 0.11.5) */
            if (st == 0) {
                port_marker(1);
            } else if (st == 1) {
                port_guard_pulse(150000);
                port_sol(1);
                port_marker(1);
            } else {
                cmd("EMOUT FWD");
            }
            settle();
            if (closer_pads() != 1) fail(what, "closer not closed before the fault (%x)", closer_pads());
            if (!any_high()) fail(what, "no actuator output on before the fault");
            isr_dead = 1; /* a fault: no ISR and no main loop from here */
            if (st == 2) __disable_irq();
            if (!setjmp(fault_jb)) {
                vec[v]();
                fail(what, "handler returned");
            }
            sync();
            if (closer_pads()) fail(what, "closer still closed after the fault handler: %x", closer_pads());
            if (any_high())
                fail(what, "output high after the fault handler (IN1=%d IN2=%d SOL=%d MARKER=%d)", lvl[P_EM1], lvl[P_EM2],
                     lvl[P_SOL], lvl[P_MARKER]);
            advance_to(now + MS(900));
            if (closer_pads() || any_high()) fail(what, "an output came back after the fault");
            primask = 0;
            cases++;
        }
    }
    printf("fault: %d fault entries, closer open and every actuator pin low at the pad\n", cases);
    return 0;
}
#endif

int main(int argc, char **argv)
{
    const char *g = argc > 1 ? argv[1] : "";
    int all = !*g, n = 0;
    if (all || !strcmp(g, "hw")) n += g_hw() == 0;
    if (all || !strcmp(g, "mixed")) n += g_mixed() == 0;
    if (all || !strcmp(g, "masked")) n += g_masked() == 0;
    if (all || !strcmp(g, "repeat")) n += g_repeat() == 0;
    if (all || !strcmp(g, "solrun")) n += g_solrun() == 0;
    if (all || !strcmp(g, "closer")) n += g_closer() == 0;
    if (all || !strcmp(g, "load")) n += g_load() == 0;
    if (all || !strcmp(g, "mask")) n += g_mask() == 0;
    if (all || !strcmp(g, "latch")) n += g_latch() == 0;
    if (all || !strcmp(g, "stall")) n += g_stall() == 0;
    if (all || !strcmp(g, "fuzz")) n += g_fuzz() == 0;
#ifndef OLD_GUARD_API
    if (all || !strcmp(g, "fault")) n += g_fault() == 0;
#endif
    if (!n) {
        fprintf(stderr, "unknown group %s\n", g);
        return 2;
    }
    printf("test_guard: %d group(s) passed\n", n);
    return 0;
}
