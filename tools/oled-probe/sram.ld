ENTRY(Reset_Handler)
MEMORY {
    SRAM (rwx) : ORIGIN = 0x20010000, LENGTH = 32K
}
__stack_top = ORIGIN(SRAM) + LENGTH(SRAM);
__stack_limit = __stack_top - 2048;
__status = __stack_top - 4096;
PHDRS { image PT_LOAD FLAGS(5); }
SECTIONS {
    .vectors : { KEEP(*(.vectors)) } > SRAM :image
    .text : {
        KEEP(*(.boot))
        *(.text*) *(.rodata*)
        . = ALIGN(4);
        __image_end = .;
    } > SRAM :image
    .unexpected : { *(.data*) *(.bss*) *(COMMON) } > SRAM :image
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment*) *(.note*) }
}
ASSERT(SIZEOF(.vectors) == 512, "wrong vector table size")
ASSERT(ADDR(.text) == 0x20010200, "wrong entry block")
ASSERT(SIZEOF(.unexpected) == 0, "startup does not initialize writable data")
ASSERT(__image_end <= __status, "image overlaps status / stack")
ASSERT((__stack_top & 7) == 0 && __status + 4 <= __stack_limit, "stack collision")
