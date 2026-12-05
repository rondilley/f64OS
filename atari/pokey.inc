; pokey.inc - POKEY: sound, timers, IRQs, keyboard, RANDOM, serial port.
;
; The four channel counters are kept as the absolute cycle of their next
; underflow (pk_next). pokey_run(T) does all underflows up to cycle T in
; time order: it changes the output flip-flops (poly counters, high-pass
; filters), sets the timer IRQs, and adds up the output level for the
; audio sample of the scanline. Channels that make no sound and clock
; nothing are moved forward in one step.
;
; The CPU calls machine_events when the cycle count reaches event_next,
; which is the next timer IRQ or serial event.

section .bss
alignb 8
pk_next:        resq 4          ; cycle of the next underflow
pk_period:      resq 4          ; cycles between underflows (0 = off)
audio_t:        resq 1          ; audio is added up to this cycle
audio_acc:      resq 1          ; level x cycles in this scanline
event_next:     resq 1          ; next cycle at which machine_events runs
serout_t:       resq 1          ; end of the SEROUT byte (0 = idle)
serin_t:        resq 1          ; time of the next SERIN byte (0 = none)
dc_x:           resd 1
dc_y:           resd 1
audf:           resb 4
audc:           resb 4
pk_ff:          resb 4          ; output flip-flops
pk_hp:          resb 2          ; high-pass latches for channels 1 and 2
audctl:         resb 1
skctl:          resb 1
irqen:          resb 1
irqst:          resb 1
kbcode:         resb 1
skstat:         resb 1
serin:          resb 1
serout_byte:    resb 1
serin_byte:     resb 1
speaker:        resb 1          ; console speaker level
pk_level:       resd 1          ; output level (sum of channels)

alignb 16
poly4:          resb 16
poly5:          resb 32
poly9:          resb 512
poly17:         resb 131072

audio_ring:     resb 8192       ; one sample per scanline
audio_wpos:     resd 1
section .text

AUDIO_RING_MASK equ 8191

; ---- init -------------------------------------------------------------------

; Fill the poly counter tables (LFSRs with the POKEY lengths).
poly_init:
    ; poly4: x^4 + x^3 + 1
    mov eax, 0x0F
    xor ecx, ecx
.p4:
    mov edx, eax
    and edx, 1
    mov [poly4 + rcx], dl
    mov edx, eax
    shr edx, 3
    mov edi, eax
    shr edi, 2
    xor edx, edi
    and edx, 1
    shl eax, 1
    or eax, edx
    and eax, 0x0F
    inc ecx
    cmp ecx, 15
    jb .p4
    ; poly5: x^5 + x^3 + 1
    mov eax, 0x1F
    xor ecx, ecx
.p5:
    mov edx, eax
    and edx, 1
    mov [poly5 + rcx], dl
    mov edx, eax
    shr edx, 4
    mov edi, eax
    shr edi, 2
    xor edx, edi
    and edx, 1
    shl eax, 1
    or eax, edx
    and eax, 0x1F
    inc ecx
    cmp ecx, 31
    jb .p5
    ; poly9: x^9 + x^5 + 1
    mov eax, 0x1FF
    xor ecx, ecx
.p9:
    mov edx, eax
    and edx, 1
    mov [poly9 + rcx], dl
    mov edx, eax
    shr edx, 8
    mov edi, eax
    shr edi, 4
    xor edx, edi
    and edx, 1
    shl eax, 1
    or eax, edx
    and eax, 0x1FF
    inc ecx
    cmp ecx, 511
    jb .p9
    ; poly17: x^17 + x^14 + 1
    mov eax, 0x1FFFF
    xor ecx, ecx
.p17:
    mov edx, eax
    and edx, 1
    mov [poly17 + rcx], dl
    mov edx, eax
    shr edx, 16
    mov edi, eax
    shr edi, 13
    xor edx, edi
    and edx, 1
    shl eax, 1
    or eax, edx
    and eax, 0x1FFFF
    inc ecx
    cmp ecx, 131071
    jb .p17
    ret

pokey_reset:
    xor eax, eax
    mov [audf], eax
    mov [audc], eax
    mov [pk_ff], eax
    mov [pk_hp], ax
    mov [audctl], al
    mov byte [skctl], 0
    mov [irqen], al
    mov byte [irqst], 0xFF
    mov byte [kbcode], 0xFF
    mov byte [skstat], 0xFF
    mov [serin], al
    mov [speaker], al
    mov qword [serout_t], 0
    mov qword [serin_t], 0
    mov byte [irq_line], 0
    mov rax, [cycle_base]
    mov [audio_t], rax
    mov qword [audio_acc], 0
    call pokey_periods
    call pokey_restart
    call pokey_level
    jmp pokey_update_next

