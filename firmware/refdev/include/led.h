/* Status LED D22 (PB8, high = on). Portable.
 *
 *   no loop-cable VBUS        off, 50 ms flash every 2 s (alive)
 *   VBUS, not configured      2 Hz blink (250 ms on / 250 ms off)
 *   configured                on, with (mode + 1) dark 120 ms gaps at the
 *                             start of every 3 s: 1 = fs1k, 2 = hs8k,
 *                             3 = hs2x, 4 = hs3x
 *   any state                 inverted for 30 ms after each stimulus edge */
#pragma once
#include <stdint.h>

#define REF_LED_EDGE_MS 30u

static inline uint8_t ref_led(uint8_t vbus, uint8_t configured, uint8_t mode, uint32_t t_ms, uint8_t any_edge,
                              uint32_t last_edge_ms)
{
    uint8_t on;
    if (!vbus) {
        on = (t_ms % 2000u) < 50u;
    } else if (!configured) {
        on = (t_ms % 500u) < 250u;
    } else {
        uint32_t ph = t_ms % 3000u;
        uint32_t gaps = (uint32_t)mode + 1u;
        on = 1;
        if (ph < gaps * 300u && (ph % 300u) < 120u) on = 0;
    }
    if (any_edge && (uint32_t)(t_ms - last_edge_ms) < REF_LED_EDGE_MS) on = !on;
    return on;
}
