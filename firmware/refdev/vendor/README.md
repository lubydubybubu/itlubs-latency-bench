# vendor/ — no third-party code

Nothing is vendored in `firmware/refdev/` any more.

Until 2027-01 this folder held minimal WCH EVT files from openwch/ch32v307 (`ch32v30x.h`,
`ch32v30x_usb.h`, `core_riscv.h`, `startup_ch32v30x_D8C.S`, `Link.ld`) under WCH's notice, which
restricts use to WCH microcontrollers but grants no explicit redistribution right. They were
removed and replaced by this project's own register header, start-up code and linker script in
`../chip/` (GPL-3.0-only, provenance and the equivalence check in `../chip/README.md`).

`hw/usbd.c` follows the register sequences described in WCH's USBHS documentation and examples;
it is this project's code and contains no WCH source.
