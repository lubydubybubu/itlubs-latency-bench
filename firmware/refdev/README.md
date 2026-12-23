# Reference device firmware (CH32V305RBT6) — specification for the follow-up PR

The v1.0 board carries a second, independent MCU (U27, WCH CH32V305RBT6, QingKe V4F RISC-V,
144 MHz) that is a USB HID device of **known latency**. It validates the measurement chain end
to end (closer → switch node → device → USB → the H743 DUT host → web page) before and after
real mice and keyboards are measured. Hardware: `hardware/README.md` section 2.9 and
`hardware/kicad/refdev.kicad_sch`. This directory holds only this description; the firmware
itself is a separate PR.

## How it is wired

- Its USB-C receptacle **J19** (`기준 기기 USB (DUT 포트로 루프)`) is plugged into the DUT
  USB-A **J6** with a short USB-A to USB-C cable, exactly like a real DUT. The J6 HS pair has no
  stub or switch for it. The H743 enumerates it with the normal DUT host code.
- Power comes from the board +3V3 (the device runs whenever the board is powered, cable or
  not). The loop cable's VBUS only drives a 47k/68k divider into PB12 (`REF_VBUS_DET`, high =
  the H743 port is powering the cable). Use it as the USBHS "session valid" signal: connect
  (pull-up on) only while it is high.
- Stimulus: header **J18** (`기준 기기 입력 선택`) routes either the closer node or an H743 GPIO
  to `REF_STIM` = **PA8, TIM1_CH1**. `REF_STIM` has a 10k pull-up to +3V3 and idles high.
  - J18 **1-2 + 3-4**: closer node A (through 220 Ω) → `REF_STIM`, closer node B → GND. The
    TMUX1101 closer then pulls `REF_STIM` low exactly as it closes a common-GND mouse switch,
    and the H743 still sees the same node on SENSE1 (TIM2_CH1). Press = falling edge.
  - J18 **5-6**: H743 PB8 (`REF_TRIG`, through 100 Ω) → `REF_STIM`. The H743 drives the edge
    directly (falling = press). Not driven by the H743 firmware yet; it needs a small command
    there (follow-up, timestamp the write with TIM2 like `CTRL`).
  - No shunt (default): normal DUT measurement, `REF_STIM` stays high.

## Pin map (U27, LQFP-64M)

| Pin | Port | Net | Use |
|---|---|---|---|
| 5 / 6 | OSC_IN / OSC_OUT | REF_XI / REF_XO | HSE 24 MHz crystal Y3 (18 pF loads) |
| 7 | NRST | REF_NRST | 100 nF, internal pull-up; J20 has no reset pin (SDI does not need it) |
| 60 | BOOT0 | REF_BOOT0 | 10k pull-down; **JP7** shunt = BOOT0 high (system bootloader) |
| 28 | PB2 / BOOT1 | REF_BOOT1 | 10k pull-down R87: BOOT1 low, so JP7 always selects the system bootloader (not SRAM). Leave PB2 an input |
| 58 | PB6 | REF_DM | USBHS D− (internal 480 Mbit/s PHY), ESD U28, J19 |
| 59 | PB7 | REF_DP | USBHS D+ |
| 41 | PA8 | REF_STIM | **TIM1_CH1 input capture** (stimulus edge), idles high |
| 33 | PB12 | REF_VBUS_DET | loop-cable VBUS present (47k/68k divider: 5.0 V → 2.95 V) |
| 61 | PB8 | REF_LED | green LED D22 (high = on, 1k) |
| 62 | PB9 | REF_MARK | test pad **TP4** (`기준 기기 마커`): toggle when a report is loaded, for the scope |
| 46 / 49 | PA13 / PA14 | REF_SWDIO / REF_SWCLK | 2-wire debug (WCH-LinkE) on **J20** |
| 42 / 43 | PA9 / PA10 | REF_TX / REF_RX | USART1 on **J20** (debug log, bootloader ISP) |
| 1, 13, 19, 32, 48, 64 | VBAT, VDDA, VDD, VIO | +3V3 | 100 nF each, 1 µF at VDDA, 10 µF bulk |

J20 pin order (WCH-LinkE): 1 3V3, 2 GND, 3 SWDIO, 4 SWCLK, 5 TX (PA9), 6 RX (PA10).
J20 pin 1 is the board +3V3 (the whole board, H743 included), for the probe's level reference
only: power the board from CONTROL and leave the probe's 3V3 output unconnected.
On the H743 side the only new pin is PB8 = `REF_TRIG` (`firmware/h743/include/board.h`).

## Clocks

HSE 24 MHz (same part as the USB3300 crystal). SYSCLK = 24 / 3 × 18 = 144 MHz. USBHS PHY PLL
from HSE: 24 / 6 = 4 MHz reference (`USBHSPLLCKREF` 4 MHz) — check the divider and reference
options against the CH32FV2x_V3x reference manual (RCC_CFGR2) before relying on it; 24 / 3 =
8 MHz is the other legal choice. TIM1 runs from PCLK2 at 144 MHz, prescaler 1 (6.94 ns tick).

## Intended behaviour

1. **Enumeration**: one configuration, two HID interfaces, one interrupt IN endpoint each:
   - IF0 mouse (report protocol; boot subclass optional): buttons (8 bits), X, Y (16 bits each),
     wheel (8 bits), then the vendor field below.
   - IF1 keyboard: modifier, reserved, 6 key codes (boot layout first, so boot protocol still
     works), then the vendor field below.
   - The vendor field is described in the report descriptor as a vendor-defined usage page
     (0xFF00) so hosts ignore it and the H743 HID parser skips it.
