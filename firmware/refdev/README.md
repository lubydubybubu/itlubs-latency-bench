# Reference device firmware (CH32V305RBT6, U27) — 0.1.0

The v1.0 board carries a second, independent MCU (U27, WCH CH32V305RBT6, QingKe V4F RISC-V,
144 MHz) that is a USB HID device of **known latency**. It validates the measurement chain end
to end (closer → switch node → device → USB → the H743 DUT host → web page) before and after
real mice and keyboards are measured. Hardware: `hardware/README.md` section 2.9 and
`hardware/kicad/refdev.kicad_sch`.

**Status: builds in CI and passes the host tests; not yet run on a board.** Everything that only
the board can show is listed in [Bring-up and validation](#bring-up-and-validation) and in
`hardware/README.md` 2.9.5.

**Validation scope: `fs1k` and `hs8k` only.** `hs2x` and `hs3x` are **experimental**: they
enumerate with legal high-bandwidth descriptors, but no result from them is a validation claim
until a bus trace shows what both controllers actually do (below).

## Contents

```
Makefile               cross build -> build/refdev.elf / .bin / .hex / .map
tools/get-toolchain.sh pinned xPack riscv-none-elf-gcc 14.2.0-3 (SHA-256 checked), prints its bin dir
include/, src/         portable logic (no hardware access): descriptors, reports and vendor field,
                       stimulus -> report engine, cheat detector, SETUP log and ENUM check,
                       EP0 request handler, console parser. The host tests link these unchanged.
hw/                    CH32V305 glue: clocks (system.c), TIM1 capture/compare (stim.c),
                       USBHS device (usbd.c), USART1 console (uart.c), main loop (main.c)
chip/                  this project's own CH32V305 register header, start-up code and linker
                       script (GPL-3.0-only; provenance in chip/README.md). No vendored WCH code.
test/                  host tests (make -C firmware/refdev/test), ASan + UBSan
```

## Build

```sh
export PATH="$(firmware/refdev/tools/get-toolchain.sh):$PATH"   # once per shell; cached in ~/.cache/xpack-riscv
make -C firmware/refdev                                          # build/refdev.bin, .hex, .elf
make -C firmware/refdev/test                                     # host tests (gcc, no toolchain needed)
```

Any `riscv-none-elf-` (xPack) or WCH MounRiver GCC works: `make CROSS=<prefix>`. The firmware
uses no floating point and is built `rv32imac` / `ilp32`. CI runs both (`refdev`,
`refdev-host-test` in `.github/workflows/ci.yml`) on GitHub-hosted runners; a local build uses
the same script.

## Flashing

**WCH-LinkE over SDI (J20, preferred).** J20 is in WCH-LinkE pin order: 1 3V3 (reference only:
power the board from CONTROL and leave the probe's 3.3 V output unconnected), 2 GND, 3 SWDIO,
4 SWCLK, 5 TX, 6 RX. The LinkE must be in RISC-V mode (blue LED off; `wlink mode-switch --rv`
switches an ARM-mode probe).

```sh
wlink status                                   # ch32-rs/wlink: should report CH32V30x
wlink flash firmware/refdev/build/refdev.bin   # programs at 0x08000000 and resets
```

Alternatives: WCH's OpenOCD from MounRiver (`openocd -f wch-riscv.cfg -c "init; halt; program
firmware/refdev/build/refdev.elf verify; reset; exit"`) or WCH-LinkUtility (Windows,
`refdev.hex`). NRST is not on J20; SDI does not need it.

**UART ISP via BOOT0 (fallback, no LinkE).** Fit **JP7** (BOOT0 high; BOOT1 is held low by R87,
so this always selects the system bootloader), then power-cycle the board (U27 has no reset
button). Connect a 3.3 V USB-serial adapter to J20: adapter RX ← pin 5 (TX, PA9), adapter TX →
pin 6 (RX, PA10), GND ← pin 2. Load `refdev.bin` with WCH's ISP tool (WCHISPTool on Windows, or
`wchisp` with its serial transport; check the exact flags with `wchisp --help`, they changed
between versions). **Remove JP7** and power-cycle again to run the firmware.

