/* Linker script for linux.bin with an ELF toolchain (gcc on Linux).
 * The address must match LINUX_BASE in disk_files/linux/linux.f. */
ENTRY(f64_main)
SECTIONS
{
  . = 0x1000000;
  .text : {
    *(.entry)
    *(.text .text.*)
  }
  .rodata : {
    *(.rodata .rodata.*)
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
    *(.comment) *(.eh_frame*) *(.note*) *(.debug*)
  }
}
