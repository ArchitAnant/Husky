ENTRY(_start)

MEMORY {
    RISCV_RESERVED (rwx) : ORIGIN = 0x2007C000, LENGTH = 16K
}

SECTIONS {
    . = 0x2007C000;
    .text : { 
        *(.text.entry) /* Force the entry function to the very first byte */
        *(.text*) 
    } > RISCV_RESERVED

    .rodata : { *(.rodata*) } > RISCV_RESERVED
    .data : { *(.data*) } > RISCV_RESERVED
    .bss : { *(.bss*) } > RISCV_RESERVED
}