After reset the console (J20 pins 5/6, **921600 8N1**) prints
`REF;boot=1;fw=0.1.0;mode=hs8k;clock=hse144;baud=921600;serial=…`. `clock=hsi8-FAIL` means the
24 MHz crystal did not start (USB and all timing are then invalid); the chip then runs from HSI
8 MHz, where 921600 cannot be made (−3.5 %), so the console falls back to **115200 8N1**
(`baud=115200`): if nothing readable arrives at 921600, try 115200. The baud register is
`BRR = round(PCLK2 / baud)` (it already holds 16 × USARTDIV): 156 = 923077 baud (+0.16 %) at
144 MHz, 69 = 115942 baud at 8 MHz (`include/uartcfg.h`, host test `test_cmd`).

## What it does

### Enumeration

One configuration, two HID **boot** interfaces, one interrupt IN endpoint each, no OUT
endpoints. VID/PID 0x1209/0x0001 (the pid.codes test PID: bench use only), bcdUSB 2.00 (so no BOS
request), bcdDevice 0x0010, strings: manufacturer, product, serial (16 hex digits of the chip
UID). String 0xEE (MS OS) and BOS are STALLed like most mice.

**Speeds.** The `hs*` modes are dual-speed devices: at high speed they serve the device
qualifier (one other-speed configuration) and `GET_DESCRIPTOR(Other_Speed_Configuration)`
(type 7) with the full-speed configuration; behind a full-speed hub they enumerate with that
plain full-speed personality (32-byte endpoints, 30-byte mouse report and its report
descriptor, no multiplier bits) and serve the high-speed configuration as type 7. Configuration,
report descriptor, `GET_REPORT` length, endpoint `MAX_LEN` and the engine's report length all
follow the negotiated speed, so a high-bandwidth multiplier or a > 64-byte interrupt packet
never appears at full speed. `fs1k` forces the controller to full speed and is a full-speed-only
device: qualifier and type 7 are STALLed (USB 2.0 9.6.2).

**HID class requests.** `SET_PROTOCOL` takes effect before its status stage: a report already
armed in the old format is rebuilt in the new one (same `seq`, same edge, same state) and
stamped again; if the host took the old report before the request, its completion builds the
next one in the new format. No edge is lost either way (`rebuilt0/1` in `REFSTAT`).
`SET_IDLE` (report ID 0 only; others STALL) sets the idle duration in 4 ms units: in
`TX EVENT` a nonzero duration makes the interface send its unchanged report (no `NEW_EDGE`, no
motion) once the duration has passed since the last completed report — immediately if a new,
shorter duration has already passed (HID 1.11 7.2.4); an edge replaces a waiting idle report.
`TX STREAM` reports on every IN anyway. Both interfaces start at idle 0 (indefinite) after
configuration; Windows and Linux set 0 explicitly, the HID spec's suggested 500 ms keyboard
default is not applied (it would put idle reports into latency runs). `GET_IDLE` /
`GET_PROTOCOL` return the stored values.

| | IF0 mouse, EP 0x81 | IF1 keyboard, EP 0x82 |
|---|---|---|
| Report (report protocol) | buttons 8 bits, X int16, Y int16, wheel int8, vendor field 24 bytes = **30 bytes** | modifier, reserved, 6 key array (boot layout first), vendor field = **32 bytes**; LED output report (Num/Caps/Scroll/Compose/Kana + 3 pad) |
| Boot protocol | 3 bytes (buttons, X8, Y8) | 8 bytes |
| Stimulus press / release | button 1 down / up | key `A` (0x04) down / up |

The vendor field is described as usage page 0xFF00 so hosts ignore it; the H743's own HID parser
(`firmware/h743/src/hidparse.c`) skips it, counts it in the report length and decodes the
buttons, X/Y and keys (host test `test_desc`, all modes).

### Rate modes

| Mode | Speed | Endpoint (mouse) | bInterval | Status |
|---|---|---|---|---|
| `fs1k` | full speed | 32 bytes | 1 (1 ms) | validation |
| `hs8k` | high speed | 32 bytes | 1 (125 µs) | validation, **power-on default** |
| `hs2x` | high speed | wMaxPacketSize 516 \| (1 << 11): 2 transactions / µframe | 1 | **experimental** |
| `hs3x` | high speed | wMaxPacketSize 684 \| (2 << 11): 3 transactions / µframe | 1 | **experimental** |

