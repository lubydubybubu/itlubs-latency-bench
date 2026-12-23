# Reference device firmware (CH32V305RBT6). Build: make -C firmware/refdev
# Toolchain: xPack riscv-none-elf-gcc (tested 14.2.0-3) or WCH's MounRiver
# GCC; set CROSS to its prefix, e.g. CROSS=/opt/xpack-riscv-none-elf-gcc-14.2.0-3/bin/riscv-none-elf-
# Output: build/refdev.elf, .bin (WCH-LinkE / ISP), .hex, .map
# Host tests: make -C firmware/refdev/test
CROSS ?= riscv-none-elf-
CC = $(CROSS)gcc
OBJCOPY = $(CROSS)objcopy
SIZE = $(CROSS)size
B = build

# QingKe V4F has an FPU; the firmware uses no floating point so the ISRs
# never touch FP state (rv32imac, soft-float ABI).
ARCH = -march=rv32imac_zicsr_zifencei -mabi=ilp32 -msmall-data-limit=8 -mno-save-restore
CFLAGS = $(ARCH) -std=gnu11 -Os -g -Wall -Wextra -Werror -ffunction-sections -fdata-sections -fno-common \
         -Iinclude -Ihw -Ivendor/wch
LDFLAGS = $(ARCH) -nostartfiles -T vendor/wch/Link.ld -Wl,--gc-sections -Wl,-Map=$(B)/refdev.map \
          --specs=nano.specs --specs=nosys.specs -Wl,--no-warn-rwx-segments

SRC = src/report.c src/desc.c src/cheat.c src/setuplog.c src/enumcheck.c src/engine.c src/usbctl.c src/cmd.c \
      hw/system.c hw/stim.c hw/uart.c hw/usbd.c hw/main.c
OBJ = $(SRC:%.c=$(B)/%.o) $(B)/startup.o

all: $(B)/refdev.bin $(B)/refdev.hex
	$(SIZE) $(B)/refdev.elf

$(B)/%.o: %.c $(wildcard include/*.h hw/*.h) Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

$(B)/startup.o: vendor/wch/startup_ch32v30x_D8C.S
	@mkdir -p $(B)
	$(CC) $(ARCH) -c -o $@ $<

$(B)/refdev.elf: $(OBJ) vendor/wch/Link.ld
	$(CC) $(LDFLAGS) -o $@ $(OBJ)

$(B)/refdev.bin: $(B)/refdev.elf
	$(OBJCOPY) -O binary $< $@

$(B)/refdev.hex: $(B)/refdev.elf
	$(OBJCOPY) -O ihex $< $@

test:
	$(MAKE) -C test

clean:
	rm -rf $(B)
	$(MAKE) -C test clean

.PHONY: all test clean
