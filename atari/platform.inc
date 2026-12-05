; platform.inc - f64OS platform layer: entry, VGA mode 13h, PIT, keyboard
; scancodes, Sound Blaster 16, frame pacing and the exit to Forth.
;
; The VGA text mode state (registers, font, screen, palette) is saved at
; start and put back at exit, as in the DOOM port.

VGA_AC_INDEX    equ 0x3C0
VGA_AC_READ     equ 0x3C1
VGA_MISC_WRITE  equ 0x3C2
VGA_SEQ_INDEX   equ 0x3C4
VGA_SEQ_DATA    equ 0x3C5
VGA_DAC_RINDEX  equ 0x3C7
VGA_DAC_WINDEX  equ 0x3C8
VGA_DAC_DATA    equ 0x3C9
VGA_MISC_READ   equ 0x3CC
VGA_GC_INDEX    equ 0x3CE
VGA_GC_DATA     equ 0x3CF
VGA_CRTC_INDEX  equ 0x3D4
VGA_CRTC_DATA   equ 0x3D5
VGA_INSTAT_READ equ 0x3DA

VGA_GRAPHICS    equ 0xA0000
VGA_TEXT        equ 0xB8000
TEXT_BYTES      equ 80 * 25 * 2
FONT_BYTES      equ 256 * 32

FRAME_US        equ 16688       ; 59.92 Hz (NTSC)
KQ_SIZE         equ 64          ; key event queue (power of 2)
KQ_GAP          equ 3           ; frames between two key presses

SB_BASE         equ 0x220
SB_RESET        equ SB_BASE + 0x6
SB_READ         equ SB_BASE + 0xA
SB_WRITE        equ SB_BASE + 0xC
SB_STATUS       equ SB_BASE + 0xE
SB_IRQ          equ 5
SB_VECTOR       equ 0x20 + SB_IRQ
SB_RING         equ 16384
SB_HALF         equ 8192

section .bss
alignb 8
boot_ptr:       resq 1
ksvc:           resq 1
deadline_us:    resq 1
sb_ring:        resq 1
saved_idt:      resb 16
error_msg:      resq 1
work_t0:        resq 1
work_ms:        resq 1
scan_rpos:      resb 1
sb_ok:          resb 1
saved_pic:      resb 1
irq_installed:  resb 1
quit_req:       resb 1
paused:         resb 1
scan_e0:        resb 1
scan_e1:        resb 1
kq_head:        resb 1
kq_tail:        resb 1
alignb 4
kq_gap:         resd 1
kq_buf:         resw KQ_SIZE
sb_wr:          resd 1          ; DMA ring write offset
audio_rpos:     resd 1          ; read offset in audio_ring
osd_timer:      resd 1          ; frames to show the message
osd_text:       resb 48
saved_regs:     resb 64         ; misc, seq[5], crtc[25], gc[9], ac[21]
saved_text:     resb TEXT_BYTES
saved_font:     resb FONT_BYTES
saved_dac:      resb 768
section .text

; Standard VGA mode 13h registers: misc, seq[5], crtc[25], gc[9], ac[21]
mode13h_regs:
    db 0x63
    db 0x03, 0x01, 0x0F, 0x00, 0x0E
    db 0x5F, 0x4F, 0x50, 0x82, 0x54, 0x80, 0xBF, 0x1F, 0x00, 0x41, 0x00, 0x00
    db 0x00, 0x00, 0x00, 0x00, 0x9C, 0x0E, 0x8F, 0x28, 0x40, 0x96, 0xB9, 0xA3
    db 0xFF
    db 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x05, 0x0F, 0xFF
    db 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B
    db 0x0C, 0x0D, 0x0E, 0x0F, 0x41, 0x00, 0x0F, 0x00, 0x00

REG_MISC equ 0
REG_SEQ  equ 1
REG_CRTC equ 6
REG_GC   equ 31
REG_AC   equ 40

%include "palette.inc"

; ---- port helpers ---------------------------------------------------------------

%macro OUTB 2                   ; port, value (al is used)
    mov dx, %1
    mov al, %2
    out dx, al
%endmacro