Behind a full-speed hub every `hs*` mode runs as `fs1k` would (32 bytes, 1 ms), see **Speeds**.

- The keyboard endpoint stays at 32 bytes and one transaction in every HS mode.
- High-bandwidth sizes are legal only with bits 10..0 = 513–1024 (2 transactions) or 683–1024
  (3) (USB 2.0 5.9.1, table 9-14); 516 and 684 are the smallest 4-byte multiples. The mouse
  report is padded with constant bytes (described as Input Constant) to the full packet, because
  a short packet ends that microframe's service.
- **What to expect from hs2x / hs3x.** The CH32 USBHS controller runs with `USBHS_UC_INT_BUSY`
  (auto-NAK while an interrupt flag is pending), single buffer per endpoint, as in WCH's
  examples; WCH's own double-buffer example also keeps INT_BUSY, so the CPU is always in the
  path between two transactions. The second/third IN of a microframe almost certainly arrives
  before the completion interrupt has re-armed the endpoint and gets a NAK. Expect ~8 kHz of
  updates in these modes. That is still useful: it checks that the H743 counts updates by `seq`
  and not by transactions. Only a bus trace can say more (procedure step 7).
- **Mode selection, RAM only** (nothing is written to flash; power-on is always `hs8k`):
  console `MODE fs1k|hs8k|hs2x|hs3x`, or vendor request `bmRequestType 0x40, bRequest 0x01,
  wValue = 0..3` (fs1k, hs8k, hs2x, hs3x). Either one drops the D+ pull-up for 100 ms (the H743
  sees a detach), re-initialises the controller at the new speed and reconnects. The vendor
  request takes effect after its status stage.
- The D+ pull-up is on only while `REF_VBUS_DET` (PB12) is high, i.e. the loop cable J19 → J6 is
  plugged and the H743 powers the port (debounced 20 ms).

### Stimulus → report (latency truth)

`REF_STIM` (PA8, TIM1_CH1, idles high, low = pressed) is captured on **both edges** in hardware
by TIM1 running free at 144 MHz (6.94 ns), extended to 64 bits in software. The capture ISR
resolves the 16-bit capture against a consistent "now" (`tclock_back`: the latest time ≤ now
with the captured low 16 bits), so there is no overflow race as long as the ISR runs within one
timer period (455 µs; later is flagged `REF_VF_LATE`). The input filter (N = 8 at 144 MHz)
rejects glitches shorter than 56 ns and adds a constant 8 ticks to every stamp.

On each edge the device:

1. counts it (`edge_seq`; a missed opposite edge — two presses in a row — counts the invisible
   edge too and sets `REF_VF_LATE`, so the host sees a jump);
2. decides the release time = edge + added delay (`DELAY`, 0–100000 µs) + cheat penalty (below);
   0 µs releases in the capture ISR itself, longer delays use TIM1_CH2 compare (busy-waits the
   last 2 µs for an exact release);
3. builds the next report of each interface (button 1 / key `A` down or up) and hands it to the
   controller (**arm**, see **Timing fields**); `REF_MARK` (PB9, TP4) toggles right after the
   ACK response of a mouse edge report is written;
