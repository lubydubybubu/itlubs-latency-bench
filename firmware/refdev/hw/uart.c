/* USART1 console on J20 (PA9 TX, PA10 RX), 921600 8N1 (115200 when the
 * clock fell back to HSI 8 MHz, include/uartcfg.h). RX by interrupt into
 * a ring, TX queued and drained from the main loop (never blocks an ISR). */
#include "app.h"
#include "ch32v305.h"
#include "clock.h"
#include "uartcfg.h"

#define TXQ 4096u
#define RXQ 256u
static char txq[TXQ];
static volatile uint16_t tx_wr, tx_rd;
static volatile char rxq[RXQ];
static volatile uint16_t rx_wr, rx_rd;
volatile uint32_t g_uart_dropped, g_uart_rx_overrun;
uint32_t g_uart_baud;

void USART1_IRQHandler(void) __attribute__((interrupt));
void USART1_IRQHandler(void)
{
    uint16_t sr = USART1->STATR;
    if (sr & (USART_STATR_RXNE | USART_STATR_ORE)) {
        char ch = (char)USART1->DATAR; /* also clears ORE */
        if (sr & USART_STATR_ORE) g_uart_rx_overrun++;
        if ((uint16_t)(rx_wr - rx_rd) < RXQ) rxq[rx_wr++ % RXQ] = ch;
        else g_uart_rx_overrun++;
    }
}

void uart_init(void)
{
    RCC->APB2PCENR |= RCC_USART1EN | RCC_IOPAEN | RCC_AFIOEN;
    /* PA9 alternate push-pull 50 MHz (0xB), PA10 input with pull-up (0x8) */
    GPIOA->CFGHR = (GPIOA->CFGHR & ~(0xFFu << 4)) | (0xBu << 4) | (0x8u << 8);
    GPIOA->BSHR = 1u << PIN_RX;
    /* PCLK2 = SystemCoreClock (HPRE = PPRE2 = /1): 144 MHz, or 8 MHz on the HSI fallback */
    g_uart_baud = ref_uart_baud_for(SystemCoreClock);
    USART1->BRR = ref_uart_brr(SystemCoreClock, g_uart_baud); /* 144 MHz: 156 = 923077 baud */
    USART1->CTLR1 = USART_CTLR1_UE | USART_CTLR1_TE | USART_CTLR1_RE | USART_CTLR1_RXNEIE;
    NVIC_SetPriority(USART1_IRQn, IRQ_PRIO);
    NVIC_EnableIRQ(USART1_IRQn);
}

void uart_puts(const char *s)
{
    uint16_t n = 0;
    while (s[n]) n++;
    if ((uint16_t)(TXQ - (uint16_t)(tx_wr - tx_rd)) < n) { /* whole lines or nothing */
        g_uart_dropped++;
        return;
    }
    for (uint16_t i = 0; i < n; i++) txq[tx_wr++ % TXQ] = s[i];
}

void uart_puts_wait(const char *s)
{
    uint16_t n = 0;
    while (s[n]) n++;
    if (n > TXQ) return;
    while ((uint16_t)(TXQ - (uint16_t)(tx_wr - tx_rd)) < n) uart_poll_tx();
    uart_puts(s);
}

void uart_poll_tx(void)
{
    while (tx_rd != tx_wr && (USART1->STATR & USART_STATR_TXE)) USART1->DATAR = (uint16_t)(uint8_t)txq[tx_rd++ % TXQ];
}

int uart_getc(void)
{
    if (rx_rd == rx_wr) return -1;
    return (uint8_t)rxq[rx_rd++ % RXQ];
}
