# Host tests (ASan + UBSan):
#   test_ctl       src/ctl.c + src/cmdq.c + src/match.c: STOP ordering, on-time bounds,
#                  guard model, sensor and click/key result pairing through ctl.c,
#                  src/loop.c main-loop drain (queued matches before timeouts)
#                  click: click/key runs (one closer) through the real HID decoder
#                  (mouse bit masks, boot/NKRO keys, wiring direction, switch chatter,
#                  matrix scan onset, lost reports, timeouts, poll slip vs the off gap)
#                  closer (0.11.5): per-closure maximum and rolling duty on every closer path
#                  (CLOSE/PULSE/CLICKRUN fixed/RAND/AB, SWITCH/HALL/custom), duty bound over
#                  every window; failsafe: heartbeat, USB/port drop, DUT detach, guard trip
#                  -> ERR;cmd=FAILSAFE + STOPPED; fuzz: hostile timing arguments; iwdg window
#                  sol (0.11.6): solenoid per-pulse maximum and rolling duty (SOLRUN up front and before
#                  every pulse, SOLLIM, credit recovery, 64-bit overflow), EMOUT duty; duty bound on the pin trace
#                  (groups written before 0.11.6 and test_guard run the limiter at 498 ms / 100 %:
#                  ctl_test_limits, host builds only)
#   test_guard     src/guard.c + src/ctl.c + src/cmdq.c on simulated STM32H7
#                  registers: TIM1 hardware cutoff, expiry latch, IRQ priorities,
#                  fault vectors (closer open, every actuator pin low), the closer pin
#                  under the guard (stuck loop: open at hold + 2 ms / 500 ms; stalled run stops)
#   test_hidparse  src/hidparse.c: configuration/report descriptors, report decoding
#   test_match     src/match.c: onset/report pairing, press/release, lost reports, timeouts
#   test_slide     src/slide.c (0.11.8): slide-start onset: bounce keeps the first opening, spikes
#                  discarded, confirmation by hold time, edges before the window, no contact;
#                  slide_capture on a fake TIM2: CC2OF in the snapshot, set before / injected after the
#                  CCR2 read (SR re-read), carry to a pending edge, level parity vs the pin
#   test_usbh      src/usbh.c + src/hidparse.c on a simulated OTG_HS core/HAL HCD/device:
#                  report stamp never early, RX FIFO before XFRC, losses counted,
#                  one report per DATA packet wherever it lands in the handler
#                  (interleave, sweep), SET_PROTOCOL(boot) refused, HS high-bandwidth
#                  (HCCHAR.MC, one report per transaction, data PID), throughput at
#                  8/16/24 kHz (4000 reports, 20 ms main-loop stall, ring overflow),
#                  high-bandwidth halt/CHH before reuse, zero-length packets and the
#                  data PID, cumulative CDC waits under src/txpace.c's per-pass budget
#                  enumeration profiles (ENUM): the Windows 10/11 request sequence
#                  (SETUP packets in order, resets, gaps), the 0.11.3 minimal one,
#                  keyboard LED report (lock-bit offsets, interrupt OUT NAK retry), STALL/timeout
#                  tolerance of optional requests, 8-byte prefix and 8/9-byte compatibility retry
#   test_pollrate  src/pollrate.c: POLLRATE capture (start at the first motion report, one
#                  interface, lost reports skipped), interval dump retried while the CDC is
#                  busy, held while a run is active, OFF, STOP discards
#   test_mcap      src/mcap.c: MCAP motion stream (0.11.7): packing (flags, LEB128, zigzag, base64
#                  vectors), start at the first motion report of one interface, every sample of
#                  1/4/8/16 kHz streams with jitter decoded exactly once (dt, dx, dy, buttons, wheel),
#                  refused writes retried with the same samples, a stalled host overflows the ring
#                  (drop counted and flagged), usbh gaps of either interface, clamping, end on time /
#                  sample limit (24 kHz) / OFF / DUT loss, STOP silent, every line fits out()
#   test_devinfo   src/devinfo.c (0.11.9): DUTINFO lines (DUTDESC fields, raw descriptor chunks, done
#                  line), one line per allowed pass, held while busy, disarm, longest line fits out()
#   test_strnorm   src/strnorm.c (0.11.11): the DUT string rule (control/NUL, trim, collapse, ASCII case) on
#                  vectors/dut-strings.tsv, the table web/benchmark/test/devinfo.test.mjs checks too
#   test_dutrate   src/dutrate.c: DUTRATE lines of several interfaces stay pending while the
#                  CDC is busy and go out round-robin as it frees (no interface starves)
#   test_stim      src/stim.c: STIM parsing and clamping to the guard limits, unbiased range
#                  draws, seed replay, A/B randomized block pairs (ctl.c side of STIM runs:
#                  test_ctl stim)
#   test_rngseed   src/rngseed.c on a simulated H7 RNG: seed/clock fault -> bounded fallback,
#                  latched SEIS/CEIS cleared and recovery sequence run, then a healthy seed
# Run: make -C firmware/h743/test
CC ?= cc
CFLAGS ?= -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined
CTL_SRC = ../src/ctl.c ../src/cmdq.c ../src/match.c ../src/hidparse.c ../src/loop.c ../src/stim.c ../src/slide.c
CTL_H = ../include/ctl.h ../include/cmdq.h ../include/events.h ../include/match.h ../include/hidparse.h ../include/loop.h ../include/stim.h ../include/slide.h
test: test_ctl test_guard test_hidparse test_match test_slide test_usbh test_pollrate test_mcap test_dutrate test_devinfo test_strnorm test_stim test_rngseed
	./test_ctl
	./test_guard
	./test_hidparse
	./test_match
	./test_slide
	./test_usbh
	./test_pollrate
	./test_mcap
	./test_dutrate
	./test_devinfo
	./test_strnorm
	./test_stim
	./test_rngseed