; idx_write: dx = index port, cl = index, ch = value
idx_write:
    mov al, cl
    out dx, al
    inc dx
    mov al, ch
    out dx, al
    dec dx
    ret

; idx_read: dx = index port, cl = index -> al
idx_read:
    mov al, cl
    out dx, al
    inc dx
    in al, dx
    dec dx
    ret

; ---- VGA ---------------------------------------------------------------------------

vga_read_regs:                  ; rdi = buffer (64 bytes)
    mov dx, VGA_MISC_READ
    in al, dx
    mov [rdi + REG_MISC], al
    mov dx, VGA_SEQ_INDEX
    xor ecx, ecx
.seq:
    call idx_read
    mov [rdi + REG_SEQ + rcx], al
    inc cl
    cmp cl, 5
    jb .seq
    mov dx, VGA_CRTC_INDEX
    xor ecx, ecx
.crtc:
    call idx_read
    mov [rdi + REG_CRTC + rcx], al
    inc cl
    cmp cl, 25
    jb .crtc
    mov dx, VGA_GC_INDEX
    xor ecx, ecx
.gc:
    call idx_read
    mov [rdi + REG_GC + rcx], al
    inc cl
    cmp cl, 9
    jb .gc
    xor ecx, ecx
.ac:
    mov dx, VGA_INSTAT_READ
    in al, dx
    mov dx, VGA_AC_INDEX
    mov al, cl
    out dx, al
    mov dx, VGA_AC_READ
    in al, dx
    mov [rdi + REG_AC + rcx], al
    inc cl
    cmp cl, 21
    jb .ac
    mov dx, VGA_INSTAT_READ
    in al, dx
    OUTB VGA_AC_INDEX, 0x20
    ret

vga_write_regs:                 ; rsi = buffer
    mov dx, VGA_MISC_WRITE
    mov al, [rsi + REG_MISC]
    out dx, al
    mov dx, VGA_SEQ_INDEX
    xor ecx, ecx
.seq:
    mov ch, [rsi + REG_SEQ + rcx]
    call idx_write
    xor ch, ch
    inc cl
    cmp cl, 5
    jb .seq
    ; unlock CRTC 0-7
    mov dx, VGA_CRTC_INDEX
    mov cl, 0x03
    call idx_read
    or al, 0x80
    mov ch, al
    call idx_write
    mov cl, 0x11
    call idx_read
    and al, 0x7F
    mov ch, al
    call idx_write
    xor ecx, ecx
.crtc:
    mov ch, [rsi + REG_CRTC + rcx]
    cmp cl, 0x03
    jne .c11
    or ch, 0x80
.c11:
    cmp cl, 0x11
    jne .cw
    and ch, 0x7F
.cw:
    call idx_write
    xor ch, ch
    inc cl
    cmp cl, 25
    jb .crtc
    mov dx, VGA_GC_INDEX
    xor ecx, ecx
.gc:
    mov ch, [rsi + REG_GC + rcx]
    call idx_write
    xor ch, ch
    inc cl
    cmp cl, 9
    jb .gc
    xor ecx, ecx
.ac:
    mov dx, VGA_INSTAT_READ
    in al, dx
    mov dx, VGA_AC_INDEX
    mov al, cl
    out dx, al
    mov al, [rsi + REG_AC + rcx]
    out dx, al
    inc cl
    cmp cl, 21
    jb .ac
    mov dx, VGA_INSTAT_READ
    in al, dx
    OUTB VGA_AC_INDEX, 0x20
    ret

; Flat access to plane 2 (the font) at 0xA0000.
vga_plane2:
    mov dx, VGA_SEQ_INDEX
    mov cx, 0x0402
    call idx_write
    mov cx, 0x0704
    call idx_write
    mov dx, VGA_GC_INDEX
    mov cx, 0x0204
    call idx_write
    mov cx, 0x0005
    call idx_write
    mov cx, 0x0406
    call idx_write
    ret