; rax = current cycle for a register access from the CPU
pokey_now:
    mov rax, [cycle_base]
    mov ecx, [write_x]
    add rax, rcx
    ret

; ---- channel periods ---------------------------------------------------------

pokey_periods:
    push rbx
    movzx ebx, byte [audctl]
    mov ecx, 28                 ; 64 kHz clock
    test ebx, 1
    jz .base
    mov ecx, 114                ; 15 kHz clock
.base:
    ; channel 1
    movzx eax, byte [audf]
    test ebx, 0x40
    jz .c1slow
    add eax, 4
    jmp .c1set
.c1slow:
    inc eax
    imul eax, ecx
.c1set:
    mov [pk_period], rax
    ; channel 2 (16-bit with channel 1 when AUDCTL bit 4)
    test ebx, 0x10
    jz .c2single
    mov qword [pk_period], 0    ; channel 1 has no own output
    movzx eax, byte [audf + 1]
    shl eax, 8
    movzx edx, byte [audf]
    or eax, edx
    test ebx, 0x40
    jz .c2slow16
    add eax, 7
    jmp .c2set
.c2slow16:
    inc eax
    imul eax, ecx
    jmp .c2set
.c2single:
    movzx eax, byte [audf + 1]
    inc eax
    imul eax, ecx
.c2set:
    mov [pk_period + 8], rax
    ; channel 3
    movzx eax, byte [audf + 2]
    test ebx, 0x20
    jz .c3slow
    add eax, 4
    jmp .c3set
.c3slow:
    inc eax
    imul eax, ecx
.c3set:
    mov [pk_period + 16], rax
    ; channel 4 (16-bit with channel 3 when AUDCTL bit 3)
    test ebx, 0x08
    jz .c4single
    mov qword [pk_period + 16], 0
    movzx eax, byte [audf + 3]
    shl eax, 8
    movzx edx, byte [audf + 2]
    or eax, edx
    test ebx, 0x20
    jz .c4slow16
    add eax, 7
    jmp .c4set
.c4slow16:
    inc eax
    imul eax, ecx
    jmp .c4set
.c4single:
    movzx eax, byte [audf + 3]
    inc eax
    imul eax, ecx
.c4set:
    mov [pk_period + 24], rax
    ; a channel that was off starts now
    xor ecx, ecx
.start:
    cmp qword [pk_period + rcx*8], 0
    je .snext
    cmp qword [pk_next + rcx*8], 0
    jne .snext
    mov rax, [audio_t]
    add rax, [pk_period + rcx*8]
    mov [pk_next + rcx*8], rax
.snext:
    inc ecx
    cmp ecx, 4
    jb .start
    ; a channel that is off has no events
    xor ecx, ecx
.off:
    cmp qword [pk_period + rcx*8], 0
    jne .onext
    mov qword [pk_next + rcx*8], 0
.onext:
    inc ecx
    cmp ecx, 4
    jb .off
    pop rbx
    ret

; Restart all counters from audio_t (STIMER).
pokey_restart:
    xor ecx, ecx
.l:
    xor eax, eax
    cmp qword [pk_period + rcx*8], 0
    je .set
    mov rax, [audio_t]
    add rax, [pk_period + rcx*8]
.set:
    mov [pk_next + rcx*8], rax
    inc ecx
    cmp ecx, 4
    jb .l
    ret

; ---- output level --------------------------------------------------------------

; pk_level = sum of the four channel outputs and the console speaker.
pokey_level:
    push rbx
    xor ebx, ebx
    xor ecx, ecx
.l:
    movzx eax, byte [audc + rcx]
    mov edx, eax
    and edx, 0x0F               ; volume
    test eax, 0x10
    jnz .on                     ; volume only
    movzx eax, byte [pk_ff + rcx]
    cmp ecx, 0
    jne .not1
    test byte [audctl], 4
    jz .chk
    xor al, [pk_hp]
    jmp .chk
.not1:
    cmp ecx, 1
    jne .chk
    test byte [audctl], 2
    jz .chk
    xor al, [pk_hp + 1]
