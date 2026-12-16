/* itlubs-bench v0.8 firmware skeleton (STM32H743VIT6).
 *
 * Every timestamp comes from one clock (TIM2, 200 MHz, 64-bit extended);
 * no PC clock is involved. The web page (web/benchmark, Web Serial on the
 * CONTROL port) sends commands and receives text lines.
 *
 * Commands (one per line):
 *   STATUS
 *   CLOSE <ch> | OPEN <ch> | PULSE <ch> <ms>      direct-wiring closers, ch = 1..4
 *   SOLRUN <interval_ms> <duration_ms> <count>     sensor jig run (mouse-move-latch): the
 *                                                  solenoid pushes the plate; EMRUN = alias;
 *                                                  duration <= 498 ms (hardware guard, guard.c)
 *   EMOUT FWD | REV | OFF                          EM OUT H-bridge by hand (use unknown)
 *   HIDMOVE <dx> <dy> | HIDCLICK <ms>              board-generated input on the HS HID port
 *   HSMODE HID | HSMODE HOST                       route the HS PHY (host capture: TODO)
 *   STOP                                           always handled, even if other lines are
 *                                                  queued or dropped; discards every line sent
 *                                                  before it, drives the solenoid, EM OUT and
 *                                                  closers off, then acknowledged with STOPPED
 * Output lines:
 *   EV;src=<sense1..4|motion|contact|pcin|sol>;node=<low|high>;t_us=<float>
 *                                                  (sol = solenoid drain SW; low = drive on)
 *   ACT;ch=<n>;on=<0|1>;t_us=<float>
 *   SOL;n=<i>;on=<0|1>;t_us=<float>                solenoid gate command edge
 *   HID;t_us=<float>                               HS HID IN transfer completed
 *   RPT;len=<n>;t_us=<float>;data=<hex>            DUT report (host mode, TODO)
 *   RES;<index>,<latency_us>,<flag>;motion_us=<f>;total_us=<f>;drive=<sense|cmd>;drive_us=<f>
 *   DONE;count=<n>;capture=board-host
 *   STOPPED                                        STOP acknowledgement (retried until sent)
 *   STATE;...   ERR;...                            ERR;cmd=RX;reason=overflow;dropped=<n>
 *                                                  ERR;cmd=GUARD;reason=<pulse|max_on>;trips=<n>
 *                                                  (hardware guard forced the actuators off, guard.c)
 * The CSV part of RES is the existing result row format "index,latency,flag".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "cdc_if.h"
#include "cmdq.h"
#include "ctl.h"
#include "events.h"
#include "guard.h"
#include "irq.h"
#include "timebase.h"
#include "usbd_cdc.h"
#include "usbd_core.h"
#include "usbd_desc.h"
#include "usbd_hid.h"

#define FW_VERSION "0.8.0"

USBD_HandleTypeDef usbd_ctl; /* CONTROL: OTG_FS, CDC */
USBD_HandleTypeDef usbd_hid; /* HS HID: OTG_HS + ULPI, mouse */

/* ------------------------------------------------------------ port (ctl.h) */
/* BASEPRI, never PRIMASK: the guard IRQs stay live (irq.h). port_sol,
 * port_em, port_marker and port_guard_pulse are in guard.c. */
uint32_t port_irq_save(void) { return irq_mask_save(); }
void port_irq_restore(uint32_t s) { irq_mask_restore(s); }
int port_write(const char *s, uint16_t n) { return cdc_write(s, n); }

/* ------------------------------------------------------------ closers */
static uint64_t closer_release_at[NCLOSER];

/* Timestamp and pin change back to back with interrupts off. MARKER mirrors
 * every closer command for logic-analyzer checks. */
static void closer(int i, int on)
{
    struct event e = {0};
    e.kind = EV_ACT;
    e.ch = (uint8_t)i;
    e.level = (uint8_t)on;
    uint32_t m = irq_mask_save();
    e.t = tb_now();
    HAL_GPIO_WritePin(CTRL_PORT, CTRL_PIN[i], on ? GPIO_PIN_SET : GPIO_PIN_RESET);
    port_marker(on); /* guarded like the other actuator outputs (max-on) */
    irq_mask_restore(m);
    ev_push(&e);
}

/* ------------------------------------------------------------ HS HID (board-generated input) */
static uint8_t hid_report[4]; /* boot mouse: buttons, dx, dy, wheel */

