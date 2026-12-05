; antic.inc - ANTIC (display list, playfield, DMA) and GTIA (colors, players
; and missiles, priority, collisions).
;
; Each scanline:
;   antic_begin_line  reads the display list and the playfield data, does
;                     the player/missile DMA, makes the list of free CPU
;                     cycles (line_free_x) and sets nmi_due for DLI and VBI.
;   cpu_run_line      runs the CPU. GTIA writes go into a log with their
;                     color clock position.
;   antic_end_line    draws the players and missiles, finds collisions and
;                     priority, and writes the line to the frame buffer. It
;                     applies the logged writes at their position, so a
;                     color change in the middle of a line shows correctly.
;
; Horizontal positions are in color clocks (cc). The normal playfield is
; cc 0x30-0xCF: 160 cc, 320 hi-res pixels, which is the screen width.

PF_BAK  equ 0
PF_0    equ 1
PF_1    equ 2
PF_2    equ 3
PF_3    equ 4

CC_FIRST equ 0x20
CC_LAST  equ 0xE0

; GTIA write registers
G_HPOSP0 equ 0x00
G_HPOSM0 equ 0x04
G_SIZEP0 equ 0x08
G_SIZEM  equ 0x0C
G_GRAFP0 equ 0x0D
G_GRAFM  equ 0x11
G_COLPM0 equ 0x12
G_COLPF0 equ 0x16
G_COLPF1 equ 0x17
G_COLPF2 equ 0x18
G_COLPF3 equ 0x19
G_COLBK  equ 0x1A
G_PRIOR  equ 0x1B
G_VDELAY equ 0x1C
G_GRACTL equ 0x1D
G_HITCLR equ 0x1E
G_CONSOL equ 0x1F

LOG_MAX equ 256

section .bss
alignb 16
line_free_x:    resb 128        ; free CPU cycles of this line, ascending
line_occ:       resb 128        ; 1 = cycle taken by DMA
line_nfree:     resd 1
line_idx105:    resd 1          ; index of the first free cycle >= 105
cur_line:       resd 1
nmi_type:       resd 1          ; 1 = DLI, 2 = VBI

; ANTIC registers and state
dmactl:         resb 1
chactl:         resb 1
hscrol:         resb 1
vscrol:         resb 1
pmbase:         resb 1
chbase:         resb 1
nmien:          resb 1
nmist:          resb 1
dlist:          resd 1          ; display list counter
msc:            resd 1          ; memory scan counter
ml_mode:        resd 1          ; mode of the current mode line (0 = blank)
ml_row:         resd 1          ; row counter (0-15)
ml_left:        resd 1          ; scanlines left in this mode line
ml_dli:         resb 1
ml_hs:          resb 1          ; HSCROL on for this mode line
ml_first:       resb 1          ; 1 = first scanline of the mode line
prev_vs:        resb 1
jvb_wait:       resb 1
ml_new:         resb 1          ; an instruction was read this line
ml_lms:         resb 1          ; the instruction had an address
line_hires:     resb 1          ; 1 = modes 2, 3, F
ml_bytes:       resd 1          ; bytes of playfield data per mode line
line_ds:        resd 1          ; cc of the first data byte
line_ws:        resd 1          ; playfield window start (cc)
line_we:        resd 1          ; playfield window end (cc)
ml_buf:         resb 64         ; character names or bitmap bytes

; GTIA state
gtia_w:         resb 32         ; write registers, indexed by register number
coll:           resb 16         ; M0PF-M3PF, P0PF-P3PF, M0PL-M3PL, P0PL-P3PL

log_x:          resb LOG_MAX
log_reg:        resb LOG_MAX
log_val:        resb LOG_MAX
log_count:      resd 1

alignb 16
pf:             resb 512        ; playfield value per cc (PF_BAK..PF_3)
hr:             resb 512        ; hi-res: 2 bits per cc (left, right)
objs:           resb 512        ; P0-P3 bits 0-3, M0-M3 bits 4-7
lb:             resb 512        ; output line: 2 pixels per cc
prio_tab:       resw 8192       ; priority selection masks (see prio_build)

alignb 16
framebuf:       resb SCREEN_W * SCREEN_H
section .text

mode_rows:      db 0,1,8,10,8,16,8,16,8,4,4,2,1,2,1,1
mode_bytes:     ; [width 0..3][mode]
    db 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
    db 0,0,32,32,32,32,16,16,8,8,16,16,16,32,32,32
    db 0,0,40,40,40,40,20,20,10,10,20,20,20,40,40,40
    db 0,0,48,48,48,48,24,24,12,12,24,24,24,48,48,48
mode_ccpb:      db 0,0,4,4,4,4,8,8,16,16,8,8,8,4,4,4
width_start:    db 0, 0x40, 0x30, 0x20
width_end:      db 0, 0xC0, 0xD0, 0xE0
size_width:     db 1, 2, 1, 4
pf_color_reg:   db G_COLBK, G_COLPF0, G_COLPF1, G_COLPF2, G_COLPF3
gtia10_reg:     db G_COLPM0, G_COLPM0+1, G_COLPM0+2, G_COLPM0+3
                db G_COLPF0, G_COLPF1, G_COLPF2, G_COLPF3
                db G_COLBK, G_COLBK, G_COLBK, G_COLBK
                db G_COLPF0, G_COLPF1, G_COLPF2, G_COLPF3

; ---- reset ------------------------------------------------------------------

video_reset:
    push rdi
    push rcx
    xor eax, eax
    mov [dmactl], al
    mov [chactl], al
    mov [hscrol], al
    mov [vscrol], al
    mov [pmbase], al
    mov [chbase], al
    mov [nmien], al
    mov [nmist], al
    mov [dlist], eax
    mov [msc], eax
    mov [ml_mode], eax
    mov [ml_left], eax
    mov [ml_row], eax
    mov [prev_vs], al
    mov [jvb_wait], al
    lea rdi, [gtia_w]
    mov ecx, 32 + 16
    rep stosb
    mov [log_count], eax
    pop rcx
    pop rdi
    ret