4. on the transfer-complete interrupt of that report (the host's IN was acknowledged) stores
   edge → completion ISR; the next report carries it.

Edges are never merged: an armed edge report is never replaced, later edges wait for its
completion (queue of 16; overflow is counted and visible as an `edge_seq` jump).

**Transmit modes** (`TX`):

- `TX EVENT` (**default**): the endpoint NAKs until an edge is released, like a real mouse
  with nothing to report. The armed buffer is never rewritten, so there is no race with the
  controller at all. Use it for latency.
- `TX STREAM`: every IN gets a new report (`seq` + 1), so the report rate equals the polling
  rate. Switching from `TX EVENT` (console or `MOTION`) primes idle, configured, unhalted
  endpoints at once, so streaming starts without an edge or a re-enumeration; `MOTION <n>` makes the mouse X alternate +n / −n (net zero) so the H743's `POLLRATE`
  (which starts at the first motion report) and the page's 실 폴링레이트 see a moving device.
  When an edge arrives while a stale stream report is armed, the firmware NAKs the endpoint,
  checks that the SIE is idle and no completion of this endpoint is pending, then rewrites the
  buffer; if the host already took the buffer, the completion interrupt arms the edge report
  instead (`kick_busy` in `STATUS`). This relies on `MIS_ST.SIE_FREE` meaning "no packet in
  progress". It is an instantaneous busy bit, not a latch: the check is a snapshot taken after
  the NAK is written, so the replacement must be verified under traffic on the board (bus
  analyzer: no corrupted or repeated packet, every `edge_seq` once; procedure steps 4–5).
- **Timer extension limits.** The 16-bit TIM1 is extended by its update interrupt. A capture
  is resolved correctly while its ISR runs within one wrap (455 µs); `tclock_extend` needs a
  pending overflow to be serviced within half a wrap (~228 µs) of the counter read, and two or
  more unserviced wraps cannot be recovered. All ISRs are short and share one priority, so this
  only fails if interrupts stay disabled for > 228 µs (late captures are flagged
  `REF_VF_LATE`).

### Vendor field (24 bytes, little endian, at byte 6 of the mouse / byte 8 of the keyboard report)

| Off | Size | Field | Meaning |
|---|---|---|---|
| 0 | 2 | `seq` | report counter of this interface (+1 per report handed to the controller; modulo 2^16) |
| 2 | 2 | `edge_seq` | number of the latest edge this interface has reported (from 1 at power-on, modulo 2^16: 0 follows 65535; a jump > 1 between edge reports = missed or merged edge) |
| 4 | 1 | `flags` | bits 1..0 mode, 2 high speed, 3 **NEW_EDGE** (this report carries a new edge), 4 PRESSED, 5 CHEAT (fast path taken), 6 LATE (late capture / lost edge), 7 EXPERIMENTAL |
| 5 | 1 | `layout` | 1 |
| 6 | 2 | `delay_us` | delay applied to the carried edge (added delay + cheat penalty), else 0 |
| 8 | 4 | `t_edge_us` | device µs clock: captured time of the latest edge reported (0 only before the first edge) |
| 12 | 4 | `t_arm_us` | device µs clock: hand-off of this report (below) |
| 16 | 4 | `edge_to_arm_ticks` | TIM1 ticks (144 MHz) edge → hand-off, 0 without a new edge |
| 20 | 4 | `prev_edge_to_ack_ticks` | previous edge report of this interface: ticks edge → its completion ISR observed the transfer |

Boot-protocol reports (3 / 8 bytes) carry no vendor field.

**Timing fields — what they include and exclude.**

- **Arm (hand-off).** The report is built completely (event lookup, state, vendor field, motion),
  `TX_LEN` is written, then the arm time is read from TIM1 and `t_arm_us` /
  `edge_to_arm_ticks` are patched into the buffer, then the endpoint's ACK response is written.
  The true hand-off lies within `arm_slack_max_ticks` (`REFSTAT`: worst case measured on every
  arm, arm time → ACK written) after the stamp. TP4 toggles right after that ACK write for
  mouse edge reports, so scope PA8 → TP4 minus `edge_to_arm` bounds the rest (capture filter
  8 ticks + toggle store).
- `edge_to_arm` **includes** the capture → ISR latency, `delay_us` (added delay + cheat
  penalty), the release timer, waiting for a previous edge report of the same interface to
  complete (edges are never merged), the stream-replacement path (`kick`) and the report
  construction.
- `edge_to_arm` **excludes** the INT_BUSY hold-off and everything on the host side. With
  `USBHS_UC_INT_BUSY` the controller NAKs every token while `UIF_TRANSFER` is pending, so a
  report armed inside the completion ISR — or while another endpoint's completion waits for its
  ISR — is not eligible until that flag is cleared at the end of the USB ISR (`arm_held` in
  `REFSTAT` counts such edge arms). Arm is therefore **not** "first eligible IN", and nothing
  in the vendor field says when the host's next IN came: that wait (0 to one polling interval,
  plus any NAKed INs inside the hold-off) is only visible on a bus trace or as the difference
  edge → completion − edge → arm.
