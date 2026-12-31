# chip/ — CH32V305 register header, start-up code, linker script

These three files are this project's own work, written for the CH32V305RBT6 (U27) and licensed
like the rest of `firmware/refdev/`: **GPL-3.0-only** (`firmware/COPYING`),
© 2026-2027 lubydubybubu. Each file carries an SPDX header.

| File | What it is | Written from |
|---|---|---|
| `ch32v305.h` | Only the registers and bits the firmware uses: RCC, GPIOA/B, TIM1, USART1, USBHS device controller, PFIC (interrupt enable/priority) and the four interrupt numbers | WCH CH32FV2x_V3x reference manual (register maps and bit tables), CH32V30x datasheet (memory map), QingKe V4 processor manual (PFIC) |
| `startup.S` | Reset jump at 0, vector table at 4 (vectored mode, absolute addresses), `.data` copy, `.bss` zero, core CSRs, `SystemInit` (`hw/system.c`), `mret` to `main` | QingKe V4 processor manual (mtvec modes, CSRs 0xBC0/0x804), reference manual (interrupt numbers) |
| `ch32v305rb.ld` | 128 KiB flash at 0, 32 KiB SRAM at 0x20000000, 2 KiB stack at the top of RAM | datasheet memory map, GNU ld manual |

They were written to replace the WCH EVT files that were vendored here before
(`vendor/README.md`); nothing was copied from WCH's SDK, ch32fun or any other code base.
Register and bit names follow the reference manual so the code can be checked against it.

**Equivalence check (done once, at the switch).** With xPack GCC 14.2.0-3, every object built
from `hw/*.c` disassembles to the same instructions as with the WCH headers, the `.data`/`.bss`/
stack symbols have the same addresses, and the four used vector entries (41 TIM1_UP, 43 TIM1_CC,
53 USART1, 85 USBHS) point at their handlers. `startup.S` writes the same CSR values as before
(0xBC0 = 0x1F, 0x804 = 0x0B then 0 in `SystemInit`, mstatus = 0x6088, mtvec = table | 3).
Differences: unused vector entries now share one spinning `default_handler`; the image is the
same size (25032 bytes).

Adding a peripheral: add its registers and bits here from the reference manual, with the
offset in a comment, and a `_Static_assert` on its last used offset.
