# Host tests (ASan + UBSan):
#   test_ctl    src/ctl.c + src/cmdq.c: STOP ordering, on-time bounds, guard model
#   test_guard  src/guard.c + src/ctl.c + src/cmdq.c on simulated STM32H7
#               registers: TIM1 hardware cutoff, expiry latch, IRQ priorities
# Run: make -C firmware/h743/test
CC ?= cc
CFLAGS ?= -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined
CTL_SRC = ../src/ctl.c ../src/cmdq.c
test: test_ctl test_guard
	./test_ctl
	./test_guard
test_ctl: test_ctl.c $(CTL_SRC) ../include/ctl.h ../include/cmdq.h ../include/events.h
	$(CC) $(CFLAGS) -DCTL_TEST_HOOKS -I../include -o $@ test_ctl.c $(CTL_SRC)
GUARD_SRC ?= ../src/guard.c
test_guard: test_guard.c $(GUARD_SRC) $(CTL_SRC) fake/stm32h7xx_hal.h ../include/guard.h ../include/irq.h ../include/board.h ../include/ctl.h
	$(CC) $(CFLAGS) $(GUARD_CFLAGS) -Ifake -I../include -o $@ test_guard.c $(GUARD_SRC) $(CTL_SRC)
clean:
	rm -f test_ctl test_guard
.PHONY: test clean
