/* USART1 console commands (J20, 921600 8N1, lines end with CR or LF).
 * Portable parser; src/main.c applies the result.
 *
 *   HELP
 *   STATUS
 *   MODE [fs1k|hs8k|hs2x|hs3x]        set the rate mode (re-enumerates) / print it
 *   DELAY [<us>]                      added edge -> report delay, 0..100000
 *   CHEAT OFF | CHEAT [<penalty_us> [<tol_us> [<k>]]]
 *                                     cheat mode: non-periodic stimulus gets +penalty_us
 *   TX STREAM | TX EVENT              every IN gets a new report / NAK unless an edge is pending
 *   MOTION <0..127>                   stream mode: mouse X alternates +n / -n (0 = still)
 *   LOG ON | LOG OFF                  one EDGE line per stimulus edge
 *   ENUMLOG [CLEAR]                   print / clear the enumeration SETUP log
 *   ENUMCHECK                         compare it with the H743 ENUM WIN / MIN sequences
 *
 * Keywords are case-insensitive. Errors: ERR;cmd=<word>;reason=<args|unknown>. */
#pragma once
#include <stdint.h>

enum ref_cmd_kind {
    REF_CMD_NONE = 0, /* empty line */
    REF_CMD_ERR,
    REF_CMD_HELP,
    REF_CMD_STATUS,
    REF_CMD_MODE_GET,
    REF_CMD_MODE_SET,
    REF_CMD_DELAY_GET,
    REF_CMD_DELAY_SET,
    REF_CMD_CHEAT_GET,
    REF_CMD_CHEAT_SET, /* a = penalty_us (0 = off), b = tol_us (0 = keep), c = k (0 = keep) */
    REF_CMD_TX,        /* a = 1 stream, 0 event */
    REF_CMD_MOTION,
    REF_CMD_LOG,
    REF_CMD_ENUMLOG,
    REF_CMD_ENUMLOG_CLEAR,
    REF_CMD_ENUMCHECK,
};

struct ref_cmd {
    uint8_t kind;
    uint8_t mode;
    uint32_t a, b, c;
    char word[12];       /* the command word (upper case), for ERR lines */
    const char *reason;  /* REF_CMD_ERR: "args" | "unknown" */
};

void ref_cmd_parse(const char *line, struct ref_cmd *c);
