/* Main-loop hand-off of queued input to ctl.c. No HAL: see loop.h. */
#include "loop.h"

#include "ctl.h"

void loop_inputs(const struct loop_src *s, uint64_t now)
{
    /* everything stamped at or before now, oldest first (no item cap: a
     * capped drain would leave a queued match behind the timeout below) */
    for (;;) {
        struct event e;
        uint64_t tr;
        int he = s->ev_peek(&e) && e.t <= now;
        int hr = s->rpt_peek_t && s->rpt_peek_t(&tr) && tr <= now;
        if (!he && !hr) break;
        if (he && (!hr || e.t <= tr)) {
            s->ev_pop(&e);
            s->on_event(&e);
        } else {
            s->rpt_take();
        }
    }
    ctl_poll(now); /* timeouts only after the queues are drained up to now */
}