.chk:
    test al, al
    jz .next
.on:
    add ebx, edx
.next:
    inc ecx
    cmp ecx, 4
    jb .l
    movzx eax, byte [speaker]
    add ebx, eax
    mov [pk_level], ebx
    pop rbx
    ret

; ---- run events up to cycle rdi ------------------------------------------------

pokey_run:
    push rbx
    push rsi
    push r12
    push r13
    mov r12, rdi                ; r12 = target cycle
    cmp r12, [audio_t]
    jbe .done

    ; skip the channels that make no sound and clock nothing
    xor ecx, ecx
.skip_loop:
    call pk_channel_silent      ; eax = 1 if silent
    test eax, eax
    jz .skip_next
    mov rax, [pk_next + rcx*8]
    test rax, rax
    jz .skip_next
    cmp rax, r12
    ja .skip_next
    ; k = (T - next) / period + 1 underflows
    mov rax, r12
    sub rax, [pk_next + rcx*8]
    xor edx, edx
    div qword [pk_period + rcx*8]
    inc rax
    imul rax, [pk_period + rcx*8]
    add [pk_next + rcx*8], rax
    call pk_timer_irq
.skip_next:
    inc ecx
    cmp ecx, 4
    jb .skip_loop

.loop:
    ; earliest channel event
    mov r13, -1                 ; time
    mov esi, -1                 ; channel
    xor ecx, ecx
.find:
    mov rax, [pk_next + rcx*8]
    test rax, rax
    jz .fnext
    cmp rax, r13
    jae .fnext
    mov r13, rax
    mov esi, ecx
.fnext:
    inc ecx
    cmp ecx, 4
    jb .find
    cmp r13, r12
    jbe .event
    mov r13, r12
.event:
    ; add the level up to this time
    mov rax, r13
    sub rax, [audio_t]
    movsxd rdx, dword [pk_level]
    imul rax, rdx
    add [audio_acc], rax
    mov [audio_t], r13
    cmp esi, -1
    je .done
    mov rax, [pk_next + rsi*8]
    cmp rax, r12
    ja .done
    ; underflow of channel esi at time r13
    mov ecx, esi
    call pk_underflow
    mov rax, [pk_period + rsi*8]
    add [pk_next + rsi*8], rax
    call pokey_level
    jmp .loop
.done:
    pop r13
    pop r12
    pop rsi
    pop rbx
    ret

; eax = 1 if channel ecx can skip ahead. Keeps ecx.
pk_channel_silent:
    movzx eax, byte [audc + rcx]
    test eax, 0x10
    jnz .vol_only
    test eax, 0x0F
    jnz .no
.vol_only:
    ; channels 3 and 4 clock the high-pass filters of 1 and 2
    cmp ecx, 2
    jne .c4
    test byte [audctl], 4
    jnz .no
.c4:
    cmp ecx, 3
    jne .yes
    test byte [audctl], 2
    jnz .no
.yes:
    mov eax, 1
    ret
.no:
    xor eax, eax
    ret

; Timer IRQ for channel ecx (1, 2, 4). Keeps ecx.
pk_timer_irq:
    cmp ecx, 2
    je .ret
    mov eax, 1
    cmp ecx, 1
    jne .c4
    mov eax, 2
    jmp .set
.c4:
    cmp ecx, 3
    jne .set
    mov eax, 4
.set:
    test [irqen], al
    jz .ret
    not al
    and [irqst], al
    call pokey_update_irq
.ret:
    ret

; Underflow of channel ecx at time r13.
pk_underflow:
    push rcx
    call pk_timer_irq
    pop rcx
    movzx ebx, byte [audc + rcx]
    test ebx, 0x80
    jnz .no5
    ; poly5 gate
    mov rax, r13
    xor edx, edx
    mov r8d, 31
    div r8
    cmp byte [poly5 + rdx], 0
    je .filters
.no5:
    test ebx, 0x20
    jz .noise
    xor byte [pk_ff + rcx], 1
    jmp .filters
.noise:
    test ebx, 0x40
    jz .long
    mov rax, r13
    xor edx, edx
    mov r8d, 15
    div r8
    mov al, [poly4 + rdx]
    mov [pk_ff + rcx], al
    jmp .filters
.long:
    mov rax, r13
    xor edx, edx
    test byte [audctl], 0x80
    jz .p17
    mov r8d, 511
    div r8
    mov al, [poly9 + rdx]
    mov [pk_ff + rcx], al
    jmp .filters
