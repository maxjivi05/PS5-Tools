SECTIONS
{
  . = 0;
  .code : { KEEP(*(.text.entry)) *(.text .text.*) }
  .data : { *(.rodata .rodata.* .data .data.* .bss .bss.* COMMON) }
  .dynsym : { *(.dynsym) }
  .gnu.hash : { *(.gnu.hash) }
  .hash : { *(.hash) }
  .dynstr : { *(.dynstr) }
  .dynamic : { *(.dynamic) }
  .got : { *(.got .got.plt) }
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.llvm_addrsig) }
}
