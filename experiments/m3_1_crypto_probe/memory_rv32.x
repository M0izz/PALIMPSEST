MEMORY
{
  /* Synthetic RV32IMAC size-measurement layout modeling APP_RRAM XIP + SRAM bounds */
  FLASH : ORIGIN = 0x60300000, LENGTH = 512K
  RAM   : ORIGIN = 0x40000000, LENGTH = 256K
}

ENTRY(_start)

SECTIONS
{
  .text : ALIGN(4)
  {
    KEEP(*(.text._start))
    *(.text .text.*)
  } > FLASH

  .rodata : ALIGN(4)
  {
    *(.rodata .rodata.*)
    *(.srodata .srodata.*)
  } > FLASH

  .data : ALIGN(4)
  {
    _sdata = .;
    *(.data .data.*)
    *(.sdata .sdata.*)
    _edata = .;
  } > RAM AT > FLASH

  _sidata = LOADADDR(.data);

  .bss (NOLOAD) : ALIGN(4)
  {
    _sbss = .;
    *(.bss .bss.*)
    *(.sbss .sbss.*)
    *(COMMON)
    _ebss = .;
  } > RAM

  _stack_top = ORIGIN(RAM) + LENGTH(RAM);

  /DISCARD/ :
  {
    *(.eh_frame*)
    *(.comment)
    *(.riscv.attributes)
  }
}