.p17:
    mov r8d, 131071
    div r8
    mov al, [poly17 + rdx]
    mov [pk_ff + rcx], al
.filters:
    cmp ecx, 2
    jne .f4
    mov al, [pk_ff]
    mov [pk_hp], al
.f4:
    cmp ecx, 3
    jne .ret
    mov al, [pk_ff + 1]
    mov [pk_hp + 1], al
.ret:
    ret

pokey_update_irq:
    mov al, [irqst]
    not al
    and al, [irqen]
    setnz byte [irq_line]
    ret

; event_next = next timer IRQ or serial event.
pokey_update_next:
    mov r8, -1
    movzx eax, byte [irqen]
    test eax, 1
    jz .t2
    mov rdx, [pk_next]
    test rdx, rdx
    jz .t2
    cmp rdx, r8
    jae .t2
    mov r8, rdx
.t2:
    test eax, 2
    jz .t4
    mov rdx, [pk_next + 8]
    test rdx, rdx
    jz .t4
    cmp rdx, r8
    jae .t4
    mov r8, rdx
.t4:
    test eax, 4
    jz .ser
    mov rdx, [pk_next + 24]
    test rdx, rdx
    jz .ser
    cmp rdx, r8
    jae .ser
    mov r8, rdx
.ser:
    mov rdx, [serout_t]
    test rdx, rdx
    jz .si
    cmp rdx, r8
    jae .si
    mov r8, rdx
.si:
    mov rdx, [serin_t]
    test rdx, rdx
    jz .sio
    cmp rdx, r8
    jae .sio
    mov r8, rdx
.sio:
    mov rdx, [sio_next]
    test rdx, rdx
    jz .set
    cmp rdx, r8
    jae .set
    mov r8, rdx
.set:
    mov [event_next], r8
    ret

; Called by the CPU when the cycle count reaches event_next. rcx = now.
; Keeps all registers except rax, rcx, rdx.
machine_events:
    push rbx
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    mov r12, rcx
    mov rdi, rcx
    call pokey_run
    ; serial output done
    mov rax, [serout_t]
    test rax, rax
    jz .no_out
    cmp rax, r12
    ja .no_out
    mov qword [serout_t], 0
    mov al, [irqen]
    and al, 0x18                ; output needed, output done
    not al
    and [irqst], al
    call pokey_update_irq
    movzx eax, byte [serout_byte]
    mov rdi, r12
    call sio_serout
.no_out:
    mov rax, [serin_t]
    test rax, rax
    jz .no_in
    cmp rax, r12
    ja .no_in
    mov qword [serin_t], 0
    mov al, [serin_byte]
    mov [serin], al
    test byte [irqen], 0x20
    jz .no_in
    and byte [irqst], ~0x20 & 0xFF
    call pokey_update_irq
.no_in:
    mov rdi, r12
    call sio_run
    call pokey_update_next
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbx
    ret

; ---- registers ---------------------------------------------------------------

pokey_read:                     ; edx = register -> al
    cmp edx, 8
    jb .pot
    je .allpot
    cmp edx, 9
    je .kbcode
    cmp edx, 0x0A
    je .random
    cmp edx, 0x0D
    je .serin
    cmp edx, 0x0E
    je .irqst
    cmp edx, 0x0F
    je .skstat
    mov al, 0xFF
    ret
.pot:
    mov al, 228
    ret
.allpot:
    xor eax, eax
    ret
.kbcode:
    mov al, [kbcode]
    ret
.serin:
    mov al, [serin]
    ret
.irqst:
    mov al, [irqst]
    ret
.skstat:
    mov al, [skstat]
    ret
.random:
    test byte [skctl], 3
    jz .rinit
    call pokey_now
    xor edx, edx
    mov r8d, 131071
    lea r9, [poly17]
    test byte [audctl], 0x80
    jz .rdiv
    mov r8d, 511
    lea r9, [poly9]
.rdiv:
    div r8
    ; 8 bits from the poly counter
    xor eax, eax
    mov ecx, 8
.rbit:
    shl eax, 1
    or al, [r9 + rdx]
    inc rdx
    cmp rdx, r8
    jb .rwrap
    xor edx, edx
.rwrap:
    dec ecx
    jnz .rbit
    not al
    ret
.rinit:
    mov al, 0xFF
    ret

