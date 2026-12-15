ENTRY(_entry_jump)

MEMORY
{
    RRAM (rx)  : ORIGIN = 0x60060300, LENGTH = 0xFFD00
    SRAM (rwx) : ORIGIN = 0x61000000, LENGTH = 0x200000
}

_stack_size     = 0x4000;
_main_stack_top = ORIGIN(SRAM) + LENGTH(SRAM);

SECTIONS
{
    .text : ALIGN(4)
    {
        KEEP(*(.text.entry))
        . = 0x100;
        KEEP(*(.text.start))
        *(.text .text.*)
        *(.rodata .rodata.*)
        *(.srodata .srodata.*)
        . = ALIGN(4);
    } > RRAM

    .data : ALIGN(4)
    {
        _data_start = .;
        *(.data .data.*)
        *(.sdata .sdata.*)
        . = ALIGN(4);
        _data_end = .;
    } > SRAM AT > RRAM

    _data_lma = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(4)
    {
        _bss_start = .;
        *(.bss .bss.*)
        *(.sbss .sbss.*)
        *(COMMON)
        . = ALIGN(4);
        _bss_end = .;
    } > SRAM
}
