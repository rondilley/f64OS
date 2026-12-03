BITS 64   ; LONG MODE! w00t!

;---Constants-------------------------------------------------------------------
DATA_SEG equ 0x0010

;---Include---------------------------------------------------------------------
%include "kernel/vga.nasm"
%include "kernel/idt.nasm"
%include "kernel/isr.nasm"
%include "kernel/pma.nasm"
%include "kernel/tasking.nasm"


;---Initialized data------------------------------------------------------------
; Kernel service table. Native programs (see CALL-NATIVE in f64_baremetal.nasm)
; get its address from the Forth word KSERVICES. Add new fields at the end only.
align 8, db 0
Kernel_services:
    dq 2                      ; +0  table version (2: mouse ring)
    dq systimer_ticks         ; +8  qword: PIT ticks since boot
    dq scan_ring              ; +16 256-byte ring of raw scancodes
    dq scan_ring_write_pos    ; +24 byte: next write slot in scan_ring
    dq ring_buffer_write_pos  ; +32 byte: next write slot in the ASCII ring
    dq ring_buffer_read_pos   ; +40 byte: next read slot in the ASCII ring
    dq mouse_ring             ; +48 256-byte ring of raw PS/2 mouse bytes
    dq mouse_ring_write_pos   ; +56 byte: next write slot in mouse_ring

topline_message dw 80
db 'Stack:    Cells:             f64 Bare-Metal OS v1.0    Ticks:                   '

;---Code------------------------------------------------------------------------
; this is the start of our 64-bit kernel
Kernel:
    lidt [abs IDTR] ; Load our IDTR

    mov al, 0xF8       ; OCW1: Unmask IRQ0 (timer), IRQ1 (keyboard), IRQ2 (cascade).
    out PIC1_DATA, al
    mov al, 0xEF       ; OCW1: Unmask IRQ12 (PS/2 mouse) at the slave PIC.
    out PIC2_DATA, al

    ; Set all segments registers to DATA_SEG.
    mov ax, DATA_SEG
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    ; Enable SSE so that native code (compiled C) can use the XMM registers.
    ; CR0: clear EM (bit 2), set MP (bit 1). CR4: set OSFXSR (bit 9) and
    ; OSXMMEXCPT (bit 10). The task switcher does not save the XMM registers,
    ; so only one task (the Forth task) may use them.
    mov rax, cr0
    and rax, ~(1 << 2)
    or rax, (1 << 1)
    mov cr0, rax
    mov rax, cr4
    or rax, (1 << 9) | (1 << 10)
    mov cr4, rax
    fninit

    call PMA_init
    ; Task stacks: 0x6000-0x6FFF (Forth) and 0x5000-0x5FFF (status bar).
    ; They must not share a 4 KiB page with code: QEMU (TCG) runs code very
    ; slowly when often-written data is in a code page (stage 1 is at 0x7C00).
    mov qword [abs stack_allocation], 0x7000
    ; Clear the screen.
    mov rax, 0x0f200f200f200f20 ; Set background color to black (0), foreground
                                ; color to white (15/f) and the character to blank space (20).
    call vga_CLS

    ; Create two tasks.
    mov rsi, Task0
    call Create_task
    mov rsi, Task1
    call Create_task

    mov qword [abs active_task_slot], 0
    mov rsp, [abs TS0 + TS.rsp]
    sti
Task0:
    ; This is a "sorta" task... We're just getting the Forth implementation running
    ; and keeping it's stack frame separate for switching to our second task that
    ; implements the status bar... i.e. Task1, below...
    jmp f64_start

Task1:
    ; print on the top line
    mov ah, (VGA_COLOR_RED << 4) | VGA_COLOR_LIGHT_BROWN
    mov r8, 1
    mov r9, 1
    mov rsi, topline_message
    call vga_print
.loop:
    mov ah, (VGA_COLOR_RED << 4) | VGA_COLOR_LIGHT_BROWN
    mov r8, 63    ; x = 63
    mov r9, 1     ; y = 1
    ; Print system timer ticks.
    mov r10, [abs systimer_ticks]
    call vga_print_hex
    ; Print stack depth
    mov r10, [abs var_S0]
    sub r10, [abs cur_dsp]
    shr r10, 3                  ; Exact Forth Data Stack depth (0 when empty!)
    mov ah, (VGA_COLOR_RED << 4) | VGA_COLOR_LIGHT_BROWN
    mov r8, 8   ; x = 8
    mov r9, 1    ; y = 1
    call vga_print_int
    ; Print free cells
    mov r10, F64_DATA_END
    sub r10, [abs var_HERE]
    shr r10, 3 ; (F64_DATA_END - HERE) / 8
    mov ah, (VGA_COLOR_RED << 4) | VGA_COLOR_LIGHT_BROWN
    mov r8, 18   ; x = 18
    mov r9, 1    ; y = 1
    call vga_print_int
    ; yield our remaining time slice..
    ; using hlt here would cause there to be a lot of "stuttering" as we wait for
    ; the remainder of the time slice to run out...
    call Yield_task
    jmp Task1.loop

%include "kernel/f64_baremetal.nasm"
