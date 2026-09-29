/* Bare-metal linker script for Spike DRAM.
   Spike loads ELF payload at DRAM base 0x80000000 by default.
   _start must be at the entry; .tohost/.fromhost sections carry HTIF symbols. */
OUTPUT_ARCH(riscv)
ENTRY(_start)

BASE = 0x80000000;

SECTIONS
{
  . = BASE;
  .text.init : { *(.text.init) }
  .text : { *(.text*) }
  .rodata : { *(.rodata*) }
  . = ALIGN(8);
  .tohost : { *(.tohost) }
  .fromhost : { *(.fromhost) }
  .data : { *(.data*) *(.sdata*) }
  .bss : {
    *(.bss*) *(.sbss*) *(COMMON)
  }
  /DISCARD/ : { *(.eh_frame*) *(.comment*) *(.note*) }
}
