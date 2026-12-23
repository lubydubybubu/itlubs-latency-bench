#include "cmd.h"

#include <string.h>

#include "cheat.h"
#include "refdev.h"

static const char *const mode_names[REF_MODE_COUNT] = {"fs1k", "hs8k", "hs2x", "hs3x"};

const char *ref_mode_name(uint8_t mode) { return mode < REF_MODE_COUNT ? mode_names[mode] : "?"; }

static char lower(char ch) { return ch >= 'A' && ch <= 'Z' ? (char)(ch - 'A' + 'a') : ch; }

static int ieq(const char *a, const char *b)
{
    while (*a && *b)
        if (lower(*a++) != lower(*b++)) return 0;
    return *a == *b;
}

int ref_mode_parse(const char *s)
{
    for (int m = 0; m < REF_MODE_COUNT; m++)
        if (ieq(s, mode_names[m])) return m;
    if (s[0] >= '0' && s[0] < '0' + REF_MODE_COUNT && s[1] == 0) return s[0] - '0';
    return -1;
}

/* decimal u32, whole token; 0 = bad */
static int parse_u32(const char *s, uint32_t *out)
{
    uint64_t v = 0;
    if (!*s) return 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return 0;
        v = v * 10u + (uint64_t)(*s - '0');
        if (v > 0xFFFFFFFFull) return 0;
    }
    *out = (uint32_t)v;
    return 1;
}

#define MAXTOK 5
#define TOKLEN 16

void ref_cmd_parse(const char *line, struct ref_cmd *c)
{
    char tok[MAXTOK][TOKLEN];
    int nt = 0;
    memset(c, 0, sizeof *c);
    for (const char *p = line; *p;) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;
        if (nt == MAXTOK) { /* too many words */
            nt++;
            break;
        }
        int k = 0;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
            if (k < TOKLEN - 1) tok[nt][k++] = *p;
            else k = TOKLEN; /* too long: mark */
            p++;
        }
        if (k >= TOKLEN) k = TOKLEN - 1, tok[nt][0] = '\x01'; /* never matches */
        tok[nt][k] = 0;
        nt++;
    }
    if (nt == 0) {
        c->kind = REF_CMD_NONE;
        return;
    }
    for (int i = 0; i < (int)sizeof c->word - 1 && tok[0][i]; i++)
        c->word[i] = (char)(tok[0][i] >= 'a' && tok[0][i] <= 'z' ? tok[0][i] - 'a' + 'A' : tok[0][i]);
    c->kind = REF_CMD_ERR;
    c->reason = "args";
    const char *w = tok[0];
    if (nt > MAXTOK) return;

    if (ieq(w, "HELP") || ieq(w, "?")) {
        if (nt == 1) c->kind = REF_CMD_HELP;
    } else if (ieq(w, "STATUS")) {
        if (nt == 1) c->kind = REF_CMD_STATUS;
    } else if (ieq(w, "MODE")) {
        if (nt == 1) {
            c->kind = REF_CMD_MODE_GET;
        } else if (nt == 2) {
            int m = ref_mode_parse(tok[1]);
            if (m >= 0) c->kind = REF_CMD_MODE_SET, c->mode = (uint8_t)m;
        }
    } else if (ieq(w, "DELAY")) {
        if (nt == 1) c->kind = REF_CMD_DELAY_GET;
        else if (nt == 2 && parse_u32(tok[1], &c->a) && c->a <= REF_DELAY_MAX_US) c->kind = REF_CMD_DELAY_SET;
    } else if (ieq(w, "CHEAT")) {
        if (nt == 1) {
            c->kind = REF_CMD_CHEAT_GET;
        } else if (nt == 2 && ieq(tok[1], "OFF")) {
            c->kind = REF_CMD_CHEAT_SET;
        } else if (parse_u32(tok[1], &c->a) && c->a >= 1 && c->a <= REF_CHEAT_MAX_US &&
                   (nt < 3 || (parse_u32(tok[2], &c->b) && c->b >= 1 && c->b <= 1000000u)) &&
                   (nt < 4 || (parse_u32(tok[3], &c->c) && c->c >= 2 && c->c <= REF_CHEAT_KMAX)) && nt <= 4) {
            c->kind = REF_CMD_CHEAT_SET;
        }
    } else if (ieq(w, "TX")) {
        if (nt == 2 && ieq(tok[1], "STREAM")) c->kind = REF_CMD_TX, c->a = 1;
        else if (nt == 2 && ieq(tok[1], "EVENT")) c->kind = REF_CMD_TX, c->a = 0;
    } else if (ieq(w, "MOTION")) {
        if (nt == 2 && parse_u32(tok[1], &c->a) && c->a <= 127) c->kind = REF_CMD_MOTION;
    } else if (ieq(w, "LOG")) {
        if (nt == 2 && ieq(tok[1], "ON")) c->kind = REF_CMD_LOG, c->a = 1;
        else if (nt == 2 && ieq(tok[1], "OFF")) c->kind = REF_CMD_LOG, c->a = 0;
    } else if (ieq(w, "ENUMLOG")) {
        if (nt == 1) c->kind = REF_CMD_ENUMLOG;
        else if (nt == 2 && ieq(tok[1], "CLEAR")) c->kind = REF_CMD_ENUMLOG_CLEAR;
    } else if (ieq(w, "ENUMCHECK")) {
        if (nt == 1) c->kind = REF_CMD_ENUMCHECK;
    } else {
        c->reason = "unknown";
    }
    if (c->kind != REF_CMD_ERR) c->reason = 0;
}
