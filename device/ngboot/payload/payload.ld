SECTIONS
{
    . = 0x0A008000;
    .text : { *(.start) *(.text*) *(.rodata*) }
    .data : { *(.data*) }
    __bss_start = ALIGN(4);
    .bss : { *(.bss*) *(COMMON) }
    __bss_end = ALIGN(4);
    . = ALIGN(8) + 0x4000;
    __stack = .;
    /DISCARD/ : { *(.ARM.*) }
}
