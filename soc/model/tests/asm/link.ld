SECTIONS
{
  . = 0x10000000;
  .text : { *(.text*) }
  /DISCARD/ : { *(.comment) *(.note*) *(.riscv.attributes) *(.eh_frame*) }
}