; ---- register access ------------------------------------------------------------

antic_read_reg:                 ; edx = register -> al
    cmp edx, 0x0B
    je .vcount
    cmp edx, 0x0F
    je .nmist
    cmp edx, 0x0C
    je .pen
    cmp edx, 0x0D
    je .pen
    mov al, 0xFF
    ret
.vcount:
    mov eax, [cur_line]
    shr eax, 1
    ret
.nmist:
    mov al, [nmist]
    or al, 0x1F
    ret
.pen:
    xor eax, eax
    ret

antic_write_reg:                ; edx = register, al = value
    cmp edx, 0x0F
    ja .ret
    jmp [.tab + rdx*8]
.tab:
    dq .dmactl, .chactl, .dll, .dlh, .hscrol, .vscrol, .ret, .pmbase
    dq .ret, .chbase, .wsync, .ret, .ret, .ret, .nmien, .nmires
.dmactl:
    mov [dmactl], al
    ret
.chactl:
    mov [chactl], al
    ret
.dll:
    mov [dlist], al
    ret
.dlh:
    mov [dlist + 1], al
    ret
.hscrol:
    and al, 0x0F
    mov [hscrol], al
    ret
.vscrol:
    and al, 0x0F
    mov [vscrol], al
    ret
.pmbase:
    mov [pmbase], al
    ret
.chbase:
    mov [chbase], al
    ret
.wsync:
    mov byte [wsync_req], 1
    ret
.nmien:
    mov [nmien], al
    ret
.nmires:
    mov byte [nmist], 0
.ret:
    ret

; Called by the CPU at cycle 8 when nmi_due is set. eax = 1 to start the NMI.
antic_fire_nmi:
    cmp dword [nmi_type], 3
    je .reset
    cmp dword [nmi_type], 2
    je .vbi
    mov al, [nmist]
    or al, 0x80
    and al, ~0x40 & 0xFF
    mov [nmist], al
    movzx eax, byte [nmien]
    shr eax, 7
    ret
.vbi:
    mov al, [nmist]
    or al, 0x40
    and al, ~0x80 & 0xFF
    mov [nmist], al
    movzx eax, byte [nmien]
    shr eax, 6
    and eax, 1
    ret
.reset:
    mov eax, 1                  ; RESET key (400/800): NMIST bit 5 is set
    ret

gtia_read:                      ; edx = register 0-1F -> al
    cmp edx, 0x10
    jb .coll
    cmp edx, 0x14
    jb .trig
    je .pal
    cmp edx, G_CONSOL
    je .consol
    mov al, 0x0F
    ret
.coll:
    mov al, [coll + rdx]
    ret
.trig:
    mov al, [trig_in + rdx - 0x10]
    ret
.pal:
    mov al, 0x0F                ; NTSC
    ret
.consol:
    mov al, [consol_in]
    or al, [gtia_w + G_CONSOL]
    not al
    and al, 0x07
    ret

gtia_write:                     ; edx = register 0-1F, al = value
    cmp edx, G_HITCLR
    je .hitclr
    cmp edx, G_CONSOL
    je .consol
    cmp edx, G_VDELAY
    jae .now
    cmp edx, G_COLPM0
    jb .log
    and al, 0xFE                ; color registers have 7 bits
.log:
    mov ecx, [log_count]
    cmp ecx, LOG_MAX
    jae .now
    mov [log_reg + rcx], dl
    mov [log_val + rcx], al
    mov eax, [write_x]
    lea eax, [rax*2 + 2]
    cmp eax, 255
    jbe .xok
    mov eax, 255
.xok:
    mov [log_x + rcx], al
    inc ecx
    mov [log_count], ecx
    ret
.now:
    mov [gtia_w + rdx], al
    ret
.hitclr:
    xor eax, eax
    mov [coll], rax
    mov [coll + 8], rax
    ret
.consol:
    mov [gtia_w + G_CONSOL], al
    shr eax, 3
    and eax, 1
    jmp pokey_console_speaker

; ---- begin a scanline ----------------------------------------------------------

; Occupy cycle ecx (if it is free, else the next free cycle up to 113).
%macro OCC 1
    mov byte [line_occ + %1], 1
%endmacro

antic_begin_line:
    push rbx
    push rbp
    push rsi
    push r12
    push r13
    push r14
    push r15

    ; no DMA yet
    lea rdi, [line_occ]
    xor eax, eax
    mov ecx, 128 / 8
    rep stosq
    mov byte [line_hires], 0
    mov byte [ml_new], 0
    mov byte [ml_lms], 0
    mov byte [nmi_due], 0
    mov dword [line_ws], 0
    mov dword [line_we], 0

    ; playfield = background
    lea rdi, [pf]
    mov ecx, 512 / 8
    rep stosq
    lea rdi, [hr]
    mov ecx, 512 / 8
    rep stosq

    mov eax, [cur_line]
    cmp eax, 248
    jne .not_vbi
    mov byte [nmi_due], 1
    mov dword [nmi_type], 2
    mov byte [jvb_wait], 0
    mov dword [ml_left], 0
.not_vbi:
    cmp eax, 8
    jb .refresh
    cmp eax, 248
    jae .refresh

    ; ---- display line ----
    cmp dword [ml_left], 0
    jne .have_mode
    call antic_fetch_instruction
