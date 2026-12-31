/* String descriptor normalization (0.11.11; pure C, host-tested in test_strnorm).
 *
 * One rule, the same as web/benchmark/lib/devinfo.js (normText / productIsSerial), checked by both
 * against the shared table firmware/h743/test/vectors/dut-strings.tsv:
 *   1. decode the UTF-16LE payload (code units; a trailing odd byte is ignored)
 *   2. drop control characters and NUL: U+0000..U+001F, U+007F..U+009F
 *   3. drop whitespace at both ends
 *   4. collapse every run of whitespace inside to one U+0020
 *   5. compare with ASCII case folded (A-Z = a-z; other characters as they are)
 * Whitespace: U+0020, U+00A0, U+1680, U+2000..U+200A, U+2028, U+2029, U+202F, U+205F, U+3000, U+FEFF.
 *
 * The product string is withheld (DUTDESC product=none) when, after this rule, it equals the serial
 * number string, or contains it and the serial has at least STRNORM_MIN_SERIAL code units (a serial
 * that is empty after the rule hides nothing). usbh.c
 * decides it at enumeration, while it still holds the serial (folded, in a scratch buffer wiped right
 * after the string requests); the serial itself is never kept in usbh_desc. */
#pragma once
#include <stdint.h>

#define STRNORM_MAX 63u       /* code units (USBH_STR_KEEP / 2) */
#define STRNORM_MIN_SERIAL 4u /* a serial this long or longer also hides a product that contains it */

/* steps 1-4: the normalized text of a UTF-16LE payload into out (at most max units); returns its length */
unsigned strnorm(const uint8_t *le, unsigned nbytes, uint16_t *out, unsigned max);
/* step 5 in place */
void strnorm_fold(uint16_t *s, unsigned n);
/* the rule on two normalized, folded strings: 1 = the product repeats the serial (withhold it) */
int strnorm_product_is_serial(const uint16_t *prod, unsigned pn, const uint16_t *ser, unsigned sn);
