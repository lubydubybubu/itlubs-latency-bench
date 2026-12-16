/* Main-loop hand-off of queued input to ctl.c. Pure C, no HAL: the host
 * test (test/test_ctl.c) links this file unchanged.
 *
 * Edges (events.c ring, filled by TIM2/EXTI) and DUT reports (usbh.c ring,
 * filled by the OTG_HS ISR) arrive in two queues. loop_inputs() hands every
 * item stamped at or before `now` to ctl.c, merged in timestamp order, and
 * only then runs the run timing for `now` (ctl_poll: window timeouts, the
 * next actuator edge). So a window never times out while an edge or a report
 * from inside it is still queued: a match that was already captured is never
 * reported as a timeout, however many items piled up. Items stamped after
 * `now` stay queued for the next pass (the loop terminates even while
 * producers keep pushing). */
#pragma once
#include <stdint.h>

#include "events.h"

struct loop_src {
    int (*ev_peek)(struct event *e);         /* oldest edge, 0 if none */
    int (*ev_pop)(struct event *e);
    void (*on_event)(const struct event *e); /* ctl_event (+ print) */
    int (*rpt_peek_t)(uint64_t *t);          /* timestamp of the oldest report, 0 if none */
    void (*rpt_take)(void);                  /* pop the oldest report, decode, ctl_report */
};

void loop_inputs(const struct loop_src *s, uint64_t now);