.have_mode:
    call antic_playfield_line
    call antic_pm_dma

    ; DLI on the last scanline of the mode line
    dec dword [ml_left]
    mov eax, [ml_row]
    inc eax
    and eax, 15
    mov [ml_row], eax
    mov byte [ml_first], 0
    cmp dword [ml_left], 0
    jne .refresh
    cmp byte [ml_dli], 0
    je .refresh
    mov byte [nmi_due], 1
    mov dword [nmi_type], 1

.refresh:
    ; nine refresh cycles from cycle 25, every 4 cycles, or later if taken
    mov ecx, 25
    mov edx, 9
.ref_loop:
    mov eax, ecx
.ref_find:
    cmp eax, CYCLES_PER_LINE
    jae .ref_next
    cmp byte [line_occ + rax], 0
    je .ref_take
    inc eax
    jmp .ref_find
.ref_take:
    mov byte [line_occ + rax], 1
.ref_next:
    add ecx, 4
    dec edx
    jnz .ref_loop

    ; list of free cycles
    xor ecx, ecx                ; cycle
    xor edx, edx                ; count
    mov dword [line_idx105], -1
.free_loop:
    cmp byte [line_occ + rcx], 0
    jne .free_next
    cmp ecx, 105
    jb .not105
    cmp dword [line_idx105], -1
    jne .not105
    mov [line_idx105], edx
.not105:
    mov [line_free_x + rdx], cl
    inc edx
.free_next:
    inc ecx
    cmp ecx, CYCLES_PER_LINE
    jb .free_loop
    mov [line_nfree], edx
    cmp dword [line_idx105], -1
    jne .have105
    mov [line_idx105], edx
.have105:

    ; WSYNC from the last line releases at cycle 105 of this line
    cmp byte [wsync_next], 0
    je .done
    mov byte [wsync_next], 0
    mov eax, [line_idx105]
    cmp [cpu_n], eax
    jae .done
    mov [cpu_n], eax
.done:
    pop r15
    pop r14
    pop r13
    pop r12
    pop rsi
    pop rbp
    pop rbx
    ret

; Read the next display list instruction.
antic_fetch_instruction:
    mov dword [ml_mode], 0
    mov dword [ml_left], 1
    mov byte [ml_dli], 0
    mov byte [ml_hs], 0
    mov byte [ml_first], 1
    mov dword [ml_row], 0
    cmp byte [jvb_wait], 0
    jne .ret
    test byte [dmactl], 0x20
    jz .ret

    mov byte [ml_new], 1
    OCC 1
    call dl_byte                ; al = instruction
    movzx ebx, al
    mov eax, ebx
    and eax, 0x80
    setnz byte [ml_dli]
    mov eax, ebx
    and eax, 0x0F
    mov [ml_mode], eax
    cmp eax, 1
    je .jump
    ja .mode
    ; blank lines
    mov eax, ebx
    shr eax, 4
    and eax, 7
    inc eax
    mov [ml_left], eax
    mov byte [prev_vs], 0
    ret
.jump:
    OCC 6
    OCC 7
    mov byte [ml_lms], 1
    call dl_byte
    movzx r8d, al
    call dl_byte
    movzx eax, al
    shl eax, 8
    or eax, r8d
    mov [dlist], eax
    mov dword [ml_mode], 0
    mov byte [prev_vs], 0
    test ebx, 0x40
    jz .ret
    mov byte [jvb_wait], 1
    ret
.mode:
    test ebx, 0x40
    jz .no_lms
    OCC 6
    OCC 7
    mov byte [ml_lms], 1
    call dl_byte
    movzx r8d, al
    call dl_byte
    movzx eax, al
    shl eax, 8
    or eax, r8d
    mov [msc], eax
.no_lms:
    test ebx, 0x10
    setnz byte [ml_hs]
    ; vertical scroll: rows start..end
    mov ecx, [ml_mode]
    movzx edx, byte [mode_rows + rcx]
    dec edx                     ; edx = end row
    xor eax, eax                ; eax = start row
    test ebx, 0x20
    jz .vs_off
    cmp byte [prev_vs], 0
    jne .vs_set
    movzx eax, byte [vscrol]
    jmp .vs_set
.vs_off:
    cmp byte [prev_vs], 0
    je .vs_set
    movzx edx, byte [vscrol]
.vs_set:
    test ebx, 0x20
    setnz byte [prev_vs]
    mov [ml_row], eax
    sub edx, eax
    and edx, 15
    inc edx
    mov [ml_left], edx

    ; read the playfield data of the mode line
    movzx eax, byte [dmactl]
    and eax, 3
    jz .no_data
    cmp byte [ml_hs], 0
    je .wf
    cmp eax, 3
    je .wf
    inc eax
.wf:
    shl eax, 4
    add eax, [ml_mode]
    movzx ecx, byte [mode_bytes + rax]
    mov [ml_bytes], ecx
    mov edx, [msc]
    xor edi, edi
.fetch:
    cmp edi, ecx
    jae .fetched
    mov eax, edx
    and eax, 0xF000
    lea r8d, [rdx + rdi]
    and r8d, 0x0FFF
    or eax, r8d
    mov r8d, eax
    shr r8d, 8
    mov r9, [amap + r8*8]
    and eax, 0xFF
    mov al, [r9 + rax]
    mov [ml_buf + rdi], al
    inc edi
    jmp .fetch
.fetched:
    ; advance the memory scan counter (12-bit wrap)
    mov eax, edx
    and eax, 0xF000
    add edx, ecx
    and edx, 0x0FFF
    or eax, edx
    mov [msc], eax
    ret
.no_data:
    mov dword [ml_bytes], 0
.ret:
    ret

; al = next display list byte (10-bit counter wrap)
dl_byte:
    mov edx, [dlist]
    mov ecx, edx
    shr ecx, 8
    mov rcx, [amap + rcx*8]
    movzx eax, dl
    mov al, [rcx + rax]
    mov ecx, edx
    and ecx, 0xFC00
    inc edx
    and edx, 0x03FF
    or edx, ecx
    mov [dlist], edx
    ret

