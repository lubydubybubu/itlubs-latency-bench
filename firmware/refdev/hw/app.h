/* Hardware glue shared between the files in hw/. Pin map: firmware/refdev/README.md. */
#pragma once
#include <stdint.h>

#include "desc.h"
#include "engine.h"
#include "setuplog.h"
#include "usbctl.h"

/* pins */
#define PIN_STIM 8u      /* PA8  TIM1_CH1, REF_STIM (low = pressed) */
#define PIN_VBUS 12u     /* PB12 REF_VBUS_DET (high = loop cable powered) */
#define PIN_LED 8u       /* PB8  REF_LED, D22 (high = on) */
#define PIN_MARK 9u      /* PB9  REF_MARK, TP4 */
#define PIN_TX 9u        /* PA9  USART1 TX (J20-5) */
#define PIN_RX 10u       /* PA10 USART1 RX (J20-6) */

#define IRQ_PRIO 0x80u   /* every ISR: same priority, no nesting */

extern struct ref_engine g_eng;
extern struct ref_setuplog g_log;
extern struct ref_desc_set g_desc;
extern struct ref_usbctl g_ctl;
extern char g_serial[17];
extern volatile uint32_t g_last_edge_ms;
extern volatile uint8_t g_any_edge;

/* stim.c: TIM1 time base, capture and delayed release */
void stim_init(void);
uint64_t ticks_now_isr(void);   /* inside an ISR or with interrupts off */
uint64_t ticks_now(void);       /* anywhere */
void stim_release(uint64_t now);/* release due edges, kick the endpoints, schedule the next */
static inline uint32_t ms_now(void) { return (uint32_t)(ticks_now() / (REF_TICKS_PER_US * 1000u)); }

/* usbd.c: USBHS device */
void usbd_init(uint8_t mode);   /* controller reset, descriptors of `mode`, pull-up off */
void usbd_connect(int on);      /* D+ pull-up (only while VBUS is present) */
void usbd_kick(uint8_t i);      /* an edge was released (or stream mode turned on): arm endpoint i now if possible */
void usbd_kick_all(void);       /* every endpoint (after a TX / MOTION change), interrupts off */
void usbd_idle_poll(void);      /* main loop, interrupts off: HID idle reports due in event mode */
uint8_t usbd_configured(void);
uint8_t usbd_hs(void);          /* negotiated speed is high speed */
extern volatile uint8_t g_mode_request; /* 0xFF = none, else a mode asked for by the vendor request */
extern volatile uint32_t g_usb_resets, g_usb_suspends, g_kick_busy;
extern volatile uint32_t g_arm_slack_max; /* ticks: arm time -> ACK response written, worst case */
extern volatile uint32_t g_arm_held;      /* edge reports armed while UIF_TRANSFER was pending (INT_BUSY NAKs until cleared) */

/* uart.c: USART1 console */
void uart_init(void);
void uart_puts(const char *s);  /* non-blocking: queued, dropped (counted) when full */
void uart_puts_wait(const char *s); /* main loop only: waits for queue space */
void uart_poll_tx(void);
int uart_getc(void);            /* -1 = none */
extern volatile uint32_t g_uart_dropped, g_uart_rx_overrun;
extern uint32_t g_uart_baud;            /* console rate in use (include/uartcfg.h) */

static inline void irq_off(void) { __asm volatile("csrc mstatus, 8"); }
static inline void irq_on(void) { __asm volatile("csrs mstatus, 8"); }