vga_plane_restore:
    lea rsi, [saved_regs]
    mov dx, VGA_SEQ_INDEX
    mov cl, 2
    mov ch, [rsi + REG_SEQ + 2]
    call idx_write
    mov cl, 4
    mov ch, [rsi + REG_SEQ + 4]
    call idx_write
    mov dx, VGA_GC_INDEX
    mov cl, 4
    mov ch, [rsi + REG_GC + 4]
    call idx_write
    mov cl, 5
    mov ch, [rsi + REG_GC + 5]
    call idx_write
    mov cl, 6
    mov ch, [rsi + REG_GC + 6]
    call idx_write
    ret

vga_save_text:
    lea rdi, [saved_regs]
    call vga_read_regs
    mov rsi, VGA_TEXT
    lea rdi, [saved_text]
    mov ecx, TEXT_BYTES
    rep movsb
    OUTB VGA_DAC_RINDEX, 0
    mov dx, VGA_DAC_DATA
    lea rdi, [saved_dac]
    mov ecx, 768
.dac:
    in al, dx
    stosb
    dec ecx
    jnz .dac
    call vga_plane2
    mov rsi, VGA_GRAPHICS
    lea rdi, [saved_font]
    mov ecx, FONT_BYTES
    rep movsb
    call vga_plane_restore
    ret

vga_restore_text:
    lea rsi, [saved_regs]
    call vga_write_regs
    call vga_plane2
    lea rsi, [saved_font]
    mov rdi, VGA_GRAPHICS
    mov ecx, FONT_BYTES
    rep movsb
    call vga_plane_restore
    OUTB VGA_DAC_WINDEX, 0
    mov dx, VGA_DAC_DATA
    lea rsi, [saved_dac]
    mov ecx, 768
.dac:
    lodsb
    out dx, al
    dec ecx
    jnz .dac
    lea rsi, [saved_text]
    mov rdi, VGA_TEXT
    mov ecx, TEXT_BYTES
    rep movsb
    ret

vga_graphics:
    lea rsi, [mode13h_regs]
    call vga_write_regs
    mov rdi, VGA_GRAPHICS
    mov ecx, SCREEN_W * SCREEN_H
    xor eax, eax
    rep stosb
    OUTB VGA_DAC_WINDEX, 0
    mov dx, VGA_DAC_DATA
    lea rsi, [atari_palette]
    mov ecx, 768
.dac:
    lodsb
    out dx, al
    dec ecx
    jnz .dac
    ret

; ---- PIT -----------------------------------------------------------------------------

pit_set_hz:                     ; ecx = Hz, 0 = BIOS rate
    xor eax, eax
    test ecx, ecx
    jz .set
    mov eax, 1193182
    xor edx, edx
    div ecx
.set:
    mov ecx, eax
    OUTB 0x43, 0x36
    mov al, cl
    out 0x40, al
    mov al, ch
    out 0x40, al
    ret

ticks_ms:                       ; rax = kernel ticks (1 ms each while we run)
    mov rax, [ksvc]
    mov rax, [rax + KSVC_TICKS]
    mov rax, [rax]
    ret

; ---- keyboard ---------------------------------------------------------------------------

; Next raw scancode -> eax, or -1.
scan_next:
    mov rdx, [ksvc]
    mov rcx, [rdx + KSVC_SCAN_WPOS]
    mov al, [rcx]
    cmp al, [scan_rpos]
    je .none
    mov rcx, [rdx + KSVC_SCAN_RING]
    movzx eax, byte [scan_rpos]
    inc byte [scan_rpos]
    movzx eax, byte [rcx + rax]
    ret
.none:
    mov eax, -1
    ret

keyboard_flush:
    mov rdx, [ksvc]
    mov rcx, [rdx + KSVC_KBD_WPOS]
    mov al, [rcx]
    mov rcx, [rdx + KSVC_KBD_RPOS]
    mov [rcx], al
    mov rcx, [rdx + KSVC_SCAN_WPOS]
    mov al, [rcx]
    mov [scan_rpos], al
    ret

; Read all new scancodes and give them to the machine.
keyboard_poll:
    push rbx
    inc dword [kq_gap]
.loop:
    call scan_next
    cmp eax, -1
    je .done
    cmp eax, 0xE0
    jne .not_e0
    mov byte [scan_e0], 1
    jmp .loop