; al = ANTIC read of address eax (no side effects). Keeps all but rax.
%macro AREAD 0
    push rcx
    mov ecx, eax
    shr ecx, 8
    and ecx, 0xFF
    mov rcx, [amap + rcx*8]
    and eax, 0xFF
    movzx eax, byte [rcx + rax]
    pop rcx
%endmacro

; Make pf/hr for this scanline and the playfield DMA cycles.
antic_playfield_line:
    mov ebx, [ml_mode]
    cmp ebx, 2
    jb .ret
    movzx ecx, byte [dmactl]
    and ecx, 3
    jz .ret
    ; window
    movzx eax, byte [width_start + rcx]
    mov [line_ws], eax
    movzx eax, byte [width_end + rcx]
    mov [line_we], eax
    ; data start
    cmp byte [ml_hs], 0
    je .ds
    cmp ecx, 3
    je .ds_hs
    inc ecx
.ds_hs:
    movzx eax, byte [width_start + rcx]
    movzx edx, byte [hscrol]
    add eax, edx
    jmp .ds_set
.ds:
    movzx eax, byte [width_start + rcx]
.ds_set:
    mov [line_ds], eax
    movzx r12d, byte [width_start + rcx]    ; r12d = fetch window start (no scroll)

    ; DMA cycles: first fetch at r12/2 - 6, one byte every ccpb/2 cycles
    movzx r13d, byte [mode_ccpb + rbx]
    shr r13d, 1                 ; r13d = cycles per byte
    shr r12d, 1
    sub r12d, 6                 ; r12d = first DMA cycle
    mov r14d, [ml_bytes]
    cmp ebx, 8
    jae .dma_bitmap
    ; character modes: names on the first line, font every line
    xor ecx, ecx
    mov eax, r12d
.dma_char:
    cmp ecx, r14d
    jae .dma_done
    cmp eax, CYCLES_PER_LINE - 1
    jae .dma_done
    cmp byte [ml_first], 0
    je .dma_font
    mov byte [line_occ + rax], 1
.dma_font:
    mov byte [line_occ + rax + 1], 1
    add eax, r13d
    inc ecx
    jmp .dma_char
.dma_bitmap:
    cmp byte [ml_first], 0
    je .dma_done
    xor ecx, ecx
    mov eax, r12d
.dma_bm:
    cmp ecx, r14d
    jae .dma_done
    cmp eax, CYCLES_PER_LINE
    jae .dma_done
    mov byte [line_occ + rax], 1
    add eax, r13d
    inc ecx
    jmp .dma_bm
.dma_done:

    ; pixels
    mov edi, [line_ds]          ; edi = cc of the current byte
    xor esi, esi                ; esi = byte index
    jmp [.mode_tab + rbx*8]
.mode_tab:
    dq .ret, .ret, .m2, .m3, .m4, .m4, .m6, .m6
    dq .m8, .m9, .ma, .mb, .mb, .md, .md, .mf

; ---- modes 2 and 3: 40 columns, hi-res text
.m2:
.m3:
    mov byte [line_hires], 1
    movzx r15d, byte [chbase]
    and r15d, 0xFC
    shl r15d, 8                 ; r15d = font base
.m2_loop:
    cmp esi, [ml_bytes]
    jae .clip
    movzx r8d, byte [ml_buf + rsi]  ; r8d = name
    mov eax, r8d
    and eax, 0x7F
    shl eax, 3
    add eax, r15d
    mov r9d, eax                ; r9d = address of the font row 0
    mov ecx, [ml_row]
    cmp ebx, 3
    je .m3_row
    and ecx, 7
    jmp .m2_reflect
.m3_row:
    ; mode 3: names $60-$7F show rows 2-9 lowered (descenders)
    mov eax, r8d
    and eax, 0x60
    cmp eax, 0x60
    je .m3_low
    cmp ecx, 8
    jae .m2_blank
    jmp .m2_reflect
.m3_low:
    cmp ecx, 2
    jb .m2_blank
    cmp ecx, 10
    jae .m2_blank
    cmp ecx, 8
    jb .m2_reflect
    sub ecx, 8
.m2_reflect:
    test byte [chactl], 4
    jz .m2_read
    xor ecx, 7
.m2_read:
    lea eax, [r9 + rcx]
    AREAD
    jmp .m2_inv
.m2_blank:
    xor eax, eax
.m2_inv:
    test r8d, 0x80
    jz .m2_put
    test byte [chactl], 1
    jz .m2_noblank
    xor eax, eax
.m2_noblank:
    test byte [chactl], 2
    jz .m2_put
    xor eax, 0xFF
.m2_put:
    call put_hires_byte
    inc esi
    add edi, 4
    jmp .m2_loop

; ---- mode F: 320 pixels, hi-res bitmap
.mf:
    mov byte [line_hires], 1
.mf_loop:
    cmp esi, [ml_bytes]
    jae .clip
    movzx eax, byte [ml_buf + rsi]
    call put_hires_byte
    inc esi
    add edi, 4
    jmp .mf_loop

; ---- modes 4 and 5: 40 columns, 4 colors per character
.m4:
    movzx r15d, byte [chbase]
    and r15d, 0xFC
    shl r15d, 8
    mov ecx, [ml_row]
    cmp ebx, 5
    jne .m4_row
    shr ecx, 1
.m4_row:
    and ecx, 7
    test byte [chactl], 4
    jz .m4_rok
    xor ecx, 7
.m4_rok:
    mov r10d, ecx               ; r10d = font row
