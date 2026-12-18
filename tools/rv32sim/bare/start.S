/*
 * Bare-metal RV32IMC startup for tools/rv32sim (also runs under QEMU virt).
 * RAM starts at 0x80000000, matching QEMU's virt machine and rv32.js defaults.
 */
    .section .text.init, "ax", @progbits
    .global _start
    .type _start, @function
_start:
    .option push
    .option norelax
    la gp, __global_pointer$
    .option pop
    la sp, __stack_top
    la t0, __bss_start
    la t1, __bss_end
1:
    bgeu t0, t1, 2f
    sw zero, 0(t0)
    addi t0, t0, 4
    j 1b
2:
    call main
3:
    ebreak
    j 3b
    .size _start, .-_start