.not_e0:
    cmp eax, 0xE1
    jne .not_e1
    mov byte [scan_e1], 2
    jmp .loop
.not_e1:
    cmp byte [scan_e1], 0
    je .normal
    dec byte [scan_e1]
    jnz .loop
    ; Pause (E1 1D 45): make code toggles pause
    cmp eax, 0x45
    jne .loop
    xor byte [paused], 1
    jmp .loop
.normal:
    mov ecx, eax
    and ecx, 0x7F               ; code
    xor edx, edx
    test eax, 0x80
    setnz dl                    ; release
    movzx edi, byte [scan_e0]
    mov byte [scan_e0], 0
    ; queue the event: bits 0-6 code, bit 7 E0, bit 8 release
    shl edi, 7
    or ecx, edi
    shl edx, 8
    or ecx, edx
    movzx eax, byte [kq_tail]
    lea edx, [rax + 1]
    and edx, KQ_SIZE - 1
    cmp dl, [kq_head]
    je .loop                    ; queue full: drop the event
    mov [kq_buf + rax*2], cx
    mov [kq_tail], dl
    jmp .loop
.done:
    ; Give the machine the queued events. A key press must stay down for
    ; at least one frame, and the OS must read it before the next one, so
    ; let through one press each KQ_GAP frames.
.drain:
    movzx eax, byte [kq_head]
    cmp al, [kq_tail]
    je .empty
    movzx ecx, word [kq_buf + rax*2]
    test ecx, 0x100
    jnz .take
    cmp dword [kq_gap], KQ_GAP
    jb .empty
.take:
    inc eax
    and eax, KQ_SIZE - 1
    mov [kq_head], al
    mov ebx, ecx
    mov edx, ecx
    shr edx, 8                  ; release
    mov edi, ecx
    shr edi, 7
    and edi, 1                  ; E0
    and ecx, 0x7F
    call key_event              ; ecx = code, edi = E0 flag, edx = release
    test ebx, 0x100
    jnz .drain
    mov dword [kq_gap], 0       ; a press: stop for this frame
.empty:
    pop rbx
    ret

; ---- Sound Blaster 16 ---------------------------------------------------------------

io_delay:
    out 0x80, al
    ret

dsp_write:                      ; cl = value. eax = 1 if done.
    mov r8d, 100000
.l:
    mov dx, SB_WRITE
    in al, dx
    test al, 0x80
    jz .w
    dec r8d
    jnz .l
    xor eax, eax
    ret
.w:
    mov al, cl
    out dx, al
    mov eax, 1
    ret

dsp_read:                       ; eax = value or -1
    mov r8d, 100000
.l:
    mov dx, SB_STATUS
    in al, dx
    test al, 0x80
    jnz .r
    dec r8d
    jnz .l
    mov eax, -1
    ret
.r:
    mov dx, SB_READ
    in al, dx
    movzx eax, al
    ret

dsp_reset:                      ; eax = 1 if a DSP answers
    OUTB SB_RESET, 1
    mov ecx, 10
.d:
    call io_delay
    dec ecx
    jnz .d
    OUTB SB_RESET, 0
    mov r9d, 1000
.w:
    call dsp_read
    cmp eax, 0xAA
    je .ok
    dec r9d
    jnz .w
    xor eax, eax
    ret
.ok:
    mov eax, 1
    ret

; IRQ 5: acknowledge the DSP, fill the ring half that just played with
; silence, so a stall does not repeat old audio.
sb16_isr:
    push rax
    push rcx
    push rdx
    push rdi
    mov dx, SB_STATUS
    in al, dx
    xor eax, eax
    out 0x0C, al
    in al, 0x02
    mov cl, al
    in al, 0x02
    mov ch, al
    movzx ecx, cx
    xor edi, edi
    cmp ecx, SB_HALF
    jae .h
    mov edi, SB_HALF
.h:
    add rdi, [sb_ring]
    mov ecx, SB_HALF
    mov al, 0x80
    cld
    rep stosb
    mov al, 0x20
    out 0x20, al
    pop rdi
    pop rdx
    pop rcx
    pop rax
    iretq

