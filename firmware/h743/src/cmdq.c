#include "cmdq.h"

#include <string.h>

static char rx_line[CMDQ_LINE_MAX];
static uint8_t rx_len, rx_discard;
static char line_q[CMDQ_DEPTH][CMDQ_LINE_MAX];
static volatile uint8_t q_head, q_tail;  /* head: ISR, tail: main loop */
static volatile uint8_t stop_mark;       /* q_head when the latest STOP arrived (ISR) */
static volatile uint32_t stop_seq;       /* STOPs received (ISR) */
static uint32_t stop_seen;               /* STOPs handled (main loop) */
static volatile uint32_t rx_dropped;
static volatile uint32_t rx_bytes;       /* every byte received (host heartbeat) */
static volatile uint8_t close_mark;      /* q_head when the latest close happened (ISR) */
static volatile uint8_t close_why_isr;   /* reasons since the last CMDQ_CLOSED (ISR) */
static volatile uint32_t close_seq;      /* closes (ISR) */
static volatile uint32_t close_stop_seq; /* stop_seq at the latest close (ISR) */
static uint32_t close_seen;              /* closes handled (main loop) */
static uint8_t close_why;                /* reasons of the close last returned */

void cmdq_reset(void)
{
    rx_len = rx_discard = 0;
    q_head = q_tail = stop_mark = 0;
    stop_seq = stop_seen = 0;
    rx_dropped = 0;
    rx_bytes = 0;
    close_mark = close_why_isr = close_why = 0;
    close_seq = close_stop_seq = close_seen = 0;
}

void cmdq_rx_byte(uint8_t c)
{
    rx_bytes = rx_bytes + 1;
    if (c != '\r' && c != '\n') {
        if (rx_discard) return;
        if (rx_len < CMDQ_LINE_MAX - 1) {
            rx_line[rx_len++] = (char)c;
        } else { /* over-long line: drop it up to the next terminator */
            rx_len = 0;
            rx_discard = 1;
            rx_dropped++;
        }
        return;
    }
    if (rx_discard) {
        rx_discard = 0;
        return;
    }
    if (!rx_len) return;
    rx_line[rx_len] = 0;
    uint8_t n = rx_len;
    rx_len = 0;
    while (n && rx_line[n - 1] == ' ') rx_line[--n] = 0;
    if (!strcmp(rx_line, "STOP")) {
        /* the consumer reads mark and seq with interrupts off (cmdq_next) */
        stop_mark = q_head;
        stop_seq = stop_seq + 1;
        return;
    }
    if ((uint8_t)(q_head - q_tail) >= CMDQ_DEPTH) {
        rx_dropped++;
        return;
    }
    memcpy(line_q[q_head & (CMDQ_DEPTH - 1)], rx_line, (size_t)n + 1);
    q_head = (uint8_t)(q_head + 1);
}

void cmdq_port_closed(uint8_t why)
{
    rx_len = rx_discard = 0; /* a partial line of the closed session is gone; the next byte starts a new one */
    close_mark = q_head;
    close_stop_seq = stop_seq;
    close_why_isr = (uint8_t)(close_why_isr | why);
    close_seq = close_seq + 1;
}

int cmdq_next(char line[CMDQ_LINE_MAX])
{
    int r = CMDQ_NONE;
    uint32_t irq = port_irq_save(); /* the ISR cannot add a line, a STOP or a close until restore */
    if (close_seq != close_seen) {
        close_seen = close_seq;
        /* discard every line received before the close; never move the
         * tail back over lines a flush already discarded */
        if ((uint8_t)(close_mark - q_tail) <= (uint8_t)(q_head - q_tail)) q_tail = close_mark;
        stop_seen = close_stop_seq; /* STOPs before the close: the fail-safe stop answers them */
        close_why = close_why_isr;
        close_why_isr = 0;
        r = CMDQ_CLOSED;
    } else if (stop_seq != stop_seen) {
        stop_seen = stop_seq;
        q_tail = stop_mark; /* discard every line received before the latest STOP */
        r = CMDQ_STOP;
    } else if (q_tail != q_head) {
        memcpy(line, line_q[q_tail & (CMDQ_DEPTH - 1)], CMDQ_LINE_MAX);
        q_tail = (uint8_t)(q_tail + 1);
        r = CMDQ_LINE;
    }
    port_irq_restore(irq);
    return r;
}

uint8_t cmdq_closed_why(void) { return close_why; }
uint32_t cmdq_dropped(void) { return rx_dropped; }
uint32_t cmdq_rx_bytes(void) { return rx_bytes; }

void cmdq_flush(void)
{
    uint32_t irq = port_irq_save();
    q_tail = q_head;
    if (rx_len) rx_discard = 1; /* a partial line in flight is dropped up to its terminator */
    rx_len = 0;
    port_irq_restore(irq);
}