2. **Rate modes** (descriptor sets; changing the mode re-enumerates by a soft disconnect):
   - `fs1k`: full speed, bInterval 1 (1 kHz).
   - `hs8k`: high speed, bInterval 1 (one transaction per 125 µs microframe, 8 kHz).
   - **Validation scope: `fs1k` and `hs8k` only.** WCH's USBHS HID example demonstrates HS
     bInterval 1 (8 kHz service opportunities); no WCH example shows sustained double or triple
     interrupt service. Results from the modes below are not validation claims until a bus trace
     (USB protocol analyzer on the J19-J6 loop) shows, on **both** controllers, the H743 OTG_HS
     host issuing 2/3 INs per microframe and the CH32 USBHS device answering the second and third
     with data.
   - `hs2x`, `hs3x` (experimental): high speed, bInterval 1, high-bandwidth interrupt endpoint,
     wMaxPacketSize bits 12:11 = 01 or 10 (2 or 3 transactions per microframe). The descriptor is
     legal only with bits 10:0 = **513–1024** bytes for 2 transactions and **683–1024** for 3
     (USB 2.0 §5.9.1, Table 9-14); setting only bits 12:11 on a small HID packet size is invalid.
     The host may issue the INs of a microframe back to back, and a short packet or a NAK ends
     that microframe's service, so the device must return full-size packets to be offered the
     next transaction; the number of transactions is therefore not the number of independent
     report updates. For interrupt endpoints the toggle stays DATA0/DATA1 per transaction
     (DATA2/MDATA are isochronous only), so the firmware must re-arm the endpoint within the
     inter-transaction gap (USBHS endpoint double buffer). The H743 `POLLRATE` / 실 폴링레이트
     display shows what was achieved, counted by `seq` changes (below), not by transactions.
   - Mode selection: a vendor control request on EP0 (bmRequestType 0x40, bRequest 0x01,
     wValue = mode), stored in flash, and the same command on the USART1 debug port. The H743
     can send the request as the host (follow-up there).
3. **Stimulus → report**: TIM1_CH1 captures both edges of `REF_STIM` in hardware (no interrupt
   latency in the stamp). TIM1 is 16 bits; extend it to 32 bits with the update interrupt
   (overflow every 455 µs) and resolve the capture/overflow race the usual way (check the
   update flag and the captured value's top bit). Falling edge = press: button 1 down on IF0
   and one key (e.g. `A`) down on IF1; rising = release. The report is written to the endpoint
   buffer as soon as the edge is seen; `REF_MARK` toggles at that moment.
4. **Vendor field in every report** (little endian, own clock = TIM1 ticks at 144 MHz):
   - `seq` u16: report counter.
   - `edge_seq` u16: number of stimulus edges seen (detects missed edges).
   - `t_edge_to_load` u32: ticks from the captured edge to the moment this report was placed
     in the endpoint buffer (0 for reports without a new edge).
   - `t_prev_edge_to_ack` u32: for the previous edge-carrying report, ticks from its edge to
     its transfer-complete interrupt (the IN that the host acknowledged). A report cannot
     contain its own transmit time, so the next report carries it.
   - `flags` u8: mode, speed, overflow-race flag.
5. **What the board then measures**: the H743 stamps the closer command, the SENSE1 edge and
   every IN transaction that returns data on TIM2 (5 ns). The reference device's own numbers
   give the part of the latency that is inside the device (edge → load, edge → ack). The
   acceptance criterion uses the **measured IN timing of the same run**, not an assumed
   distribution:
   - load time = SENSE1 edge + `t_edge_to_load` (converted from TIM1 ticks);
   - expected wait = time of the first IN transaction after the load time whose packet carries
     the new `seq` − load time, taken from the H743's IN stamps;
   - a correct chain gives onset-to-report = edge-to-load + expected wait + a host-side
     constant, i.e. a narrow residual with a stable mean, consistent with `t_prev_edge_to_ack`.
     A tail, a second mode or a shifted residual mean is a measurement-chain error, not the
     device.
   - Transactions and report updates are counted separately: a transaction that repeats the
     previous `seq` (or a NAK) is not an update. Report rate and wait statistics use `seq`
     changes only. In high-bandwidth modes the transactions of a microframe come back to back,
     so the wait is **not** uniform over 62.5 / 41.7 µs.
   At `fs1k` and `hs8k` the host issues one IN per (micro)frame, so the expected wait comes out
   close to uniform over one interval (1 ms, 125 µs); that is a consistency check, and the
   criterion is still the measured-IN residual above.
6. **LED**: on while enumerated, blinks on each stimulus edge. USART1 prints the mode and a
   line per edge (seq, ticks) at 921600 baud for bring-up.

## Toolchain and flashing

- RISC-V GCC (`riscv-none-elf-gcc`, rv32imafc / QingKe V4F) with the WCH EVT HAL
  (openwch/ch32v307, USBHS HID examples), or MounRiver Studio. Put the project in
  `firmware/refdev/` with a Makefile or PlatformIO (`platform-ch32v`) so CI can build it like
  `firmware/h743`.
- Flash and debug through J20 with a WCH-LinkE (SDI on SWDIO/SWCLK), `wlink` or WCH OpenOCD.
  Fallback: fit JP7 (BOOT0 high; BOOT1 is held low by R87), power-cycle the board (U27 has no reset button; NRST is not
  on J20), and load over USART1 (PA9/PA10 on J20) with the WCH ISP tool; remove JP7 afterwards.
- Unit tests for the descriptor and the vendor field layout belong in a host test like
  `firmware/h743/test` (the H743 HID parser must accept the descriptor).