test_ctl: test_ctl.c $(CTL_SRC) $(CTL_H)
	$(CC) $(CFLAGS) -DCTL_TEST_HOOKS -I../include -o $@ test_ctl.c $(CTL_SRC)
GUARD_SRC ?= ../src/guard.c
test_guard: test_guard.c $(GUARD_SRC) $(CTL_SRC) fake/stm32h7xx_hal.h ../include/guard.h ../include/irq.h ../include/board.h $(CTL_H)
	$(CC) $(CFLAGS) $(GUARD_CFLAGS) -DCTL_TEST_LIMITS -Ifake -I../include -o $@ test_guard.c $(GUARD_SRC) $(CTL_SRC)
test_hidparse: test_hidparse.c ../src/hidparse.c ../include/hidparse.h
	$(CC) $(CFLAGS) -I../include -o $@ test_hidparse.c ../src/hidparse.c
test_match: test_match.c ../src/match.c ../include/match.h
	$(CC) $(CFLAGS) -I../include -o $@ test_match.c ../src/match.c
test_slide: test_slide.c ../src/slide.c ../include/slide.h
	$(CC) $(CFLAGS) -I../include -o $@ test_slide.c ../src/slide.c
USBH_SRC ?= ../src/usbh.c
test_usbh: test_usbh.c $(USBH_SRC) ../src/hidparse.c ../src/txpace.c ../src/strnorm.c ../include/strnorm.h ../include/txpace.h fake/stm32h7xx_hal.h ../include/usbh.h ../include/hidparse.h ../include/irq.h ../include/board.h
	$(CC) $(CFLAGS) -Ifake -I../include -o $@ test_usbh.c $(USBH_SRC) ../src/hidparse.c ../src/txpace.c ../src/strnorm.c
test_strnorm: test_strnorm.c ../src/strnorm.c ../include/strnorm.h vectors/dut-strings.tsv
	$(CC) $(CFLAGS) -I../include -o $@ test_strnorm.c ../src/strnorm.c
test_pollrate: test_pollrate.c ../src/pollrate.c ../include/pollrate.h ../include/ctl.h
	$(CC) $(CFLAGS) -I../include -o $@ test_pollrate.c ../src/pollrate.c
test_mcap: test_mcap.c ../src/mcap.c ../include/mcap.h ../include/ctl.h
	$(CC) $(CFLAGS) -I../include -o $@ test_mcap.c ../src/mcap.c
test_dutrate: test_dutrate.c ../src/dutrate.c ../include/dutrate.h
	$(CC) $(CFLAGS) -I../include -o $@ test_dutrate.c ../src/dutrate.c
test_devinfo: test_devinfo.c ../src/devinfo.c ../include/devinfo.h ../include/usbh.h ../include/hidparse.h
	$(CC) $(CFLAGS) -I../include -o $@ test_devinfo.c ../src/devinfo.c
test_stim: test_stim.c ../src/stim.c ../include/stim.h ../include/ctl.h
	$(CC) $(CFLAGS) -I../include -o $@ test_stim.c ../src/stim.c
test_rngseed: test_rngseed.c ../src/rngseed.c ../include/rngseed.h
	$(CC) $(CFLAGS) -I../include -o $@ test_rngseed.c ../src/rngseed.c
clean:
	rm -f test_ctl test_guard test_hidparse test_match test_slide test_usbh test_pollrate test_mcap test_dutrate test_devinfo test_strnorm test_stim test_rngseed
.PHONY: test clean