static void hid_send(uint8_t buttons, int8_t dx, int8_t dy)
{
    hid_report[0] = buttons;
    hid_report[1] = (uint8_t)dx;
    hid_report[2] = (uint8_t)dy;
    hid_report[3] = 0;
    if (usbd_hid.dev_state != USBD_STATE_CONFIGURED || USBD_HID_SendReport(&usbd_hid, hid_report, 4) != USBD_OK)
        out("ERR;cmd=HID;reason=not_ready");
}

static uint64_t hid_release_at;

/* ------------------------------------------------------------ commands
 * The USB ISR assembles lines into a small queue (cmdq.c); ctl.c takes STOP
 * or one line per main-loop pass. STOP never goes through the queue and
 * discards every line received before it, so nothing sent ahead of a STOP
 * can run after STOPPED. Lines that do not fit are reported as
 * ERR;cmd=RX;reason=overflow. */
void cmd_rx_byte(uint8_t c) { cmdq_rx_byte(c); } /* USB interrupt context */

void port_stop_board(void)
{
    for (int i = 0; i < NCLOSER; i++) {
        closer_release_at[i] = 0;
        closer(i, 0);
    }
    if (hid_release_at) {
        hid_release_at = 0;
        hid_send(0, 0, 0);
    }
}

static int channel_arg(const char *a)
{
    int ch = a ? atoi(a) : 0;
    return (ch >= 1 && ch <= NCLOSER) ? ch - 1 : -1;
}

void port_command(char *cmd, char *a1, char *a2, char *a3)
{
    (void)a3;
    if (!strcmp(cmd, "STATUS")) {
        out("STATE;fw=itlubs-bench-%s;tb_hz=%lu;ctl=%d;hid=%d;hs=%s;run=%d;drops=%lu;guard_latched=%lu;guard_crit_cyc=%lu",
            FW_VERSION, (unsigned long)TB_HZ, usbd_ctl.dev_state, usbd_hid.dev_state,
            HAL_GPIO_ReadPin(HS_PORT, HS_SEL_PIN) ? "HOST" : "HID", ctl_run_active(), (unsigned long)ev_drops(),
            (unsigned long)guard_latched(), (unsigned long)guard_crit_cycles());
    } else if (!strcmp(cmd, "CLOSE") || !strcmp(cmd, "OPEN") || !strcmp(cmd, "PULSE")) {
        int i = channel_arg(a1);
        if (i < 0) {
            out("ERR;cmd=%s;reason=channel", cmd);
        } else if (cmd[0] == 'C') {
            closer_release_at[i] = 0;
            closer(i, 1);
        } else if (cmd[0] == 'O') {
            closer_release_at[i] = 0;
            closer(i, 0);
        } else {
            long ms = a2 ? atol(a2) : 0;
            if (ms <= 0 || ms > 5000) {
                out("ERR;cmd=PULSE;reason=hold_ms");
            } else {
                closer(i, 1);
                closer_release_at[i] = tb_now() + ms_to_ticks((uint32_t)ms);
            }
        }
    } else if (!strcmp(cmd, "HIDMOVE")) {
        hid_send(0, (int8_t)(a1 ? atoi(a1) : 0), (int8_t)(a2 ? atoi(a2) : 0));
    } else if (!strcmp(cmd, "HIDCLICK")) {
        long ms = a1 ? atol(a1) : 0;
        if (ms <= 0 || ms > 5000) {
            out("ERR;cmd=HIDCLICK;reason=hold_ms");
        } else {
            hid_send(1, 0, 0);
            hid_release_at = tb_now() + ms_to_ticks((uint32_t)ms);
        }
    } else if (!strcmp(cmd, "HSMODE")) {
        if (a1 && !strcmp(a1, "HOST")) {
            /* TODO: stop the HS device, start the ULPI host (STM32_USB_Host_Library
             * HID class), timestamp each IN report as EV_RPT in the HCD callback. */
            out("ERR;cmd=HSMODE;reason=host_not_implemented");
        } else {
            HAL_GPIO_WritePin(HS_PORT, HS_SEL_PIN, GPIO_PIN_RESET);
            out("HSMODE;mode=HID");
        }
    } else {
        out("ERR;cmd=%s;reason=unknown", cmd);
    }
}

