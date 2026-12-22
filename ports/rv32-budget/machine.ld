/* QEMU's RISC-V virt board with -bios none: RAM at 0x80000000, entered at
   its first byte in machine mode. Code and data share one writable block. */
OUTPUT_ARCH(riscv)
ENTRY(_start)
MEMORY { ram (rwx) : ORIGIN = 0x80000000, LENGTH = 240M }
SECTIONS {
    .text : {
        __text_start = .;
        KEEP(*(.text.budget_reset))
        *(.text .text.* .gnu.linkonce.t.*)
        __text_end = .;
    } > ram
    .rodata : { *(.rodata .rodata.* .srodata .srodata.* .gnu.linkonce.r.*) } > ram
    .eh_frame : { KEEP(*(.eh_frame)) } > ram
    .init_array : {
        __preinit_array_start = .;
        KEEP(*(.preinit_array))
        __preinit_array_end = .;
        __init_array_start = .;
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*) SORT_BY_INIT_PRIORITY(.ctors.*)))
        KEEP(*(.init_array .ctors))
        __init_array_end = .;
        __fini_array_start = .;
        KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*) SORT_BY_INIT_PRIORITY(.dtors.*)))
        KEEP(*(.fini_array .dtors))
        __fini_array_end = .;
    } > ram
    .data : ALIGN(16) {
        *(.data .data.* .gnu.linkonce.d.*)
        . = ALIGN(8);
        __global_pointer$ = . + 0x800;
        *(.sdata .sdata.* .gnu.linkonce.s.*)
    } > ram
    .bss (NOLOAD) : ALIGN(16) {
        __bss_start = .;
        *(.sbss .sbss.* .gnu.linkonce.sb.*)
        *(.bss .bss.* .gnu.linkonce.b.* COMMON)
        . = ALIGN(16);
        __bss_end = .;
    } > ram
    /* The heap grows up from here; the stack grows down from the top. */
    __heap_start = .;
    __stack_size = 1M;
    __stack = ORIGIN(ram) + LENGTH(ram);
    __heap_end = __stack - __stack_size;
}
