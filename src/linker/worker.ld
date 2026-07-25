ENTRY(reset_handler)

MEMORY
{
    /* We only care about the reserved 16KB block for the ARM Coprocessor */
    ARM_RESERVED (rwx) : ORIGIN = 0x2007C000, LENGTH = 16K
}

SECTIONS
{
    /* Tell the linker to start placing code at the beginning of ARM_RESERVED */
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