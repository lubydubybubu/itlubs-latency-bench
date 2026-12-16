#include "events.h"
#include "stm32h7xx.h"
#include "irq.h"

#define RING 256u
static struct event ring[RING];
static volatile uint32_t head, tail, drops;

void ev_push(const struct event *e)
{
    uint32_t m = irq_mask_save(); /* producers: TIM2, EXTI (both under the mask) */
    uint32_t n = (head + 1) % RING;
    if (n == tail) {
        drops++;
    } else {
        ring[head] = *e;
        head = n;
    }
    irq_mask_restore(m);
}

int ev_pop(struct event *e)
{
    if (tail == head) return 0;
    *e = ring[tail];
    tail = (tail + 1) % RING;
    return 1;
}

int ev_peek(struct event *e)
{
    if (tail == head) return 0;
    *e = ring[tail];
    return 1;
}

uint32_t ev_drops(void) { return drops; }