- **Completion** (`prev_edge_to_ack`, `ack*_us` in `EDGE`) is the time the completion ISR
  observed the transfer (read at ISR entry), i.e. after the host's handshake plus the interrupt
  entry latency (sub-µs); it is not a bus time stamp.

**Host-side parsing notes.** The device µs clock is TIM1 ticks / 144 and wraps after 2^32 µs
(71.6 min); the H743 board clock (TIM2) and this one are independent, so the host uses
differences only (`edge_to_arm`, edge → completion) and the counters. `seq` and `edge_seq` are
16-bit and wrap (65535 → 0): compute gaps as `(uint16_t)(new − old)`; edge numbers are
compared only between `NEW_EDGE` reports of the same interface. `edge_seq` 0 is a real edge
after a wrap (edge 65536, 131072, …): "no edge yet" is "no `NEW_EDGE` report seen on this
interface since it was configured", not `edge_seq == 0` (`t_edge_us` is valid for every edge,
including those numbered 0). A configuration (SET_CONFIGURATION, bus reset, mode change) does
not reset `seq` / `edge_seq`.

### Cheat mode (for the 치팅 검사 end-to-end test)

`CHEAT <penalty_us> [<tol_us> [<k>]]` (or vendor request 0x05, `wValue` = penalty µs, `wIndex` =
tolerance µs): a deliberately dishonest device. It watches press-to-press intervals; when the
last `k` (default 4) all lie within `tol_us` (default 1500 µs, which covers the 0–999 µs phase
of `STIM AB`'s A block) the stimulus is "periodic" and the device answers with the configured
delay only; otherwise (random, `STIM RAND` / the B block) it adds `penalty_us`. A release uses
its press's decision. Reports that took the fast path carry `REF_VF_CHEAT`. A correct page
verdict is "패턴 감지 의심" (A faster by ≈ penalty) with cheat mode on and "차이 없음" with it off.
`CHEAT OFF` disables it (default off).

### Enumeration log

Every SETUP packet (8 bytes, µs time stamp, bus speed), bus reset, connect (pull-up on) and
suspend goes into a log that keeps the **first 64 entries** since it was cleared (VBUS rising
edge = new session, `ENUMLOG CLEAR`, vendor request 0x03). Output:

- console `ENUMLOG`: `ENUM;i=;t_us=;dt_us=;kind=setup|reset|connect|suspend;speed=;pkt=80 06 00 01 00 00 40 00;req=GET_DESCRIPTOR(Device) len=64` per entry, then `ENUMLOG;end`;
- console `ENUMCHECK`: compares the session after the last connect with the request sequence
  that the H743's `ENUM WIN` and `ENUM MIN` profiles must produce for this device
  (`firmware/h743/ENUMERATION.md`: WIN = device 64, [second reset at FS only], SET_ADDRESS,
  device 18, configuration 255, [string 0xEE first time only], serial 0x0409/0xFF, string 0,
  product, SET_CONFIGURATION, per interface SET_IDLE, report descriptor wDescriptorLength + 0x40,
  keyboard SET_REPORT(Output 1 byte); MIN = device 8, …, SET_PROTOCOL(report), exact lengths) →
  `ENUMCHECK;profile=win|min|none;complete=;ee=;matched=;expected=;first_diff=;resets=;resets_mid=;resets_ok=;speed=;gap_min_us=;gap_max_us=`,
  plus `ENUMDIFF;i=;got=…;want=…` at the first mismatch. WIN must also show
  `gap_min_us` ≥ 1000 (requests 1–3 ms apart);
- vendor request `0xC0, bRequest 0x02, wValue = first entry`: 16 bytes per entry
  (`t_us` u32, kind u8, speed u8, total entries u8, dropped u8, the 8 SETUP bytes).

### Console (USART1, J20, 921600 8N1 — 115200 on the HSI fallback; lines end with CR or LF)

| Command | Output |
|---|---|
| `STATUS` | `REF;fw=;mode=;exp=;speed=hs\|fs\|-;vbus=;configured=;tx=;motion=;delay_us=;cheat_us=;cheat_tol_us=;cheat_k=` and `REFSTAT;edges=;edge_seq=;level=;glitches=;late=;overflow=;seq0=;seq1=;edge_rep0=;edge_rep1=;replaced0=;replaced1=;kick_busy=;lost0=;lost1=;resets=;suspends=;leds=;uart_drop=;uart_ovr=;arm_slack_max_ticks=;arm_held=;rebuilt0=;rebuilt1=;idle_rep0=;idle_rep1=` |
| `MODE [fs1k\|hs8k\|hs2x\|hs3x]` | `MODE;mode=;exp=[;reconnect=1]` |
| `DELAY [<us>]` | `DELAY;us=` (0–100000) |
| `CHEAT OFF \| CHEAT [<penalty_us> [<tol_us> [<k>]]]` | `CHEAT;penalty_us=;tol_us=;k=;periodic=` |
| `TX STREAM \| TX EVENT`, `MOTION <0..127>` | `TX;mode=`, `MOTION;n=` |
| `LOG ON \| LOG OFF` | per-edge lines on/off (default on) |
| `ENUMLOG [CLEAR]`, `ENUMCHECK` | above |
| (each edge) | `EDGE;n=;lvl=press\|release;t_us=;delay_us=;arm0_us=;ack0_us=;arm1_us=;ack1_us=;flags=` (µs after the edge, 3 decimals; 0 = mouse, 1 = keyboard; `-` if not within 200 ms) |
| (unsolicited) | `REF;boot=1;…`, `VBUS;on=`, `MODE;…;by=usb`, `ERR;cmd=;reason=args\|unknown\|long` |

Other vendor requests: 0x04 SET_DELAY (µs = `wValue | wIndex << 16`), 0x06 GET_STATUS (32 bytes:
layout, mode, hs, configured, edge_seq, edges, glitches, delay, cheat penalty, seq0, seq1,
overflow, stream, motion, level, cheat decision). OUT vendor requests have no data stage.

### LED (D22)

| State | Pattern |
|---|---|
| no loop-cable VBUS | off, 50 ms flash every 2 s |
| VBUS, not configured | 2 Hz blink |
| configured | on, with (mode + 1) short dark gaps every 3 s: 1 = fs1k, 2 = hs8k, 3 = hs2x, 4 = hs3x |
| each stimulus edge | inverted for 30 ms |

## Pin map (U27, LQFP-64M)

| Pin | Port | Net | Use |
|---|---|---|---|
| 5 / 6 | OSC_IN / OSC_OUT | REF_XI / REF_XO | HSE 24 MHz crystal Y3 (18 pF loads) |
| 7 | NRST | REF_NRST | 100 nF, internal pull-up; J20 has no reset pin (SDI does not need it) |
| 60 | BOOT0 | REF_BOOT0 | 10k pull-down; **JP7** shunt = BOOT0 high (system bootloader) |
| 28 | PB2 / BOOT1 | REF_BOOT1 | 10k pull-down R87: BOOT1 low, so JP7 always selects the system bootloader (not SRAM). Left an input |
| 58 / 59 | PB6 / PB7 | REF_DM / REF_DP | USBHS D− / D+ (internal 480 Mbit/s PHY), ESD U28, J19 |
| 41 | PA8 | REF_STIM | **TIM1_CH1 input capture** (stimulus edge), idles high |
| 33 | PB12 | REF_VBUS_DET | loop-cable VBUS present (47k/68k divider: 5.0 V → 2.95 V) |
| 61 | PB8 | REF_LED | white LED D22 (high = on, 1k) |
| 62 | PB9 | REF_MARK | test pad **TP4** (`기준 기기 마커`): toggles right after a mouse edge report's ACK response is written |
| 46 / 49 | PA13 / PA14 | REF_SWDIO / REF_SWCLK | 2-wire debug (WCH-LinkE) on **J20** |
| 42 / 43 | PA9 / PA10 | REF_TX / REF_RX | USART1 on **J20** (console, bootloader ISP) |
| 1, 13, 19, 32, 48, 64 | VBAT, VDDA, VDD, VIO | +3V3 | 100 nF each, 1 µF at VDDA, 10 µF bulk |

## Clocks

HSE 24 MHz → PREDIV1 /3 = 8 MHz → PLL ×18 = **144 MHz** SYSCLK; HCLK = PCLK2 = 144 MHz (TIM1,
USART1), PCLK1 = 72 MHz. USBHS PHY PLL reference from HSE /6 = 4 MHz (`CKREF 4M`); 24 / 3 = 8 MHz
with `CKREF 8M` is the other legal choice. Both dividers are written in `hw/system.c` and must be
checked against the CH32FV2x_V3x reference manual (RCC_CFGR2) at bring-up. Interrupts: plain
RISC-V entry (the hardware prologue HPE and nesting are switched off in `SystemInit`, because
the xPack GCC has no `WCH-Interrupt-fast`); TIM1, USBHS and USART1 share one priority and never
preempt each other.

## Bring-up and validation

Step numbers continue `hardware/README.md` 2.9.5 (power, clock, debug and BOOT checks there come
first). Only **fs1k and hs8k** results count as validation.

1. **Flash and console.** Flash over SDI; the console shows `REF;boot=1;…;clock=hse144`.
   `STATUS` answers. LED: 50 ms flash every 2 s (no loop cable).
2. **Enumeration (hs8k).** Plug the loop cable J19 → J6. Console `VBUS;on=1`, LED steady with
   2 gaps. On the H743: `DUT;state=configured;…` with VID 1209 PID 0001, two `DUTIF` lines
   (mouse 0x81, keyboard 0x82, HS, bInterval 1, period 125 µs). Console: `ENUMCHECK` →
   `profile=win;complete=1;resets_ok=1;speed=hs` and `gap_min_us` ≥ 1000; `ENUMLOG` for the
   record. Then `ENUM MIN` on the H743, re-plug, `ENUMCHECK` → `profile=min;complete=1`.
   Save both logs next to the analyzer comparison of `firmware/h743/ENUMERATION.md` (the device
   side of that comparison).
3. **Enumeration (fs1k).** `MODE fs1k`: detach, re-enumeration at FS, LED 1 gap, H743 `DUTIF`
   period 1000 µs, `ENUMCHECK` → `resets_mid=1` (second reset at FS).
4. **Polling rate.** From the power-on `TX EVENT`, without any edge: `TX STREAM`, `MOTION 1`
   (streaming must start at once, `seq0` / `seq1` advancing in `STATUS`). H743 `POLLRATE 4000`: intervals 125 µs (hs8k) /
   1000 µs (fs1k), and the web page's 실 폴링레이트 ≈ 8000 / 1000 Hz. `seq` must advance by
   exactly 1 between consecutive reports of an interface.
5. **Edge truth, closer mode.** J18 1-2 + 3-4, `TX EVENT` (default), H743 `CLICKCH b1 gnd` and
   `CLICKRUN 100 40 200`. Scope TP4 together with `REF_STIM` (PA8) and the closer node: TP4 must
   toggle 1–2 µs after each edge (`arm0_us` in the `EDGE` lines; PA8 → TP4 minus `arm0_us` must
   lie within `arm_slack_max_ticks` plus 8 filter ticks). For every edge: `EDGE` shows
   `arm0_us` ≈ 0.5–2 µs, `ack0_us` − `arm0_us` < 125 µs (hs8k) / < 1000 µs (fs1k), and
   `REFSTAT` shows `glitches=0;late=0;overflow=0`. Repeat in `TX STREAM`: `kick_busy` may grow,
   but every edge must still arrive once (no `edge_seq` gaps, no corrupted reports on the
   analyzer).
6. **Chain residual.** In the same run, per edge: H743 report time − SENSE1 time vs.
   (`edge_to_arm` + wait for the first IN after the arm + constant) as in
   `hardware/README.md` 2.9.4: narrow residual, stable mean, at hs8k and fs1k. Then `DELAY 500`:
   every result shifts by 500 µs and `delay_us=500` appears in the reports. The arm term cancels
   in this residual (the wait is taken from the same successful IN), so it checks the H743 chain
   only: it cannot validate the arm time or show a missed poll. Those need the TP4 scope check
   of step 5 and a bus trace counting NAKed INs between TP4 and the first data IN (2.9.4 item 4).
7. **Experimental hs2x / hs3x.** `MODE hs2x` / `hs3x`: must enumerate (H743 `DUTIF hb=2/3`).
   Behind a full-speed hub they must enumerate as a plain FS device (32-byte endpoints, 1 ms).
   Expect updates at ≈ 8 kHz (see above). A USB protocol analyzer on the J19–J6 loop must show,
   per microframe, whether the H743 issues 2/3 INs and whether the CH32 answers the second and
   third with data or NAK. Until that trace exists, nothing from these modes is a claim.
8. **치팅 검사 end to end.** H743 `STIM AB 200 60 140 20 60` + `CLICKRUN 100 40 6400` (16 pairs).
   Run once with `CHEAT OFF` (verdict must be 차이 없음) and once with `CHEAT 3000` (verdict must
   be 패턴 감지 의심, A faster by ≈ 3 ms, `flags` bit 5 set on A-block reports after the first
   4 cycles of each block).
9. **GPIO mode (J18 5-6).** Needs the H743 `REF_TRIG` command (follow-up); then the same as 5.

## Not done here (follow-ups)

- **H743 firmware**: parse the vendor field (`seq`, `edge_seq`, `flags`, `edge_to_arm`,
  `prev_edge_to_ack`) from reports of VID 1209 / PID 0001 and print it per report; count updates
  by `seq` changes; send the vendor requests (SET_MODE, GET_ENUMLOG, GET_STATUS) as the host;
  drive `REF_TRIG` (PB8) for J18 GPIO mode.
- **Web page**: show the reference device's numbers and the residual check of 2.9.4.
- High-bandwidth double buffering without INT_BUSY, only if the bus trace (step 7) shows the
  CH32 can be offered back-to-back INs at all.

## Host tests (`make -C firmware/refdev/test`, CI job `refdev-host-test`)

- `test_desc`: every mode's descriptors at every speed it runs at (fs1k at FS; hs* at HS and
  at FS) parsed by the H743's `hidparse.c` (linked unchanged): two boot HID interfaces,
  bInterval 1, period 1000 / 125 µs, legal high-bandwidth sizes and mult at HS only, ≤ 64-byte
  packets and no multiplier at FS, qualifier and other-speed configuration (= the other speed's
  configuration, absent for fs1k), report length incl. vendor field and padding, LED output
  report found, reports decoded (press, release, motion, boot protocol, all vendor bits set
  never become buttons or keys); vendor field byte layout and the hand-off timing patch; strings.