.m4_loop:
    cmp esi, [ml_bytes]
    jae .clip
    movzx r8d, byte [ml_buf + rsi]
    mov eax, r8d
    and eax, 0x7F
    shl eax, 3
    add eax, r15d
    add eax, r10d
    AREAD
    ; 4 pixels of 2 bits, 1 cc each; value 3 = PF3 if the name has bit 7
    mov r11d, PF_2
    test r8d, 0x80
    jz .m4_c
    mov r11d, PF_3
.m4_c:
    mov ecx, 4
.m4_px:
    rol al, 2
    mov edx, eax
    and edx, 3
    cmp edx, 3
    jne .m4_set
    mov edx, r11d
.m4_set:
    mov [pf + rdi], dl
    inc edi
    dec ecx
    jnz .m4_px
    inc esi
    jmp .m4_loop

; ---- modes 6 and 7: 20 columns, 64 characters, color from bits 6-7
.m6:
    movzx r15d, byte [chbase]
    and r15d, 0xFE
    shl r15d, 8
    mov ecx, [ml_row]
    cmp ebx, 7
    jne .m6_row
    shr ecx, 1
.m6_row:
    and ecx, 7
    test byte [chactl], 4
    jz .m6_rok
    xor ecx, 7
.m6_rok:
    mov r10d, ecx
.m6_loop:
    cmp esi, [ml_bytes]
    jae .clip
    movzx r8d, byte [ml_buf + rsi]
    mov r11d, r8d
    shr r11d, 6
    inc r11d                    ; r11d = PF_0..PF_3
    mov eax, r8d
    and eax, 0x3F
    shl eax, 3
    add eax, r15d
    add eax, r10d
    AREAD
    mov ecx, 8
.m6_px:
    xor edx, edx
    shl al, 1
    jnc .m6_set
    mov edx, r11d
.m6_set:
    mov [pf + rdi], dl
    inc edi
    dec ecx
    jnz .m6_px
    inc esi
    jmp .m6_loop

; ---- 2 bits per pixel bitmaps: 8 (4 cc), A (2 cc), D and E (1 cc)
.m8:
    mov r10d, 4
    jmp .map2
.ma:
    mov r10d, 2
    jmp .map2
.md:
    mov r10d, 1
.map2:
    cmp esi, [ml_bytes]
    jae .clip
    movzx eax, byte [ml_buf + rsi]
    mov ecx, 4
.map2_px:
    rol al, 2
    mov edx, eax
    and edx, 3                  ; 0 BAK, 1 PF0, 2 PF1, 3 PF2
    mov r11d, r10d
.map2_w:
    mov [pf + rdi], dl
    inc edi
    dec r11d
    jnz .map2_w
    dec ecx
    jnz .map2_px
    inc esi
    jmp .map2

; ---- 1 bit per pixel bitmaps: 9 (2 cc), B and C (1 cc)
.m9:
    mov r10d, 2
    jmp .map1
.mb:
    mov r10d, 1
.map1:
    cmp esi, [ml_bytes]
    jae .clip
    movzx eax, byte [ml_buf + rsi]
    mov ecx, 8
.map1_px:
    xor edx, edx
    shl al, 1
    adc edx, 0                  ; 1 = PF0
    mov r11d, r10d
.map1_w:
    mov [pf + rdi], dl
    inc edi
    dec r11d
    jnz .map1_w
    dec ecx
    jnz .map1_px
    inc esi
    jmp .map1

; ---- clear everything outside the window
.clip:
    lea rdi, [pf]
    mov ecx, [line_ws]
    xor eax, eax
    rep stosb
    lea rdi, [hr]
    mov ecx, [line_ws]
    rep stosb
    mov edx, [line_we]
    lea rdi, [pf + rdx]
    mov ecx, 512
    sub ecx, edx
    rep stosb
    lea rdi, [hr + rdx]
    mov ecx, 512
    sub ecx, edx
    rep stosb
    cmp byte [line_hires], 0
    je .ret
    ; hi-res: the whole window is PF2
    mov ecx, [line_ws]
.hr_fill:
    cmp ecx, [line_we]
    jae .ret
    mov byte [pf + rcx], PF_2
    inc ecx
    jmp .hr_fill
.ret:
    ret

; Hi-res byte al at cc edi: 4 cc, 2 bits each (bit 1 = left pixel).
put_hires_byte:
    mov ecx, 4
.l:
    rol al, 2
    mov edx, eax
    and edx, 3
    mov [hr + rdi], dl
    inc edi
    dec ecx
    jnz .l
    sub edi, 4
    ret

; Player and missile DMA for this scanline.
antic_pm_dma:
    movzx eax, byte [dmactl]
    test eax, 0x0C
    jz .ret
    OCC 0
    mov r8d, [cur_line]
    movzx r9d, byte [pmbase]
    test eax, 0x10
    jz .double
    and r9d, 0xF8
    shl r9d, 8
    lea r10d, [r9 + 0x300]      ; missiles
    add r10d, r8d
    lea r11d, [r9 + 0x400]      ; player 0
    add r11d, r8d
    mov r9d, 0x100              ; player stride
    jmp .read
.double:
    and r9d, 0xFC
    shl r9d, 8
    mov ecx, r8d
    shr ecx, 1
    lea r10d, [r9 + 0x180]
    add r10d, ecx
    lea r11d, [r9 + 0x200]
    add r11d, ecx
    mov r9d, 0x80
.read:
    ; skip with VDELAY: double-line mode, even lines
    xor ebx, ebx                ; ebx = 1 if VDELAY applies on this line
    test byte [dmactl], 0x10
    jnz .nodelay
    test r8d, 1
    jnz .nodelay
    mov ebx, 1
.nodelay:
    test byte [gtia_w + G_GRACTL], 1
    jz .players
    mov eax, r10d
    AREAD
    test ebx, ebx
    jz .mset
    ; keep the old bits of each delayed missile
    movzx ecx, byte [gtia_w + G_VDELAY]
    and ecx, 0x0F
    xor edx, edx
    test ecx, 1
    jz .d1
    or edx, 0x03