idt_set:                        ; ecx = vector, rsi = new 16-byte entry, rdi = save (or 0)
    sub rsp, 16
    sidt [rsp]
    mov rdx, [rsp + 2]
    add rsp, 16
    shl ecx, 4
    add rdx, rcx
    pushfq
    cli
    test rdi, rdi
    jz .nosave
    mov rax, [rdx]
    mov [rdi], rax
    mov rax, [rdx + 8]
    mov [rdi + 8], rax
.nosave:
    mov rax, [rsi]
    mov [rdx], rax
    mov rax, [rsi + 8]
    mov [rdx + 8], rax
    popfq
    ret

sb_irq_install:
    sub rsp, 16
    lea rax, [sb16_isr]
    mov [rsp], ax               ; offset 0-15
    mov cx, cs
    mov [rsp + 2], cx
    mov byte [rsp + 4], 0
    mov byte [rsp + 5], 0x8E    ; present, interrupt gate
    shr rax, 16
    mov [rsp + 6], ax
    shr rax, 16
    mov [rsp + 8], eax
    mov dword [rsp + 12], 0
    mov ecx, SB_VECTOR
    mov rsi, rsp
    lea rdi, [saved_idt]
    call idt_set
    add rsp, 16
    in al, 0x21
    mov [saved_pic], al
    and al, ~(1 << SB_IRQ) & 0xFF
    out 0x21, al
    mov byte [irq_installed], 1
    ret

sb_irq_remove:
    cmp byte [irq_installed], 0
    je .ret
    in al, 0x21
    or al, 1 << SB_IRQ
    out 0x21, al
    mov ecx, SB_VECTOR
    lea rsi, [saved_idt]
    xor edi, edi
    call idt_set
    mov al, [saved_pic]
    out 0x21, al
    mov byte [irq_installed], 0
.ret:
    ret

sb_init:
    mov rax, [boot_ptr]
    test qword [rax + BOOT_FLAGS], 4
    jnz .ret
    mov rdx, [rax + BOOT_DMA]
    test rdx, rdx
    jz .ret
    test edx, 0xFFFF
    jnz .ret
    lea rcx, [rdx + SB_RING]
    cmp rcx, 0x1000000
    ja .ret
    mov [sb_ring], rdx
    call dsp_reset
    test eax, eax
    jz .ret
    mov cl, 0xE1
    call dsp_write
    call dsp_read
    cmp eax, 4
    jb .ret
    call dsp_read
    mov rdi, [sb_ring]
    mov ecx, SB_RING
    mov al, 0x80
    rep stosb
    call sb_irq_install
    ; DMA channel 1: single, auto-init, read
    OUTB 0x0A, 0x05
    OUTB 0x0C, 0x00
    OUTB 0x0B, 0x59
    mov rcx, [sb_ring]
    mov al, cl
    out 0x02, al
    mov al, ch
    out 0x02, al
    shr ecx, 16
    mov al, cl
    out 0x83, al
    mov al, (SB_RING - 1) & 0xFF
    out 0x03, al
    mov al, (SB_RING - 1) >> 8
    out 0x03, al
    OUTB 0x0A, 0x01
    ; output rate, speaker on, 8-bit mono auto-init
    mov cl, 0x41
    call dsp_write
    mov cl, AUDIO_HZ >> 8
    call dsp_write
    mov cl, AUDIO_HZ & 0xFF
    call dsp_write
    mov cl, 0xD1
    call dsp_write
    mov cl, 0xC6
    call dsp_write
    mov cl, 0x00                ; mono, unsigned
    call dsp_write
    mov cl, (SB_HALF - 1) & 0xFF
    call dsp_write
    mov cl, (SB_HALF - 1) >> 8
    call dsp_write
    mov byte [sb_ok], 1
    mov dword [sb_wr], 2048
    mov eax, [audio_wpos]
    mov [audio_rpos], eax
.ret:
    ret

AUDIO_HZ equ 15700

