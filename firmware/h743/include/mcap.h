/* Motion capture stream (MCAP, FW 0.11.7): every DUT HID report of the moving
 * interface with its board timestamp (TIM2, 200 MHz, the stamp the latency
 * matcher uses) and its decoded dx, dy, wheel and buttons, streamed to the
 * page for the "모션 플롯" tab (report interval, counts, path). Pure device
 * timing: the stamps are taken by the board's USB host at the IN transfer, no
 * PC or OS is involved.
 *
 * Pure C, no HAL: the host test (test/test_mcap.c) links it unchanged.
 *
 *   MCAP <ms>     arm: ms = MCAP_MIN_MS..MCAP_MAX_MS. Capture starts at the
 *                 first report with X/Y motion and follows that interface
 *                 only; every later report of it (moving or not) is one sample.
 *                 It ends <ms> after the first sample (board clock), at
 *                 MCAP_MAX_SAMPLES samples, on MCAP OFF or when the DUT goes.
 *                 Re-arming discards the previous capture.
 *                 -> MCAP;state=armed;ms=<ms>;max=<samples>;tb_hz=<hz>
 *                 ERR;cmd=MCAP;reason=args | nodut | busy (a run or POLLRATE
 *                 is active; runs and POLLRATE are refused while MCAP is busy)
 *   MCAP OFF      end early: what is buffered still goes out.
 *                 -> MCAP;state=ending | MCAP;state=idle (nothing armed)
 * Stream, while capturing and after (never waits for a busy CDC: a line goes
 * out only when the CDC is free, so the DUT report queue keeps draining):
 *   MCAP;state=capture;if=<interface number>;tb_hz=<hz>;period_ns=<report period
 *       of that interface>;hb=<transactions per service interval>   first sample taken
 *       (composite DUTs: the page judges intervals against THIS interface's
 *       period, never the first interface of STATE)
 *   MCD;s=<line sequence, 0..>;i=<index of the first sample>;n=<samples>;
 *       t=<ticks of the first sample since sample 0>;b=<base64 of n packed samples>
 *   MCAP;state=done;n=<samples>;lines=<MCD lines sent>;drop=<samples lost:
 *       buffer full>;lost=<stored samples flagged after a possible report loss
 *       (not a count of lost USB reports)>;clip=<samples with a clamped field>;
 *       if=<n>;tb_hz=<hz>;period_ns=;hb=;dur_us=<last sample - first>;
 *       why=<time|max|off|dut>
 *   lines= and n= let the host find lines it never received, the tail too.
 * Samples are held in a ring of MCAP_RING entries (about 1 s at 16 kHz) while
 * the CDC is slower; a sample that finds it full is dropped and counted
 * (drop=), and the next stored one carries MCAP_F_DROP. A line holds whole
 * samples only; it is built again from the same samples until the CDC takes
 * it (nothing is dropped between the ring and the host). A line is sent when
 * a full one is ready, MCAP_FLUSH_MS after the previous one, or while ending.
 *
 * Packed sample (bytes, before base64):
 *   flags  u8    MCAP_F_*
 *   dt     uvarint  ticks since the previous sample (0 for sample 0)
 *   dx dy  zigzag varints, only with MCAP_F_XY (absent: both 0)
 *   btn    u8    buttons 1..8 (bit n-1 = button n), only with MCAP_F_BTN: on
 *                the first sample of every line and when they change
 *   wheel  zigzag varint, only with MCAP_F_WHEEL (absent: 0)
 * uvarint = LEB128 (7 bits per byte, low first, bit 7 = more); zigzag =
 * (v << 1) ^ (v >> 31). dx/dy are clamped to int16, wheel to int8 (clip=).
 * STOP cancels a capture or its stream (nothing more is printed). */
#pragma once
#include <stdint.h>

#define MCAP_MIN_MS 100u
#define MCAP_MAX_MS 20000u      /* dt fits 32 bits at 200 MHz (21.4 s) */
#define MCAP_MAX_SAMPLES 400000u /* 20 s at 16 kHz + margin; 24 kHz ends on it */
#define MCAP_RING 16384u        /* power of two; 12 bytes each */
#define MCAP_LINE_BYTES 528u    /* packed bytes per MCD line (multiple of 3: 704 base64 chars) */
#define MCAP_SAMPLE_MAX 15u     /* flags 1 + dt 5 + dx 3 + dy 3 (int16 zigzag) + btn 1 + wheel 2 (int8) */
#define MCAP_FLUSH_MS 10u

#define MCAP_F_GAP 0x01u   /* the USB host may have lost reports right before this one */
#define MCAP_F_DROP 0x02u  /* samples were dropped (ring full) right before this one */
#define MCAP_F_BTN 0x04u
#define MCAP_F_WHEEL 0x08u
#define MCAP_F_XY 0x10u

struct mcap_sample {
    uint32_t dt; /* ticks since the previous stored sample */
    int16_t dx, dy;
    int8_t wheel;
    uint8_t buttons;
    uint8_t flags; /* MCAP_F_GAP | MCAP_F_DROP */
    uint8_t pad;
};

void mcap_command(const char *a1, const char *a2, int dut_ready, int busy); /* MCAP <ms|OFF>; busy = run / POLLRATE */
/* one decoded DUT report: ifc = index into usbh_info.ifc, ifnum = its interface number */
void mcap_report(uint8_t ifc, uint8_t ifnum, uint64_t t, int32_t dx, int32_t dy, int32_t wheel, uint32_t buttons,
                 int gap);
/* supplied by main.c (target) or the host test: report period (ns) and
 * transactions per service interval of interface ifc (usbh_info) */
void mcap_port_ifc(uint8_t ifc, uint32_t *period_ns, uint8_t *hb);
/* main loop: end on time, then at most one line when cdc_free */
void mcap_poll(uint64_t now, int cdc_free);
void mcap_dut_gone(void); /* DUT detached: end (why=dut), the buffered samples still go out */
void mcap_cancel(void);   /* STOP */
int mcap_busy(void);      /* armed, capturing or streaming */

/* packing, exposed for the host test */
int mcap_pack(const struct mcap_sample *s, int with_btn, uint8_t *out); /* bytes written (<= MCAP_SAMPLE_MAX) */
int mcap_base64(const uint8_t *in, int n, char *out);                   /* chars written, NUL-terminated */