pokey_write:                    ; edx = register, al = value
    push rbx
    mov ebx, eax
    push rdx
    call pokey_now
    mov rdi, rax
    call pokey_run
    pop rdx
    mov eax, ebx
    cmp edx, 8
    jb .aud
    je .audctl
    cmp edx, 9
    je .stimer
    cmp edx, 0x0A
    je .skres
    cmp edx, 0x0D
    je .serout
    cmp edx, 0x0E
    je .irqen
    cmp edx, 0x0F
    je .skctl
    jmp .ret
.aud:
    mov ecx, edx
    shr ecx, 1
    test edx, 1
    jnz .audc
    mov [audf + rcx], al
    call pokey_periods
    jmp .ret_next
.audc:
    mov [audc + rcx], al
    call pokey_level
    jmp .ret
.audctl:
    mov [audctl], al
    call pokey_periods
    call pokey_level
    jmp .ret_next
.stimer:
    call pokey_restart
    jmp .ret_next
.skres:
    or byte [skstat], 0xE0
    jmp .ret
.serout:
    mov [serout_byte], al
    ; one byte = 10 bits, a bit = 2 periods of channel 4 (or 3+4)
    mov rax, [pk_period + 24]
    imul rax, rax, 20
    cmp rax, 400
    jae .sbaud
    mov eax, 940
.sbaud:
    cmp rax, 200000
    jbe .sset
    mov eax, 940
.sset:
    add rax, [audio_t]
    mov [serout_t], rax
    jmp .ret_next
.irqen:
    mov [irqen], al
    not al
    or [irqst], al
    call pokey_update_irq
    jmp .ret_next
.skctl:
    mov [skctl], al
    jmp .ret
.ret_next:
    call pokey_update_next
.ret:
    pop rbx
    ret

; ---- keyboard -----------------------------------------------------------------

pokey_key_down:                 ; al = KBCODE
    mov [kbcode], al
    and byte [skstat], ~0x04 & 0xFF
    test byte [skctl], 2
    jz .ret
    test byte [irqen], 0x40
    jz .ret
    and byte [irqst], ~0x40 & 0xFF
    call pokey_update_irq
.ret:
    ret

pokey_key_up:
    or byte [skstat], 0x04
    ret

pokey_shift:                    ; eax = 1 if SHIFT is held
    or byte [skstat], 0x08
    test eax, eax
    jz .ret
    and byte [skstat], ~0x08 & 0xFF
.ret:
    ret

pokey_break:
    test byte [irqen], 0x80
    jz .ret
    and byte [irqst], ~0x80 & 0xFF
    call pokey_update_irq
.ret:
    ret

; A byte from a serial device arrives at cycle rdi.
pokey_serin_at:                 ; al = byte, rdi = time
    mov [serin_byte], al
    mov [serin_t], rdi
    jmp pokey_update_next

pokey_console_speaker:          ; eax = CONSOL bit 3
    push rax
    call pokey_now
    mov rdi, rax
    call pokey_run
    pop rax
    xor ecx, ecx
    test eax, eax
    jnz .set
    mov ecx, 12
.set:
    mov [speaker], cl
    jmp pokey_level

; ---- audio sample at the end of a scanline -------------------------------------

pokey_line_sample:
    mov rdi, [cycle_base]
    add rdi, CYCLES_PER_LINE
    call pokey_run
    ; average level in the line (0-72) -> DC blocker -> 8-bit unsigned
    mov rax, [audio_acc]
    mov qword [audio_acc], 0
    xor edx, edx
    mov ecx, CYCLES_PER_LINE
    div rcx
    shl eax, 8                  ; x in 8.8 fixed point
    mov ecx, eax
    sub eax, [dc_x]             ; x - x_prev
    mov [dc_x], ecx
    mov edx, [dc_y]
    mov ecx, edx
    sar ecx, 8
    sub edx, ecx                ; y * 255/256
    add edx, eax
    mov [dc_y], edx
    mov eax, edx
    sar eax, 6                  ; scale: 1 level = 4 steps (loud chords clip)
    add eax, 128
    cmp eax, 0
    jge .lo
    xor eax, eax
.lo:
    cmp eax, 255
    jle .hi
    mov eax, 255
.hi:
    mov ecx, [audio_wpos]
    mov [audio_ring + rcx], al
    inc ecx
    and ecx, AUDIO_RING_MASK
    mov [audio_wpos], ecx
    ret