sb_shutdown:
    cmp byte [sb_ok], 0
    je .ret
    mov cl, 0xDA
    call dsp_write
    mov cl, 0xD3
    call dsp_write
    OUTB 0x0A, 0x05
    call sb_irq_remove
    call dsp_reset
    mov byte [sb_ok], 0
.ret:
    ret

sb_dma_pos:                     ; eax = play offset in the ring
    pushfq
    cli
    xor eax, eax
    out 0x0C, al
    in al, 0x02
    mov cl, al
    in al, 0x02
    mov ch, al
    popfq
    movzx eax, cx
    and eax, SB_RING - 1
    ret

; Copy the new samples into the DMA ring a little ahead of the play position.
sb_pump:
    cmp byte [sb_ok], 0
    jne .on
    mov eax, [audio_wpos]
    mov [audio_rpos], eax
    ret
.on:
    call sb_dma_pos
    mov r9d, eax                ; play
    mov eax, [sb_wr]
    sub eax, r9d
    and eax, SB_RING - 1        ; lag
    cmp eax, 6000
    jb .lag_ok
    ; behind the DMA, or too far ahead: start again near the play position
    lea eax, [r9 + 1600]
    and eax, SB_RING - 1
    mov [sb_wr], eax
    mov eax, 1600
.lag_ok:
    mov r10d, eax
    mov ecx, [audio_rpos]
    mov rdi, [sb_ring]
    mov edx, [sb_wr]
.copy:
    cmp ecx, [audio_wpos]
    je .done
    cmp r10d, 4000              ; enough lead: drop the rest
    jae .drop
    mov al, [audio_ring + rcx]
    mov [rdi + rdx], al
    inc edx
    and edx, SB_RING - 1
    inc r10d
    inc ecx
    and ecx, AUDIO_RING_MASK
    jmp .copy
.drop:
    mov ecx, [audio_wpos]
.done:
    mov [audio_rpos], ecx
    mov [sb_wr], edx
    ret

; ---- on-screen message --------------------------------------------------------------

; Show the zero-terminated string at rsi for 2 seconds.
osd_message:
    lea rdi, [osd_text]
    mov ecx, 40
.l:
    lodsb
    stosb
    test al, al
    jz .end
    dec ecx
    jnz .l
    mov byte [rdi], 0
.end:
    mov dword [osd_timer], 120
    ret

; Draw osd_text on rows 0-7 of VGA memory with the OS font ($E000).
osd_draw:
    cmp dword [osd_timer], 0
    je .ret
    dec dword [osd_timer]
    mov rdi, VGA_GRAPHICS
    mov ecx, SCREEN_W * 10
    mov al, 0x00
    rep stosb
    lea rsi, [osd_text]
    xor r8d, r8d                ; column
.ch:
    movzx eax, byte [rsi + r8]
    test eax, eax
    jz .ret
    cmp r8d, 40
    jae .ret
    ; ATASCII -> internal character code
    cmp eax, 0x20
    jb .i40
    cmp eax, 0x60
    jb .i20
    jmp .icode
.i40:
    add eax, 0x40
    jmp .icode
.i20:
    sub eax, 0x20
.icode:
    shl eax, 3
    lea r9, [os_rom + 0x2000]
    add r9, rax                 ; glyph
    mov edi, r8d
    shl edi, 3
    add edi, SCREEN_W + VGA_GRAPHICS
    xor r10d, r10d              ; row
.row:
    mov al, [r9 + r10]
    mov ecx, 8
.px:
    mov dl, 0x00
    shl al, 1
    jnc .bg
    mov dl, 0x0E
.bg:
    mov [rdi], dl
    inc edi
    dec ecx
    jnz .px
    add edi, SCREEN_W - 8
    inc r10d
    cmp r10d, 8
    jb .row
    inc r8d
    jmp .ch
.ret:
    ret

; ---- serial port debug output (COM1) -----------------------------------------------

dbg_putc:                       ; al = char
    push rdx
    push rax
.w:
    mov dx, 0x3FD
    in al, dx
    test al, 0x20
    jz .w
    pop rax
    mov dx, 0x3F8
    out dx, al
    pop rdx
    ret

