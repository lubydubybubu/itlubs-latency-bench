# Host tests (ASan + UBSan):
#   test_ctl       src/ctl.c + src/cmdq.c + src/match.c: STOP ordering, on-time bounds,
#                  guard model, sensor and click/key result pairing through ctl.c,
#                  src/loop.c main-loop drain (queued matches before timeouts)
#                  click: click/key runs (one closer) through the real HID decoder
#                  (mouse bit masks, boot/NKRO keys, wiring direction, switch chatter,
#                  matrix scan onset, lost reports, timeouts, poll slip vs the off gap)
#   test_guard     src/guard.c + src/ctl.c + src/cmdq.c on simulated STM32H7
#                  registers: TIM1 hardware cutoff, expiry latch, IRQ priorities,
#                  fault vectors (closer open, every actuator pin low)
#   test_hidparse  src/hidparse.c: configuration/report descriptors, report decoding
#   test_match     src/match.c: onset/report pairing, press/release, lost reports, timeouts
#   test_usbh      src/usbh.c + src/hidparse.c on a simulated OTG_HS core/HAL HCD/device:
#                  report stamp never early, RX FIFO before XFRC, losses counted,
#                  one report per DATA packet wherever it lands in the handler
#                  (interleave, sweep), SET_PROTOCOL(boot) refused
#   test_pollrate  src/pollrate.c: POLLRATE capture (start at the first motion report, one
#                  interface, lost reports skipped), interval dump retried while the CDC is
#                  busy, held while a run is active, OFF, STOP discards
# Run: make -C firmware/h743/test
CC ?= cc
CFLAGS ?= -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined
CTL_SRC = ../src/ctl.c ../src/cmdq.c ../src/match.c ../src/hidparse.c ../src/loop.c
CTL_H = ../include/ctl.h ../include/cmdq.h ../include/events.h ../include/match.h ../include/hidparse.h ../include/loop.h
test: test_ctl test_guard test_hidparse test_match test_usbh test_pollrate
	./test_ctl
	./test_guard
	./test_hidparse
	./test_match
	./test_usbh
	./test_pollrate
test_ctl: test_ctl.c $(CTL_SRC) $(CTL_H)
	$(CC) $(CFLAGS) -DCTL_TEST_HOOKS -I../include -o $@ test_ctl.c $(CTL_SRC)
GUARD_SRC ?= ../src/guard.c
test_guard: test_guard.c $(GUARD_SRC) $(CTL_SRC) fake/stm32h7xx_hal.h ../include/guard.h ../include/irq.h ../include/board.h $(CTL_H)
	$(CC) $(CFLAGS) $(GUARD_CFLAGS) -Ifake -I../include -o $@ test_guard.c $(GUARD_SRC) $(CTL_SRC)
test_hidparse: test_hidparse.c ../src/hidparse.c ../include/hidparse.h
	$(CC) $(CFLAGS) -I../include -o $@ test_hidparse.c ../src/hidparse.c
test_match: test_match.c ../src/match.c ../include/match.h
	$(CC) $(CFLAGS) -I../include -o $@ test_match.c ../src/match.c
USBH_SRC ?= ../src/usbh.c
test_usbh: test_usbh.c $(USBH_SRC) ../src/hidparse.c fake/stm32h7xx_hal.h ../include/usbh.h ../include/hidparse.h ../include/irq.h ../include/board.h
	$(CC) $(CFLAGS) -Ifake -I../include -o $@ test_usbh.c $(USBH_SRC) ../src/hidparse.c
test_pollrate: test_pollrate.c ../src/pollrate.c ../include/pollrate.h ../include/ctl.h
	$(CC) $(CFLAGS) -I../include -o $@ test_pollrate.c ../src/pollrate.c
clean:
	rm -f test_ctl test_guard test_hidparse test_match test_usbh test_pollrate
.PHONY: test clean