.d1:
    test ecx, 2
    jz .d2
    or edx, 0x0C
.d2:
    test ecx, 4
    jz .d3
    or edx, 0x30
.d3:
    test ecx, 8
    jz .d4
    or edx, 0xC0
.d4:
    mov cl, [gtia_w + G_GRAFM]
    and cl, dl
    not dl
    and al, dl
    or al, cl
.mset:
    mov [gtia_w + G_GRAFM], al
.players:
    test byte [dmactl], 0x08
    jz .ret
    OCC 2
    OCC 3
    OCC 4
    OCC 5
    test byte [gtia_w + G_GRACTL], 2
    jz .ret
    xor ecx, ecx
.ploop:
    test ebx, ebx
    jz .pdo
    movzx edx, byte [gtia_w + G_VDELAY]
    lea eax, [rcx + 4]
    bt edx, eax
    jc .pskip
.pdo:
    mov eax, r9d
    imul eax, ecx
    add eax, r11d
    AREAD
    mov [gtia_w + G_GRAFP0 + rcx], al
.pskip:
    inc ecx
    cmp ecx, 4
    jb .ploop
.ret:
    ret

; ---- end of a scanline: objects, priority, collisions, output ----------------

antic_end_line:
    push rbx
    push rbp
    push rsi
    push r12
    push r13
    push r14
    push r15

    mov eax, [cur_line]
    cmp eax, 8
    jb .log_only
    cmp eax, 248
    jae .log_only

    lea rdi, [objs]
    xor eax, eax
    mov ecx, 512 / 8
    rep stosq

    mov r12d, CC_FIRST          ; r12d = segment start
    xor r13d, r13d              ; r13d = log index
.seg:
    mov r14d, CC_LAST           ; r14d = segment end
    cmp r13d, [log_count]
    jae .seg_end
    movzx eax, byte [log_x + r13]
    cmp eax, r14d
    jae .seg_end
    mov r14d, eax
    cmp r14d, r12d
    jae .seg_end
    mov r14d, r12d
.seg_end:
    cmp r14d, r12d
    jbe .seg_apply
    mov edi, r12d
    mov esi, r14d
    call draw_objects
    mov edi, r12d
    mov esi, r14d
    call compose
    mov r12d, r14d
.seg_apply:
    cmp r13d, [log_count]
    jae .seg_done
    cmp r12d, CC_LAST
    jae .seg_done
    movzx eax, byte [log_x + r13]
    cmp eax, r12d
    ja .seg
    call apply_log_entry
    inc r13d
    jmp .seg
.seg_done:
    ; remaining writes take effect for the next line
.rest:
    cmp r13d, [log_count]
    jae .out
    call apply_log_entry
    inc r13d
    jmp .rest

.out:
    mov eax, [cur_line]
    sub eax, FIRST_VIS_LINE
    jb .done
    cmp eax, SCREEN_H
    jae .done
    imul eax, eax, SCREEN_W
    lea rdi, [framebuf + rax]
    lea rsi, [lb + VIS_LEFT_CC * 2]
    mov ecx, SCREEN_W / 8
    rep movsq
    jmp .done

.log_only:
    xor r13d, r13d
.lo_loop:
    cmp r13d, [log_count]
    jae .done
    call apply_log_entry
    inc r13d
    jmp .lo_loop

.done:
    mov dword [log_count], 0
    pop r15
    pop r14
    pop r13
    pop r12
    pop rsi
    pop rbp
    pop rbx
    ret

VIS_LEFT_CC equ 0x30

apply_log_entry:                ; r13d = index
    movzx eax, byte [log_reg + r13]
    mov cl, [log_val + r13]
    mov [gtia_w + rax], cl
    ret

; Draw the players and missiles into objs for cc edi..esi-1.
draw_objects:
    push r12
    push r13
    mov r12d, edi
    mov r13d, esi
    ; players
    xor r8d, r8d                ; player number
.pl:
    movzx eax, byte [gtia_w + G_GRAFP0 + r8]
    test eax, eax
    jz .pl_next
    movzx r9d, byte [gtia_w + G_HPOSP0 + r8]    ; r9d = cc of the left bit
    movzx ecx, byte [gtia_w + G_SIZEP0 + r8]
    and ecx, 3
    movzx r10d, byte [size_width + rcx]         ; r10d = cc per bit
    mov r11d, 1
    mov ecx, r8d
    shl r11d, cl                                ; r11b = object bit
    mov ecx, 8
.pl_bit:
    shl al, 1
    jnc .pl_skip
    mov edx, r10d
    mov edi, r9d
.pl_cc:
    cmp edi, r12d
    jb .pl_cc_next
    cmp edi, r13d
    jae .pl_cc_next
    or [objs + rdi], r11b
.pl_cc_next:
    inc edi
    dec edx
    jnz .pl_cc
.pl_skip:
    add r9d, r10d
    dec ecx
    jnz .pl_bit
.pl_next:
    inc r8d
    cmp r8d, 4
    jb .pl
    ; missiles
    xor r8d, r8d
.mi:
    movzx eax, byte [gtia_w + G_GRAFM]
    mov ecx, r8d
    shl ecx, 1
    shr eax, cl
    and eax, 3
    jz .mi_next
    movzx edx, byte [gtia_w + G_SIZEM]
    shr edx, cl
    and edx, 3
    movzx r10d, byte [size_width + rdx]
    movzx r9d, byte [gtia_w + G_HPOSM0 + r8]
    mov r11d, 0x10
    mov ecx, r8d
    shl r11d, cl
    shl al, 6                   ; bit 1 (left) to bit 7
    mov ecx, 2
.mi_bit:
    shl al, 1
    jnc .mi_skip
    mov edx, r10d
    mov edi, r9d