dbg_puts:                       ; rsi = zero-terminated string
    push rax
    push rsi
.l:
    lodsb
    test al, al
    jz .e
    call dbg_putc
    jmp .l
.e:
    pop rsi
    pop rax
    ret

dbg_hex:                        ; eax = value, ecx = digits
    push rax
    push rcx
    push rdx
    mov edx, eax
.l:
    mov eax, edx
    lea r8d, [rcx*4 - 4]
    push rcx
    mov ecx, r8d
    shr eax, cl
    pop rcx
    and eax, 15
    add al, '0'
    cmp al, '9'
    jbe .p
    add al, 7
.p:
    call dbg_putc
    dec ecx
    jnz .l
    pop rdx
    pop rcx
    pop rax
    ret

; ---- entry -------------------------------------------------------------------------------

atari_main:
    cld
    mov r12, rdi                ; boot block
    ; clear the work memory
    mov rdi, WORK_BASE
    mov rcx, work_end - WORK_BASE
    xor eax, eax
    rep stosb
    mov [boot_ptr], r12
    cmp qword [r12 + BOOT_VERSION], 1
    jne .bad_version
    lea rax, [code_end]
    cmp rax, WORK_BASE
    ja .too_big
    mov rax, [r12 + BOOT_KSVC]
    mov [ksvc], rax

    call poly_init
    call prio_build
    call machine_init           ; rax = 0 or error message
    test rax, rax
    jnz .ret

    lea rsi, [msg_atari_dbg]
    call dbg_puts

    call vga_save_text
    call vga_graphics
    mov ecx, 1000
    call pit_set_hz
    call keyboard_flush
    call sb_init
    call ticks_ms
    imul rax, rax, 1000
    mov [deadline_us], rax
    call machine_cold_boot
    lea rsi, [msg_help]
    call osd_message

.frame:
    call keyboard_poll
    cmp byte [quit_req], 0
    jne .exit
    cmp byte [paused], 0
    jne .pause
%ifdef PERFDEBUG
    call ticks_ms
    mov [work_t0], rax
%endif
    call machine_frame_input
    call machine_run_frame
    call sb_pump
%ifdef PERFDEBUG
    call ticks_ms
    sub rax, [work_t0]
    add [work_ms], rax
    mov eax, [frame_count]
    xor edx, edx
    mov ecx, 300
    div ecx
    test edx, edx
    jnz .nodbg
    lea rsi, [msg_work]
    call dbg_puts
    mov eax, [work_ms]
    mov ecx, 5
    call dbg_hex
    mov al, 13
    call dbg_putc
    mov al, 10
    call dbg_putc
    mov qword [work_ms], 0
.nodbg:
%endif
    ; show the frame
    lea rsi, [framebuf]
    mov rdi, VGA_GRAPHICS
    mov ecx, SCREEN_W * SCREEN_H / 8
    rep movsq
    call osd_draw
    jmp .pace
.pause:
    call sb_pump
.pace:
    ; wait for the next frame time; resynchronize after a long delay
    add qword [deadline_us], FRAME_US
.wait:
    call ticks_ms
    imul rax, rax, 1000
    mov rdx, [deadline_us]
    cmp rax, rdx
    jae .late
    sti
    hlt
    jmp .wait
.late:
    sub rax, rdx
    cmp rax, 100000
    jb .frame
    call ticks_ms
    imul rax, rax, 1000
    mov [deadline_us], rax
    jmp .frame

.exit:
    call sb_shutdown
    xor ecx, ecx
    call pit_set_hz
    call vga_restore_text
    call keyboard_flush
    xor eax, eax
.ret:
    ret
.bad_version:
    lea rax, [msg_bad_version]
    ret
.too_big:
    lea rax, [msg_too_big]
    ret

msg_bad_version: db "ATARI: boot block version is not 1.", 0
msg_too_big:     db "ATARI: atari.bin is too large.", 0
msg_atari_dbg:   db "atari.bin started", 13, 10, 0
msg_work:        db "ms per 300 frames (hex): ", 0
msg_help:        db "F2 OPT F3 SEL F4 START F5 RESET F12 QUIT", 0
