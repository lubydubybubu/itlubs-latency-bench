/* startup.S - reset entry and vector table for the CH32V305 (QingKe V4F).
 *
 * Written for this project (itlubs-latency-bench) from the QingKe V4 processor manual (vector
 * table modes, mtvec, the vendor CSRs 0xBC0 and 0x804) and the CH32FV2x_V3x reference manual
 * (interrupt numbers). Not copied from WCH's EVT start-up files. Provenance:
 * firmware/refdev/chip/README.md.
 *
 * Copyright (c) 2026-2027 lubydubybubu
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Layout: the core starts at address 0, where a jump to reset_entry sits; the vector table
 * follows at address 4. mtvec is set to that address with mode 3 (vectored, each entry an
 * absolute handler address), so interrupt n jumps to the word at table + 4 * n. Entries the
 * firmware does not handle point to default_handler, which spins (a debugger shows mcause).
 */

    .section .init, "ax", @progbits
    .globl _start
    .align 1
_start:
    j reset_entry

/* VEC n, name: a weak entry that falls back to default_handler */
.macro VEC name
    .weak \name
    .set \name, default_handler
    .word \name
.endm

    .section .vector, "ax", @progbits
    .align 1
_vector_base:
    .word _start            /* 0: not used as a handler */
    .rept 40                /* 1-40: core exceptions and peripherals this firmware leaves off */
    .word default_handler
    .endr
    VEC TIM1_UP_IRQHandler  /* 41 */
    .word default_handler   /* 42 */
    VEC TIM1_CC_IRQHandler  /* 43 */
    .rept 9                 /* 44-52 */
    .word default_handler
    .endr
    VEC USART1_IRQHandler   /* 53 */
    .rept 31                /* 54-84 */
    .word default_handler
    .endr
    VEC USBHS_IRQHandler    /* 85 */
    .rept 18                /* 86-103: rest of the CH32V305/307 table */
    .word default_handler
    .endr

    .section .text.default_handler, "ax", @progbits
    .align 1
    .weak default_handler
default_handler:
    j default_handler

    .section .text.reset_entry, "ax", @progbits
    .align 1
reset_entry:
.option push
.option norelax
    la gp, __global_pointer$
.option pop
    la sp, _eusrstack

    /* .data: copy its load image from flash */
    la a0, _data_lma
    la a1, _data_vma
    la a2, _edata
    j 2f
1:  lw t0, 0(a0)
    sw t0, 0(a1)
    addi a0, a0, 4
    addi a1, a1, 4
2:  bltu a1, a2, 1b

    /* .bss: zero */
    la a0, _sbss
    la a1, _ebss
    j 4f
3:  sw zero, 0(a0)
    addi a0, a0, 4
4:  bltu a0, a1, 3b

    /* 0xBC0 (corecfgr): pipelining and branch prediction on (value 0x1F, processor manual) */
    li t0, 0x1f
    csrw 0xbc0, t0
    /* 0x804 (intsyscr): hardware prologue and nesting on; SystemInit (hw/system.c) turns both
       off again before any interrupt is enabled */
    li t0, 0x0b
    csrw 0x804, t0
    /* mstatus: MPIE (interrupts on after mret), FS = dirty (FPU on, unused by this firmware) */
    li t0, 0x6088
    csrw mstatus, t0
    /* vectored mode, absolute addresses */
    la t0, _vector_base
    ori t0, t0, 3
    csrw mtvec, t0

    call SystemInit
    la t0, main
    csrw mepc, t0
    mret