.mi_cc:
    cmp edi, r12d
    jb .mi_cc_next
    cmp edi, r13d
    jae .mi_cc_next
    or [objs + rdi], r11b
.mi_cc_next:
    inc edi
    dec edx
    jnz .mi_cc
.mi_skip:
    add r9d, r10d
    dec ecx
    jnz .mi_bit
.mi_next:
    inc r8d
    cmp r8d, 4
    jb .mi
    pop r13
    pop r12
    ret

; Make the output pixels for cc edi..esi-1 (into lb).
compose:
    movzx r15d, byte [gtia_w + G_PRIOR]
    test r15d, 0xC0
    jz .normal
    cmp byte [line_hires], 0
    jne gtia_mode_compose
.normal:
    mov r8d, edi
.loop:
    cmp r8d, esi
    jae .ret
    movzx ecx, byte [pf + r8]
    movzx edx, byte [objs + r8]
    test edx, edx
    jnz .objects
    movzx eax, byte [pf_color_reg + rcx]
    movzx eax, byte [gtia_w + rax]
    jmp .hires
.objects:
    call priority_color         ; ecx = pf, edx = objs, r8d = cc -> al
.hires:
    mov ah, al
    cmp byte [line_hires], 0
    je .put
    movzx edx, byte [hr + r8]
    test edx, edx
    jz .put
    mov cl, [gtia_w + G_COLPF1]
    and cl, 0x0F
    test edx, 2
    jz .right
    and al, 0xF0
    or al, cl
.right:
    test edx, 1
    jz .put
    and ah, 0xF0
    or ah, cl
.put:
    mov [lb + r8*2], ax
    inc r8d
    jmp .loop
.ret:
    ret

; GTIA modes 9, 10, 11 on hi-res lines. r15d = PRIOR.
gtia_mode_compose:
    mov r8d, edi
.loop:
    cmp r8d, esi
    jae .ret
    movzx edx, byte [objs + r8]
    test edx, edx
    jz .no_obj
    xor ecx, ecx
    call priority_color
    jmp .put
.no_obj:
    movzx eax, byte [gtia_w + G_COLBK]
    cmp r8d, [line_ws]
    jb .put
    cmp r8d, [line_we]
    jae .put
    ; nibble: two cc from the data start
    mov ecx, r8d
    sub ecx, [line_ds]
    and ecx, 1
    mov edx, r8d
    sub edx, ecx
    movzx ecx, byte [hr + rdx]
    shl ecx, 2
    or cl, [hr + rdx + 1]
    mov edx, r15d
    and edx, 0xC0
    cmp edx, 0x40
    je .g9
    cmp edx, 0x80
    je .g10
    ; GTIA 11: 16 hues, luminance of COLBK
    shl ecx, 4
    and eax, 0x0F
    or eax, ecx
    jmp .put
.g9:
    and eax, 0xF0
    or eax, ecx
    jmp .put
.g10:
    movzx eax, byte [gtia10_reg + rcx]
    movzx eax, byte [gtia_w + rax]
.put:
    mov ah, al
    mov [lb + r8*2], ax
    inc r8d
    jmp .loop
.ret:
    ret

; Players or missiles at this cc: collisions, then the color.
; In: ecx = pf value, edx = objs bits, r8d = cc, r15d = PRIOR. Out: al.
; Keeps r8, r15, rsi, rdi.
priority_color:
    push rdi
    push rsi
    ; playfield bits for collisions (hi-res: PF2 only where a pixel is lit)
    xor r9d, r9d
    test ecx, ecx
    jz .cmask_done
    lea eax, [rcx - 1]
    mov r9d, 1
    push rcx
    mov ecx, eax
    shl r9d, cl
    pop rcx
    cmp byte [line_hires], 0
    je .cmask_done
    cmp byte [hr + r8], 0
    jne .cmask_done
    xor r9d, r9d
.cmask_done:
    ; collisions
    mov r10d, edx
    and r10d, 0x0F              ; players present
    xor edi, edi
.coll_loop:
    lea eax, [rdi + 4]
    bt edx, eax                 ; missile edi?
    jnc .coll_p
    or [coll + rdi], r9b        ; MnPF
    or [coll + 8 + rdi], r10b   ; MnPL
.coll_p:
    bt edx, edi                 ; player edi?
    jnc .coll_next
    or [coll + 4 + rdi], r9b    ; PnPF
    mov eax, r10d
    btr eax, edi
    or [coll + 12 + rdi], al    ; PnPL
.coll_next:
    inc edi
    cmp edi, 4
    jb .coll_loop
.prio:
    ; priority inputs: pf bits (PF0=1 .. PF3=8), players
    xor r11d, r11d
    test ecx, ecx
    jz .pfb
    lea eax, [rcx - 1]
    mov r11d, 1
    push rcx
    mov ecx, eax
    shl r11d, cl
    pop rcx
.pfb:
    mov eax, edx
    shr eax, 4                  ; missiles
    test r15d, 0x10
    jz .no5th
    test eax, eax
    jz .p_ready
    or r11d, 8                  ; fifth player: missiles act as PF3
    jmp .p_ready
.no5th:
    or r10d, eax
.p_ready:
    ; index = (PRIOR bits 0-3 | multicolor << 4) << 8 | pf << 4 | players
    mov eax, r15d
    and eax, 0x0F
    test r15d, 0x20
    jz .nomulti
    or eax, 0x10
.nomulti:
    shl eax, 8
    shl r11d, 4
    or eax, r11d
    or eax, r10d
    movzx edx, word [prio_tab + rax*2]
    ; fifth player: the PF3 color of missiles
    xor eax, eax
    xor edi, edi
.col:
    bt edx, edi
    jnc .col_next
    or al, [gtia_w + G_COLPM0 + rdi]
