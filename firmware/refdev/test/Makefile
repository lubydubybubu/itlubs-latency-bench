# Host tests of the reference device firmware's portable logic (ASan + UBSan):
#   test_desc    src/desc.c + src/report.c parsed and decoded by the H743's own HID
#                parser (../../h743/src/hidparse.c, linked unchanged): every mode's
#                configuration (2 boot HID interfaces, bInterval 1, legal high-bandwidth
#                wMaxPacketSize 513-1024 / 683-1024), report descriptors (vendor field
#                skipped, LED output report found), reports decoded (press, release,
#                motion, boot protocol), vendor field byte layout, strings
#   test_engine  src/engine.c + src/cheat.c + src/report.c on a simulated USB controller:
#                timestamp extension and the capture/overflow race (tclock.h), every edge
#                delivered once per interface in order, edge->arm and edge->ack values,
#                added delay, armed stream report replaced / armed edge report never
#                replaced, event (NAK) mode, missed-edge and overflow accounting,
#                cheat detector (fixed vs random intervals, STIM AB-like blocks), LED
#   test_enum    src/setuplog.c + src/enumcheck.c + src/usbctl.c: SETUP log ring (keep
#                first, wire format), the H743 ENUM WIN / MIN request sequences replayed
#                through the control handler and recognised (FS second reset, 0xEE once,
#                deviations), standard / HID / vendor requests
#   test_cmd     src/cmd.c: console command parsing and limits
# Run: make -C firmware/refdev/test
CC ?= cc
CFLAGS ?= -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all
INC = -I../include -I../../h743/include
H = $(wildcard ../include/*.h) check.h
test: test_desc test_engine test_enum test_cmd
	./test_desc
	./test_engine
	./test_enum
	./test_cmd
test_desc: test_desc.c ../src/desc.c ../src/report.c ../src/cmd.c ../../h743/src/hidparse.c $(H)
	$(CC) $(CFLAGS) $(INC) -o $@ test_desc.c ../src/desc.c ../src/report.c ../src/cmd.c ../../h743/src/hidparse.c
test_engine: test_engine.c ../src/engine.c ../src/cheat.c ../src/report.c ../src/cmd.c $(H)
	$(CC) $(CFLAGS) $(INC) -o $@ test_engine.c ../src/engine.c ../src/cheat.c ../src/report.c ../src/cmd.c
test_enum: test_enum.c ../src/setuplog.c ../src/enumcheck.c ../src/usbctl.c ../src/desc.c ../src/engine.c ../src/cheat.c ../src/report.c ../src/cmd.c $(H)
	$(CC) $(CFLAGS) $(INC) -o $@ test_enum.c ../src/setuplog.c ../src/enumcheck.c ../src/usbctl.c ../src/desc.c ../src/engine.c ../src/cheat.c ../src/report.c ../src/cmd.c
test_cmd: test_cmd.c ../src/cmd.c $(H)
	$(CC) $(CFLAGS) $(INC) -o $@ test_cmd.c ../src/cmd.c
clean:
	rm -f test_desc test_engine test_enum test_cmd
.PHONY: test clean