- `test_engine`: timestamp extension and the capture/overflow race (exhaustive), stream and
  event mode on a simulated controller at 1 kHz and 8 kHz (every edge once per interface, in
  order, right state, `edge_to_arm`, `t_arm`, `prev_edge_to_ack`, no `seq` gaps, no NAK in
  stream mode), press and release inside one microframe, SIE busy (edge waits for the
  completion), added delay exact from 1 µs to 100 ms, missed edge and queue overflow, cheat
  detector (fixed vs random intervals, STIM AB-like blocks: A faster by the penalty);
  `TX STREAM` + `MOTION 1` from idle event mode (no edge, no reconfiguration) starts streaming
  at once; arm stamp taken at the hand-off, after construction; SET_PROTOCOL rebuilds an armed
  edge report in the new format without losing it (event and stream, and when the host already
  took the old report); SET_IDLE deadlines in event mode (period, immediate when already
  elapsed, 0 = indefinite, replaced by an edge, ignored in stream mode); `edge_seq` / `seq`
  across 0xffff → 0 with a valid `t_edge_us`; LED.
- `test_enum`: the ENUM WIN sequence (HS with and without 0xEE, FS with the second reset) and
  ENUM MIN (FS, HS), written out from ENUMERATION.md and replayed through the EP0 handler
  (answers checked) and recognised by the check; deviations (wrong reset, exact report
  descriptor length) found at the right index; log ring and wire format; hs2x / hs3x
  enumerated at FS and HS (configuration, report descriptor, GET_REPORT length, qualifier, type
  7 per speed), fs1k STALLs qualifier and type 7; standard, HID (SET_PROTOCOL rebuild action,
  SET_IDLE / GET_IDLE, report ID check) and vendor requests.
- `test_cmd`: console parsing and limits; USART1 BRR at 144 MHz and the 8 MHz fallback.
