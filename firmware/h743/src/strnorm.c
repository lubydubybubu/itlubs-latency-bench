/* String descriptor normalization: see strnorm.h. No HAL. */
#include "strnorm.h"

#include <string.h>

static int is_ctl(uint16_t u) { return u < 0x20u || (u >= 0x7Fu && u < 0xA0u); }

static int is_ws(uint16_t u)
{
    return u == 0x20u || u == 0xA0u || u == 0x1680u || (u >= 0x2000u && u <= 0x200Au) || u == 0x2028u ||
           u == 0x2029u || u == 0x202Fu || u == 0x205Fu || u == 0x3000u || u == 0xFEFFu;
}

unsigned strnorm(const uint8_t *le, unsigned nbytes, uint16_t *out, unsigned max)
{
    unsigned n = 0;
    int pending = 0; /* whitespace seen after the last kept character */
    for (unsigned i = 0; i + 1 < nbytes; i += 2) {
        uint16_t u = (uint16_t)(le[i] | le[i + 1] << 8);
        if (is_ctl(u)) continue;
        if (is_ws(u)) {
            pending = n > 0; /* leading whitespace is dropped */
            continue;
        }
        if (pending && n < max) out[n++] = 0x20u;
        pending = 0;
        if (n < max) out[n++] = u;
    }
    return n; /* trailing whitespace never written */
}

void strnorm_fold(uint16_t *s, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        if (s[i] >= 'A' && s[i] <= 'Z') s[i] = (uint16_t)(s[i] + 32u);
}

int strnorm_product_is_serial(const uint16_t *prod, unsigned pn, const uint16_t *ser, unsigned sn)
{
    if (!sn) return 0; /* an empty serial (after the rule) hides nothing */
    if (pn == sn && !memcmp(prod, ser, pn * sizeof *prod)) return 1;
    if (sn < STRNORM_MIN_SERIAL || sn > pn) return 0;
    for (unsigned i = 0; i + sn <= pn; i++)
        if (!memcmp(prod + i, ser, sn * sizeof *prod)) return 1;
    return 0;
}
