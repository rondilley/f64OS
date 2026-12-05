; atari.nasm - Atari 800 / 800XL / 130XE emulator for f64OS (x86-64 NASM).
;
; atari.f (Forth) loads atari.bin at ATARI_BASE, loads the OS ROMs and the
; program file into RAM, fills a boot block and calls the first byte of
; atari.bin with CALL-NATIVE. RDI holds the boot block address. The return
; value in RAX is 0 after a normal exit, or the address of a zero-terminated
; error message.
;
; Build:  nasm -f bin -o ../disk_files/atari/atari.bin atari.nasm
;
; Memory map while the emulator runs (QEMU -m 128M):
;   01000000 - 013FFFFF  atari.bin code and data
;   01400000 - 017FFFFF  work memory (cleared at start, see the end of file)
;   01C00000 - 01FFFFFF  native stack (set up by atari.f)
;   02000000 - 03FFFFFF  program file (cartridge, disk, tape or XEX)
;   04000000 - 0400FFFF  OS and BASIC ROM images, loaded by atari.f
;   00F00000 - 00F03FFF  Sound Blaster DMA ring (below 16 MiB for ISA DMA)

bits 64
default rel

ATARI_BASE      equ 0x1000000
WORK_BASE       equ 0x1400000
WORK_SIZE       equ 0x0400000

org ATARI_BASE

; Work memory: uninitialized variables at a fixed address after the code.
; atari_main clears it. It is not part of atari.bin.
section .bss nobits start=WORK_BASE align=16
section .text

; ---- boot block (filled by atari.f, one 64-bit cell per field) ----------
BOOT_VERSION    equ 0
BOOT_KSVC       equ 8
BOOT_OSXL       equ 16
BOOT_OSXL_SIZE  equ 24
BOOT_OSB        equ 32
BOOT_OSB_SIZE   equ 40
BOOT_BASIC      equ 48
BOOT_BASIC_SIZE equ 56
BOOT_FILE       equ 64
BOOT_FILE_SIZE  equ 72
BOOT_NAME       equ 80
BOOT_NAME_LEN   equ 88
BOOT_DMA        equ 96
BOOT_FLAGS      equ 104     ; bit 0: 800 mode, bit 1: BASIC on, bit 2: no sound
BOOT_FILE_CAP   equ 112     ; bytes available at BOOT_FILE (disk writes)

; ---- kernel service table (Kernel_services in kernel/kernel.nasm) -------
KSVC_TICKS      equ 8
KSVC_SCAN_RING  equ 16
KSVC_SCAN_WPOS  equ 24
KSVC_KBD_WPOS   equ 32
KSVC_KBD_RPOS   equ 40

; ---- Atari timing (NTSC) ------------------------------------------------
CYCLES_PER_LINE equ 114
LINES_PER_FRAME equ 262
FIRST_VIS_LINE  equ 28          ; scanline on screen row 0
SCREEN_W        equ 320
SCREEN_H        equ 200

; The entry point must be the first byte of atari.bin.
entry:
    jmp atari_main

%include "platform.inc"
%include "cpu.inc"
%include "mem.inc"
%include "antic.inc"
%include "pokey.inc"
%include "sio.inc"
%include "machine.inc"

code_end:

section .bss
alignb 16
work_end:
