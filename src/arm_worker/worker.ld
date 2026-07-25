/* Change this to your vector table symbol */
ENTRY(vector_table)

MEMORY
{
    ARM_RESERVED (rwx) : ORIGIN = 0x2007C000, LENGTH = 16K
}

/* Top-of-stack symbol, kept safely inside ARM_RESERVED (does NOT touch the
   0x20080000 SRAM8/scratch bank boundary — that bank is separate physical
   memory from this region and must never be used as this core's SP). */
_stack_top = ORIGIN(ARM_RESERVED) + LENGTH(ARM_RESERVED) - 0x10;

SECTIONS
{
    . = 0x2007C000;

    .vectors : { 
        KEEP(*(.vectors)) 
    } > ARM_RESERVED

    .text : { 
        *(.text*) 
    } > ARM_RESERVED

    .rodata : { 
        *(.rodata*) 
    } > ARM_RESERVED

    .data : { 
        *(.data*) 
    } > ARM_RESERVED

    .bss : { 
        *(.bss*) 
    } > ARM_RESERVED
}