.col_next:
    inc edi
    cmp edi, 9
    jb .col
    pop rsi
    pop rdi
    ret

; ---- priority table ------------------------------------------------------------
; prio_tab[(pri | multi<<4) << 8 | pf << 4 | p] = mask of colors to OR:
; bits 0-3 COLPM0-3, bits 4-7 COLPF0-3, bit 8 COLBK. (GTIA equations.)
prio_build:
    push rbx
    push r12
    push r13
    push r14
    push r15
    xor r12d, r12d              ; index 0..8191
.loop:
    mov eax, r12d
    and eax, 1
    mov [.p0], eax
    mov eax, r12d
    shr eax, 1
    and eax, 1
    mov [.p1], eax
    mov eax, r12d
    shr eax, 2
    and eax, 1
    mov [.p2], eax
    mov eax, r12d
    shr eax, 3
    and eax, 1
    mov [.p3], eax
    mov eax, r12d
    shr eax, 4
    and eax, 1
    mov [.f0], eax
    mov eax, r12d
    shr eax, 5
    and eax, 1
    mov [.f1], eax
    mov eax, r12d
    shr eax, 6
    and eax, 1
    mov [.f2], eax
    mov eax, r12d
    shr eax, 7
    and eax, 1
    mov [.f3], eax
    mov eax, r12d
    shr eax, 8
    and eax, 1
    mov [.r0], eax
    mov eax, r12d
    shr eax, 9
    and eax, 1
    mov [.r1], eax
    mov eax, r12d
    shr eax, 10
    and eax, 1
    mov [.r2], eax
    mov eax, r12d
    shr eax, 11
    and eax, 1
    mov [.r3], eax
    mov eax, r12d
    shr eax, 12
    and eax, 1
    mov [.multi], eax

    ; derived terms
    mov eax, [.p0]
    or eax, [.p1]
    mov r8d, eax                ; P01
    mov eax, [.p2]
    or eax, [.p3]
    mov r9d, eax                ; P23
    mov eax, [.f0]
    or eax, [.f1]
    mov r10d, eax               ; PF01
    mov eax, [.f2]
    or eax, [.f3]
    mov r11d, eax               ; PF23
    mov eax, [.r0]
    or eax, [.r1]
    mov r13d, eax               ; PRI01
    mov eax, [.r1]
    or eax, [.r2]
    mov r14d, eax               ; PRI12
    mov eax, [.r2]
    or eax, [.r3]
    mov r15d, eax               ; PRI23
    mov eax, [.r0]
    or eax, [.r3]
    mov ebx, eax                ; PRI03

    xor edx, edx                ; result mask

    ; a = !(PF01 & PRI23) & !(PRI2 & PF23)
    mov eax, r10d
    and eax, r15d
    mov ecx, [.r2]
    and ecx, r11d
    or eax, ecx
    xor eax, 1
    mov edi, eax                ; edi = a
    ; SP0 = P0 & a
    mov eax, [.p0]
    and eax, edi
    or edx, eax
    ; SP1 = P1 & a & (!P0 | MULTI)
    mov eax, [.p0]
    xor eax, 1
    or eax, [.multi]
    and eax, [.p1]
    and eax, edi
    shl eax, 1
    or edx, eax
    ; b = !P01 & !(PF23 & PRI12) & !(PF01 & !PRI0)
    mov eax, r11d
    and eax, r14d
    mov ecx, [.r0]
    xor ecx, 1
    and ecx, r10d
    or eax, ecx
    or eax, r8d
    xor eax, 1
    mov edi, eax                ; edi = b
    ; SP2 = P2 & b
    mov eax, [.p2]
    and eax, edi
    shl eax, 2
    or edx, eax
    ; SP3 = P3 & b & (!P2 | MULTI)
    mov eax, [.p2]
    xor eax, 1
    or eax, [.multi]
    and eax, [.p3]
    and eax, edi
    shl eax, 3
    or edx, eax
    ; SF3 = PF3 & !(P23 & PRI03) & !(P01 & !PRI2)
    mov eax, r9d
    and eax, ebx
    mov ecx, [.r2]
    xor ecx, 1
    and ecx, r8d
    or eax, ecx
    xor eax, 1
    and eax, [.f3]
    mov esi, eax                ; esi = SF3
    shl eax, 7
    or edx, eax
    ; c = !(P23 & PRI0) & !(P01 & PRI01) & !SF3
    mov eax, r9d
    and eax, [.r0]
    mov ecx, r8d
    and ecx, r13d
    or eax, ecx
    or eax, esi
    xor eax, 1
    mov edi, eax
    ; SF0, SF1
    mov eax, [.f0]
    and eax, edi
    shl eax, 4
    or edx, eax
    mov eax, [.f1]
    and eax, edi
    shl eax, 5
    or edx, eax
    ; SF2 = PF2 & !(P23 & PRI03) & !(P01 & !PRI2) & !SF3
    mov eax, r9d
    and eax, ebx
    mov ecx, [.r2]
    xor ecx, 1
    and ecx, r8d
    or eax, ecx
    or eax, esi
    xor eax, 1
    and eax, [.f2]
    shl eax, 6
    or edx, eax
    ; SB = !P01 & !P23 & !PF01 & !PF23
    mov eax, r8d
    or eax, r9d
    or eax, r10d
    or eax, r11d
    xor eax, 1
    shl eax, 8
    or edx, eax

    mov [prio_tab + r12*2], dx
    inc r12d
    cmp r12d, 8192
    jb .loop
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

section .bss
.p0: resd 1
.p1: resd 1
.p2: resd 1
.p3: resd 1
.f0: resd 1
.f1: resd 1
.f2: resd 1
.f3: resd 1
.r0: resd 1
.r1: resd 1
.r2: resd 1
.r3: resd 1
.multi: resd 1
section .text
