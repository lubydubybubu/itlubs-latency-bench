/* ch32v305rb.ld - linker script for the CH32V305RBT6 (128 KiB flash, 32 KiB SRAM).
 *
 * Written for this project (itlubs-latency-bench) from the CH32V30x datasheet memory map and
 * the GNU ld manual; not copied from WCH's EVT linker scripts. The symbols it defines are the
 * ones chip/startup.S and newlib-nano (nosys sbrk: `end`) use. Provenance:
 * firmware/refdev/chip/README.md.
 *
 * Copyright (c) 2026-2027 lubydubybubu
 * SPDX-License-Identifier: GPL-3.0-only
 */
OUTPUT_ARCH(riscv)
ENTRY(_start)

STACK_SIZE = 2048;

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x00000000, LENGTH = 128K
    RAM   (xrw) : ORIGIN = 0x20000000, LENGTH = 32K
}

SECTIONS
{
    /* reset jump at 0, vector table right after it (startup.S) */
    .init : { KEEP(*(.init)) } > FLASH
    .vector : { KEEP(*(.vector)) } > FLASH

    .text : ALIGN(4)
    {
        *(.text .text.*)
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > FLASH

    /* C only: no constructors are expected; kept so a stray one is not silently dropped */
    .init_array : ALIGN(4)
    {
        PROVIDE_HIDDEN(__init_array_start = .);
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
        KEEP(*(.init_array))
        PROVIDE_HIDDEN(__init_array_end = .);
    } > FLASH

    .data : ALIGN(4)
    {
        _data_vma = .;
        *(.data .data.*)
        . = ALIGN(8);
        /* gp-relative small data sits within +-2 KiB of __global_pointer$ */
        __global_pointer$ = . + 0x800;
        *(.sdata .sdata.* .sdata2 .sdata2.*)
        *(.srodata .srodata.*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT > FLASH
    _data_lma = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(4)
    {
        _sbss = .;
        *(.sbss .sbss.*)
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > RAM
    end = .;
    _end = .;

    .stack ORIGIN(RAM) + LENGTH(RAM) - STACK_SIZE (NOLOAD) :
    {
        _heap_end = .;
        . = . + STACK_SIZE;
        _eusrstack = .;
    } > RAM

    ASSERT(_ebss <= _heap_end, "RAM: .data + .bss overlap the stack")
}