/* ------------------------------------------------------------ events -> text */
static void print_event(const struct event *e)
{
    static const char *src[] = {"sense1", "sense2", "sense3", "sense4"};
    double t = tb_us(e->t);
    switch (e->kind) {
    case EV_SENSE:
        out("EV;src=%s;node=%s;t_us=%.3f", src[e->ch & 3], e->level ? "low" : "high", t);
        break;
    case EV_MOTION:
        out("EV;src=motion;node=%s;t_us=%.3f", e->level ? "low" : "high", t);
        break;
    case EV_CONTACT:
        out("EV;src=contact;node=%s;t_us=%.3f", e->level ? "low" : "high", t);
        break;
    case EV_PCIN:
        out("EV;src=pcin;node=%s;t_us=%.3f", e->level ? "low" : "high", t);
        break;
    case EV_SOLSENSE: /* divided drain, not inverted: level = SW node level */
        out("EV;src=sol;node=%s;t_us=%.3f", e->level ? "high" : "low", t);
        break;
    case EV_ACT:
        out("ACT;ch=%u;on=%u;t_us=%.3f", e->ch + 1, e->level, t);
        break;
    case EV_SOL:
        out("SOL;n=%u;on=%u;t_us=%.3f", e->ch, e->level, t);
        break;
    case EV_HID:
        out("HID;t_us=%.3f", t);
        break;
    case EV_RPT: {
        char hex[17];
        uint8_t n = e->len > 8 ? 8 : e->len;
        for (uint8_t i = 0; i < n; i++) snprintf(hex + 2 * i, 3, "%02x", e->data[i]);
        hex[2 * n] = 0;
        out("RPT;len=%u;t_us=%.3f;data=%s", e->len, t, hex);
        break;
    }
    }
}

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
    uint32_t ctrl = 0;
    for (int i = 0; i < NCLOSER; i++) ctrl |= CTRL_PIN[i];
    gpio_out(CTRL_PORT, ctrl); /* all closers open */
    gpio_out(EM_PORT, EM_IN1_PIN | EM_IN2_PIN);
    gpio_out(SOL_PORT, SOL_IN_PIN); /* solenoid off (also 100k pulldowns on the board) */
    gpio_out(MARKER_PORT, MARKER_PIN);
    gpio_out(LED_PORT, LED_PIN);
    gpio_out(HS_PORT, HS_SEL_PIN | HS_OE_PIN | ULPI_RST_PIN); /* SEL=HID, OE enabled */

    gpio_edge_in(SENSE3_PORT, SENSE3_PIN);
    gpio_edge_in(SENSE4_PORT, SENSE4_PIN);
    gpio_edge_in(CONTACT_PORT, CONTACT_PIN);
    gpio_edge_in(PCIN_PORT, PCIN_PIN);
    gpio_edge_in(SOL_SENSE_PORT, SOL_SENSE_PIN);
    HAL_NVIC_SetPriority(EXTI0_IRQn, IRQ_PRIO_EXTI, 0);
    HAL_NVIC_EnableIRQ(EXTI0_IRQn);
    HAL_NVIC_SetPriority(EXTI15_10_IRQn, IRQ_PRIO_EXTI, 0);
    HAL_NVIC_EnableIRQ(EXTI15_10_IRQn);

    /* USB3300 reset pulse */
    HAL_GPIO_WritePin(HS_PORT, ULPI_RST_PIN, GPIO_PIN_SET);
    HAL_Delay(2);
    HAL_GPIO_WritePin(HS_PORT, ULPI_RST_PIN, GPIO_PIN_RESET);
    HAL_Delay(2);
}

static void usb_init(void)
{
    USBD_Init(&usbd_ctl, &CTL_Desc, DEVICE_FS);
    USBD_RegisterClass(&usbd_ctl, &USBD_CDC);
    USBD_CDC_RegisterInterface(&usbd_ctl, &cdc_fops);
    USBD_Start(&usbd_ctl);

    USBD_Init(&usbd_hid, &HID_Desc, DEVICE_HS);
    USBD_RegisterClass(&usbd_hid, &USBD_HID);
    USBD_Start(&usbd_hid);
}

int main(void)
{
    SCB_EnableICache();
    HAL_Init();
    clock_config();
    gpio_init();
    tb_init();
    guard_init();
    usb_init();
    guard_audit(); /* every IRQ is configured now */

    for (;;) {
        uint64_t now = tb_now();
        ctl_commands(); /* STOP (all actuators off, then STOPPED) or one command line */
        for (int i = 0; i < NCLOSER; i++) {
            if (closer_release_at[i] && now >= closer_release_at[i]) {
                closer_release_at[i] = 0;
                closer(i, 0);
            }
        }
        if (hid_release_at && now >= hid_release_at) {
            hid_release_at = 0;
            hid_send(0, 0, 0);
        }
        ctl_poll(now);
        guard_report();
        struct event e;
        while (ev_pop(&e)) {
            ctl_event(&e);
            print_event(&e);
        }
        HAL_GPIO_WritePin(LED_PORT, LED_PIN, (HAL_GetTick() / 500) & 1 ? GPIO_PIN_SET : GPIO_PIN_RESET);
    }
}
