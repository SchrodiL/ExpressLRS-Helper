/*
 * Minimal linker script for the bare-metal RV32IMC firmware prototypes.
 * All sections use 4-byte alignment; newlib's crt0 is intentionally omitted
 * and start.S enters main() directly.
 */
OUTPUT_ARCH(riscv)
ENTRY(_start)

MEMORY
{
    RAM (rwx) : ORIGIN = 0x80000000, LENGTH = 8M
}

SECTIONS
{
    .text : ALIGN(4) {
        KEEP(*(.text.init))
        *(.text .text.*)
    } > RAM

    .rodata : ALIGN(4) {
        *(.rodata .rodata.* .srodata .srodata.*)
        *(.rodata.str1.1 .rodata.str1.4 .rodata.str1.8)
    } > RAM

    .data : ALIGN(4) {
        __data_start = .;
        *(.data .data.* .sdata .sdata.*)
        *(.data.rel.ro .data.rel.ro.*)
        __data_end = .;
    } > RAM

    .bss (NOLOAD) : ALIGN(4) {
        __bss_start = .;
        *(.bss .bss.* .sbss .sbss.*)
        *(COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > RAM

    __heap_start = ALIGN(16);
    __stack_top = ORIGIN(RAM) + LENGTH(RAM);
    __heap_limit = __stack_top - 0x20000; /* leave 128 KiB for the stack */
    __global_pointer$ = __data_start + 0x800;

    /DISCARD/ : {
        *(.eh_frame .eh_frame_hdr)
        *(.comment)
        *(.riscv.attributes)
        *(.note .note.*)
        *(.init_array .fini_array .preinit_array .ctors .dtors)
    }
}
