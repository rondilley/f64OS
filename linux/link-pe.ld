/* Linker script for linux.bin with a PE toolchain (MSYS2 gcc on Windows). */
ENTRY(f64_main)
SECTIONS
{
  . = 0x1000000;
  .text : {
    *(.entry)
    *(.text .text.*)
  }
  .rodata : {
    *(.rodata .rodata.* .rdata .rdata.*)
  }
  .data : {
    *(.data .data.*)
  }
  .bss : {
    __bss_start = .;
    *(.bss .bss.*) *(COMMON)
    . = ALIGN(16);
    __bss_end = .;
  }
  /DISCARD/ : {
    *(.comment) *(.eh_frame*) *(.pdata) *(.xdata) *(.reloc) *(.drectve) *(.debug*)
  }
}
