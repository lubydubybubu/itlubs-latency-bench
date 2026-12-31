/* Host test for the DUT string rule (src/strnorm.c, linked unchanged) against the table shared with
 * the page: vectors/dut-strings.tsv (web/benchmark/test/devinfo.test.mjs reads the same file).
 * Build and run: make -C firmware/h743/test */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "strnorm.h"

static int fails;

static unsigned unhex(const char *h, uint8_t *out, unsigned max)
{
    unsigned n = 0;
    if (!strcmp(h, "empty")) return 0;
    for (; h[0] && h[1] && n < max; h += 2) {
        unsigned b;
        if (sscanf(h, "%2x", &b) != 1) break;
        out[n++] = (uint8_t)b;
    }
    return n;
}

int main(void)
{
    FILE *f = fopen("vectors/dut-strings.tsv", "r");
    if (!f) {
        fprintf(stderr, "test_strnorm: vectors/dut-strings.tsv not found (run from firmware/h743/test)\n");
        return 1;
    }
    char line[1024];
    int rows = 0;
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#' || line[0] == '\n') continue;
        char *name = strtok(line, "\t"), *ph = strtok(NULL, "\t"), *sh = strtok(NULL, "\t"), *wh = strtok(NULL, "\t"),
             *shown = strtok(NULL, "\t");
        if (!name || !ph || !sh || !wh || !shown) {
            fprintf(stderr, "FAIL bad row %d\n", rows + 1);
            return 1;
        }
        uint8_t pb[256], sb[256], eb[256];
        unsigned pl = unhex(ph, pb, sizeof pb), sl = strcmp(sh, "none") ? unhex(sh, sb, sizeof sb) : 0;
        int has_serial = strcmp(sh, "none") != 0, want = atoi(wh);
        uint16_t p[STRNORM_MAX], s[STRNORM_MAX];
        unsigned pn = strnorm(pb, pl, p, STRNORM_MAX);
        /* the shown text (steps 1-4), when the product is not withheld */
        if (strcmp(shown, "-")) {
            unsigned el = unhex(shown, eb, sizeof eb);
            int ok = el == 2 * pn;
            for (unsigned i = 0; ok && i < pn; i++) ok = eb[2 * i] == (p[i] & 255u) && eb[2 * i + 1] == (p[i] >> 8);
            if (!ok) fprintf(stderr, "FAIL %s: normalized text differs (%u units)\n", name, pn), fails++;
        }
        strnorm_fold(p, pn);
        int got = 0;
        if (has_serial) {
            unsigned sn = strnorm(sb, sl, s, STRNORM_MAX);
            strnorm_fold(s, sn);
            got = strnorm_product_is_serial(p, pn, s, sn);
        }
        if (got != want) fprintf(stderr, "FAIL %s: withheld %d, want %d\n", name, got, want), fails++;
        rows++;
    }
    fclose(f);
    if (rows < 15) fprintf(stderr, "FAIL only %d rows\n", rows), fails++;
    /* output bound: a long run never writes past max */
    {
        uint8_t in[200];
        uint16_t out[8] = {0};
        for (int i = 0; i < 100; i++) in[2 * i] = (uint8_t)('a' + i % 3), in[2 * i + 1] = 0;
        if (strnorm(in, sizeof in, out, 4) != 4) fprintf(stderr, "FAIL bound\n"), fails++;
        if (out[4] != 0) fprintf(stderr, "FAIL wrote past max\n"), fails++;
    }
    if (fails) return 1;
    printf("test_strnorm: %d shared vectors ok\n", rows);
    return 0;
}
