SECTIONS
{
  . = 0;
  .code : { KEEP(*(.ig_head)) *(.text .text.*) *(.rodata .rodata.*) ig_code_end = .; }
  . = ALIGN(0x4000) + 0x4000;
  .data : { ig_data_start = .; *(.data .data.* .bss .bss.* COMMON) ig_data_end = .; }
  . = ALIGN(0x4000);
  .dynsym : { *(.dynsym) }
  .gnu.hash : { *(.gnu.hash) }
  .hash : { *(.hash) }
  .dynstr : { *(.dynstr) }
  .dynamic : { *(.dynamic) }
  .got : { *(.got .got.plt) }
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
