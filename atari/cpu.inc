; cpu.inc - NMOS 6502 ("SALLY" 6502C) core, with the undocumented opcodes.
;
; cpu_run_line runs the CPU for one scanline. ANTIC (antic_begin_line)
; gives the list of cycles in the line that DMA does not take
; (line_free_x). Each instruction uses that many free cycles. The loop
; also starts the NMI at cycle 8 (DLI and VBI), takes IRQs, stops the CPU
; for WSYNC, and runs the POKEY and SIO events when they are due.
;
; Registers while the CPU runs:
;   r12d = PC   r13d = A   r14d = X   r15d = Y   ebx = P   esi = S
;   ebp  = index into line_free_x (cycles used in this line)
; Scratch: eax, ecx, edx, edi, r8d-r11d.
; Every routine that the CPU calls (io_read, io_write, machine_events,
; esc_handler, antic_fire_nmi) keeps all registers except rax, rcx, rdx.

FLAG_N  equ 0x80
FLAG_V  equ 0x40
FLAG_U  equ 0x20
FLAG_B  equ 0x10
FLAG_D  equ 0x08
FLAG_I  equ 0x04
FLAG_Z  equ 0x02
FLAG_C  equ 0x01

ESC_OPCODE  equ 0x22        ; JAM on a real 6502: escape to the emulator
ESC_SIO     equ 0x01
ESC_XEXLOAD equ 0x02

section .bss
alignb 8
cpu_pc:         resd 1
cpu_a:          resd 1
cpu_x:          resd 1
cpu_y:          resd 1
cpu_s:          resd 1
cpu_p:          resd 1
cpu_n:          resd 1      ; free-cycle index at which the next line starts
cpu_jammed:     resb 1
irq_line:       resb 1      ; 1 = IRQ asserted (POKEY)
nmi_due:        resb 1      ; 1 = ANTIC NMI at cycle 8 of this line
wsync_req:      resb 1      ; set by a write to WSYNC
wsync_next:     resb 1      ; WSYNC releases at cycle 105 of the next line
                resb 3
cur_x:          resd 1      ; line cycle at the start of the instruction
write_x:        resd 1      ; line cycle of the write of this instruction
section .text

; ---- tables -------------------------------------------------------------

cpu_cycles:
    db 7,6,2,8,3,3,5,5,3,2,2,2,4,4,6,6
    db 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7
    db 6,6,2,8,3,3,5,5,4,2,2,2,4,4,6,6
    db 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7
    db 6,6,2,8,3,3,5,5,3,2,2,2,3,4,6,6
    db 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7
    db 6,6,2,8,3,3,5,5,4,2,2,2,5,4,6,6
    db 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7
    db 2,6,2,6,3,3,3,3,2,2,2,2,4,4,4,4
    db 2,6,2,6,4,4,4,4,2,5,2,5,5,5,5,5
    db 2,6,2,6,3,3,3,3,2,2,2,2,4,4,4,4
    db 2,5,2,5,4,4,4,4,2,4,2,4,4,4,4,4
    db 2,6,2,8,3,3,5,5,2,2,2,2,4,4,6,6
    db 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7
    db 2,6,2,8,3,3,5,5,2,2,2,2,4,4,6,6
    db 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7

; N and Z flags for each byte value
nz_table:
%assign i 0
%rep 256
  %if i == 0
    db FLAG_Z
  %elif i >= 128
    db FLAG_N
  %else
    db 0
  %endif
  %assign i i+1
%endrep

; ---- memory access macros ----------------------------------------------

; eax = byte at PC, PC = PC + 1. Clobbers ecx, edx.
%macro FETCH 0
    mov edx, r12d
    mov ecx, r12d
    shr ecx, 8
    mov rcx, [rmap + rcx*8]
    inc r12w
    test rcx, rcx
    jz %%io
    and edx, 0xFF
    movzx eax, byte [rcx + rdx]
    jmp %%done
%%io:
    call io_read
%%done:
%endmacro

; eax = byte at edx (0-FFFF). Clobbers ecx, edx.
%macro RD 0
    mov ecx, edx
    shr ecx, 8
    mov rcx, [rmap + rcx*8]
    test rcx, rcx
    jz %%io
    and edx, 0xFF
    movzx eax, byte [rcx + rdx]
    jmp %%done
%%io:
    call io_read
%%done:
%endmacro

; byte al to address edx (0-FFFF). Clobbers ecx, edx.
%macro WR 0
    mov ecx, edx
    shr ecx, 8
    mov rcx, [wmap + rcx*8]
    test rcx, rcx
    jz %%io
    and edx, 0xFF
    mov [rcx + rdx], al
    jmp %%done
%%io:
    call io_write
%%done:
%endmacro

%macro SETNZ 1              ; %1 = 64-bit register with a value 0-255
    and bl, ~(FLAG_N | FLAG_Z) & 0xFF
    or bl, [nz_table + %1]
%endmacro

%macro NEXT 0
    jmp cpu_loop
%endmacro

%macro PUSHB 0              ; push al
    mov [ram + 0x100 + rsi], al
    dec sil
%endmacro

%macro PULLB 0              ; eax = pulled byte
    inc sil
    movzx eax, byte [ram + 0x100 + rsi]
%endmacro

; ---- addressing modes: edx = effective address --------------------------

%macro EA_ZP 0
    FETCH
    mov edx, eax
%endmacro

%macro EA_ZPX 0
    FETCH
    add al, r14b
    movzx edx, al
%endmacro

%macro EA_ZPY 0
    FETCH
    add al, r15b
    movzx edx, al
%endmacro

%macro EA_ABS 0
    FETCH
    mov edi, eax
    FETCH
    shl eax, 8
    or eax, edi
    mov edx, eax
%endmacro

%macro EA_ABSX 1            ; %1 = 1: one more cycle on a page cross
    EA_ABS
    mov eax, edx
    add edx, r14d
    and edx, 0xFFFF
  %if %1
    xor eax, edx
    test eax, 0xFF00
    jz %%same
    inc ebp
%%same:
  %endif
%endmacro

%macro EA_ABSY 1
    EA_ABS
    mov eax, edx
    add edx, r15d
    and edx, 0xFFFF
  %if %1
    xor eax, edx
    test eax, 0xFF00
    jz %%same
    inc ebp
%%same:
  %endif
%endmacro

%macro EA_INDX 0
    FETCH
    add al, r14b
    movzx edi, al
    movzx edx, byte [ram + rdi]
    inc dil
    movzx eax, byte [ram + rdi]
    shl eax, 8
    or edx, eax
%endmacro

%macro EA_INDY 1
    FETCH
    movzx edi, al
    movzx edx, byte [ram + rdi]
    inc dil
    movzx eax, byte [ram + rdi]
    shl eax, 8
    or edx, eax
    mov eax, edx
    add edx, r15d
    and edx, 0xFFFF
  %if %1
    xor eax, edx
    test eax, 0xFF00
    jz %%same
    inc ebp
%%same:
  %endif
%endmacro

; eax = operand of a read instruction. Modes: imm zp zpx zpy abs absx absy indx indy
%macro OPERAND 1
  %ifidn %1, imm
    FETCH
  %elifidn %1, zp
    EA_ZP
    movzx eax, byte [ram + rdx]
  %elifidn %1, zpx
    EA_ZPX
    movzx eax, byte [ram + rdx]
  %elifidn %1, zpy
    EA_ZPY
    movzx eax, byte [ram + rdx]
  %elifidn %1, abs
    EA_ABS
    RD
  %elifidn %1, absx
    EA_ABSX 1
    RD
  %elifidn %1, absy
    EA_ABSY 1
    RD
  %elifidn %1, indx
    EA_INDX
    RD
  %elifidn %1, indy
    EA_INDY 1
    RD
  %else
    %error "bad mode"
  %endif
%endmacro

; edx = effective address of a write or read-modify-write (no extra cycle)
%macro EADDR 1
  %ifidn %1, zp
    EA_ZP
  %elifidn %1, zpx
    EA_ZPX
  %elifidn %1, zpy
    EA_ZPY
  %elifidn %1, abs
    EA_ABS
  %elifidn %1, absx
    EA_ABSX 0
  %elifidn %1, absy
    EA_ABSY 0
  %elifidn %1, indx
    EA_INDX
  %elifidn %1, indy
    EA_INDY 0
  %else
    %error "bad mode"
  %endif
%endmacro


; Store eax (low byte) at the address of mode %1.
%macro STORE 1
    mov r8d, eax
    EADDR %1
    mov eax, r8d
  %ifidn %1, zp
    mov [ram + rdx], al
  %elifidn %1, zpx
    mov [ram + rdx], al
  %elifidn %1, zpy
    mov [ram + rdx], al
  %else
    WR
  %endif
%endmacro

; Read-modify-write: %1 = mode, %2 = operation on al (sets flags),
; %3 = optional operation after the write (undocumented opcodes).
%macro RMW 2-3
    EADDR %1
    mov r8d, edx
  %ifidn %1, zp
    movzx eax, byte [ram + rdx]
  %elifidn %1, zpx
    movzx eax, byte [ram + rdx]
  %else
    RD
  %endif
    %2
    mov r9d, eax
    mov edx, r8d
  %ifidn %1, zp
    mov [ram + rdx], al
  %elifidn %1, zpx
    mov [ram + rdx], al
  %else
    WR
  %endif
  %if %0 > 2
    mov eax, r9d
    %3
  %endif
%endmacro

; ---- operations on eax (value 0-255) ------------------------------------

%macro OP_ASL 0
    and bl, ~FLAG_C & 0xFF
    shl al, 1
    adc bl, 0
    movzx eax, al
    SETNZ rax
%endmacro

%macro OP_LSR 0
    and bl, ~FLAG_C & 0xFF
    shr al, 1
    adc bl, 0
    movzx eax, al
    SETNZ rax
%endmacro

%macro OP_ROL 0
    mov cl, bl
    and cl, FLAG_C
    and bl, ~FLAG_C & 0xFF
    shl al, 1
    adc bl, 0
    or al, cl
    movzx eax, al
    SETNZ rax
%endmacro

%macro OP_ROR 0
    mov cl, bl
    and cl, FLAG_C
    shl cl, 7
    and bl, ~FLAG_C & 0xFF
    shr al, 1
    adc bl, 0
    or al, cl
    movzx eax, al
    SETNZ rax
%endmacro

%macro OP_INC 0
    inc al
    movzx eax, al
    SETNZ rax
%endmacro

%macro OP_DEC 0
    dec al
    movzx eax, al
    SETNZ rax
%endmacro

; after-write parts of the undocumented RMW opcodes (eax = new value)
%macro POST_ORA 0
    or r13d, eax
    SETNZ r13
%endmacro
%macro POST_AND 0
    and r13d, eax
    SETNZ r13
%endmacro
%macro POST_EOR 0
    xor r13d, eax
    SETNZ r13
%endmacro
%macro POST_ADC 0
    call alu_adc
%endmacro
%macro POST_CMP 0
    DO_CMP r13d
%endmacro
%macro POST_SBC 0
    call alu_sbc
%endmacro

; Compare register %1 with eax.
%macro DO_CMP 1
    mov edx, %1
    sub edx, eax
    and bl, ~FLAG_C & 0xFF
    test edx, 0xFFFFFF00
    jnz %%borrow
    or bl, FLAG_C
%%borrow:
    movzx edx, dl
    SETNZ rdx
%endmacro

%macro OPC 1
%assign _n %1
op_%[_n]:
%endmacro

; Branch: %1 = flag mask, %2 = 1 to branch if the flag is set.
%macro BRANCH 2
    FETCH
    test bl, %1
  %if %2
    jz %%not
  %else
    jnz %%not
  %endif
    movsx eax, al
    mov edx, r12d
    add eax, r12d
    and eax, 0xFFFF
    inc ebp
    xor edx, eax
    test edx, 0xFF00
    jz %%same
    inc ebp
%%same:
    mov r12d, eax
%%not:
    NEXT
%endmacro

; ---- ADC and SBC (eax = operand) ----------------------------------------

alu_adc:
    test bl, FLAG_D
    jnz .dec
    mov ecx, ebx
    and ecx, FLAG_C
    mov edx, r13d
    add edx, eax
    add edx, ecx                ; edx = sum
    mov ecx, r13d
    xor ecx, eax
    not ecx
    mov edi, r13d
    xor edi, edx
    and ecx, edi
    and bl, ~(FLAG_V | FLAG_C) & 0xFF
    test cl, 0x80
    jz .nv
    or bl, FLAG_V
.nv:
    cmp edx, 0xFF
    jbe .nc
    or bl, FLAG_C
.nc:
    movzx r13d, dl
    SETNZ r13
    ret
.dec:
    mov ecx, ebx
    and ecx, FLAG_C
    mov r9d, r13d
    add r9d, eax
    add r9d, ecx                ; r9d = binary sum (for Z)
    mov edx, r13d
    and edx, 0x0F
    mov edi, eax
    and edi, 0x0F
    add edx, edi
    add edx, ecx                ; edx = low digit sum
    cmp edx, 9
    jbe .lo_ok
    add edx, 6
.lo_ok:
    mov r10d, r13d
    shr r10d, 4
    mov edi, eax
    shr edi, 4
    add r10d, edi               ; r10d = high digit sum
    cmp edx, 0x0F
    jbe .no_hc
    inc r10d
.no_hc:
    and bl, ~(FLAG_N | FLAG_V | FLAG_Z | FLAG_C) & 0xFF
    test r9b, r9b
    jnz .nz
    or bl, FLAG_Z
.nz:
    test r10d, 8
    jz .nn
    or bl, FLAG_N
.nn:
    mov ecx, r13d
    xor ecx, eax
    not ecx
    mov edi, r10d
    shl edi, 4
    xor edi, r13d
    and ecx, edi
    test cl, 0x80
    jz .nv2
    or bl, FLAG_V
.nv2:
    cmp r10d, 9
    jbe .hi_ok
    add r10d, 6
.hi_ok:
    cmp r10d, 0x0F
    jbe .nc2
    or bl, FLAG_C
.nc2:
    shl r10d, 4
    and edx, 0x0F
    or edx, r10d
    movzx r13d, dl
    ret

alu_sbc:
    mov ecx, ebx
    and ecx, FLAG_C
    xor ecx, 1                  ; ecx = borrow
    mov edx, r13d
    sub edx, eax
    sub edx, ecx                ; edx = binary difference
    mov edi, r13d
    xor edi, eax
    mov r8d, r13d
    xor r8d, edx
    and edi, r8d
    and bl, ~(FLAG_V | FLAG_C) & 0xFF
    test dil, 0x80
    jz .nv
    or bl, FLAG_V
.nv:
    test edx, 0xFFFFFF00
    jnz .borrow
    or bl, FLAG_C
.borrow:
    test bl, FLAG_D
    jnz .dec
    movzx r13d, dl
    SETNZ r13
    ret
.dec:
    movzx edi, dl
    SETNZ rdi                   ; N and Z come from the binary result
    mov r8d, r13d
    and r8d, 0x0F
    mov edi, eax
    and edi, 0x0F
    sub r8d, edi
    sub r8d, ecx                ; r8d = low digit difference
    mov r9d, r13d
    and r9d, 0xF0
    mov edi, eax
    and edi, 0xF0
    sub r9d, edi                ; r9d = high digit difference
    test r8d, 0x10
    jz .no_lo
    sub r8d, 6
    and r8d, 0x0F
    sub r9d, 0x10
    or r8d, r9d
    jmp .chk
.no_lo:
    and r8d, 0x0F
    or r8d, r9d
.chk:
    test r8d, 0x100
    jz .ok
    sub r8d, 0x60
.ok:
    movzx r13d, r8b
    ret

; ---- interrupts -----------------------------------------------------------

; Push PC and P (B clear), set I, load PC from the vector at edi.
cpu_interrupt:
    mov eax, r12d
    shr eax, 8
    PUSHB
    mov eax, r12d
    PUSHB
    mov eax, ebx
    and al, ~FLAG_B & 0xFF
    or al, FLAG_U
    PUSHB
    or bl, FLAG_I
    mov edx, edi
    RD
    mov r8d, eax
    lea edx, [rdi + 1]
    RD
    shl eax, 8
    or eax, r8d
    mov r12d, eax
    ret

; ---- run one scanline ------------------------------------------------------

cpu_run_line:
    push rbx
    push rbp
    push rsi
    push r12
    push r13
    push r14
    push r15
    movzx r12d, word [cpu_pc]
    movzx r13d, byte [cpu_a]
    movzx r14d, byte [cpu_x]
    movzx r15d, byte [cpu_y]
    movzx ebx, byte [cpu_p]
    movzx esi, byte [cpu_s]
    mov ebp, [cpu_n]

cpu_loop:
    cmp byte [wsync_req], 0
    jne .wsync
.after_wsync:
    cmp ebp, [line_nfree]
    jae .line_done
    movzx eax, byte [line_free_x + rbp]
    cmp byte [nmi_due], 0
    jne .check_nmi
.after_nmi:
    mov rcx, [cycle_base]
    add rcx, rax
    cmp rcx, [event_next]
    jae .events
.after_events:
    cmp byte [cpu_jammed], 0
    jne .jammed
    test bl, FLAG_I
    jnz .no_irq
    cmp byte [irq_line], 0
    jne .irq
.no_irq:
    mov [cur_x], eax
    FETCH
    movzx ecx, byte [cpu_cycles + rax]
    add ebp, ecx
    mov edx, [cur_x]
    lea edx, [rdx + rcx - 1]
    mov [write_x], edx
    jmp [optable + rax*8]

.wsync:
    mov byte [wsync_req], 0
    cmp dword [write_x], 105
    jae .wsync_next_line
    cmp ebp, [line_idx105]
    jae .after_wsync
    mov ebp, [line_idx105]
    jmp .after_wsync
.wsync_next_line:
    mov byte [wsync_next], 1
    mov ebp, [line_nfree]
    jmp .after_wsync

.check_nmi:
    cmp eax, 8
    jb .after_nmi
    mov byte [nmi_due], 0
    call antic_fire_nmi         ; eax = 1 if NMIEN allows it
    test eax, eax
    jz .nmi_off
    mov byte [cpu_jammed], 0
    mov edi, 0xFFFA
    call cpu_interrupt
    add ebp, 7
.nmi_off:
    NEXT

.events:
    call machine_events         ; rcx = now
    movzx eax, byte [line_free_x + rbp]
    jmp .after_events

.irq:
    mov edi, 0xFFFE
    call cpu_interrupt
    add ebp, 7
    NEXT

.jammed:
    add ebp, 2
    NEXT

.line_done:
    sub ebp, [line_nfree]
    mov [cpu_n], ebp
    mov [cpu_pc], r12d
    mov [cpu_a], r13d
    mov [cpu_x], r14d
    mov [cpu_y], r15d
    mov [cpu_p], ebx
    mov [cpu_s], esi
    pop r15
    pop r14
    pop r13
    pop r12
    pop rsi
    pop rbp
    pop rbx
    ret

; Store the registers for an escape handler, and load them after.
cpu_save_regs:
    mov [cpu_pc], r12d
    mov [cpu_a], r13d
    mov [cpu_x], r14d
    mov [cpu_y], r15d
    mov [cpu_p], ebx
    mov [cpu_s], esi
    ret

cpu_load_regs:
    movzx r12d, word [cpu_pc]
    movzx r13d, byte [cpu_a]
    movzx r14d, byte [cpu_x]
    movzx r15d, byte [cpu_y]
    movzx ebx, byte [cpu_p]
    movzx esi, byte [cpu_s]
    ret

cpu_reset:
    mov dword [cpu_a], 0
    mov dword [cpu_x], 0
    mov dword [cpu_y], 0
    mov dword [cpu_s], 0xFD
    mov dword [cpu_p], FLAG_U | FLAG_I
    mov byte [cpu_jammed], 0
    mov byte [nmi_due], 0
    mov edx, 0xFFFC
    call mem_peek
    mov r8d, eax
    mov edx, 0xFFFD
    call mem_peek
    shl eax, 8
    or eax, r8d
    mov [cpu_pc], eax
    ret

; ---- opcode handlers ---------------------------------------------------------

; Loads
OPC 0xA9
    OPERAND imm
    jmp lda_set
OPC 0xA5
    OPERAND zp
    jmp lda_set
OPC 0xB5
    OPERAND zpx
    jmp lda_set
OPC 0xAD
    OPERAND abs
    jmp lda_set
OPC 0xBD
    OPERAND absx
    jmp lda_set
OPC 0xB9
    OPERAND absy
    jmp lda_set
OPC 0xA1
    OPERAND indx
    jmp lda_set
OPC 0xB1
    OPERAND indy
lda_set:
    mov r13d, eax
    SETNZ r13
    NEXT

%macro LDX_OP 2
OPC %1
    OPERAND %2
    mov r14d, eax
    SETNZ r14
    NEXT
%endmacro
LDX_OP 0xA2, imm
LDX_OP 0xA6, zp
LDX_OP 0xB6, zpy
LDX_OP 0xAE, abs
LDX_OP 0xBE, absy

%macro LDY_OP 2
OPC %1
    OPERAND %2
    mov r15d, eax
    SETNZ r15
    NEXT
%endmacro
LDY_OP 0xA0, imm
LDY_OP 0xA4, zp
LDY_OP 0xB4, zpx
LDY_OP 0xAC, abs
LDY_OP 0xBC, absx

; Stores
%macro ST_OP 3
OPC %1
    mov eax, %3
    STORE %2
    NEXT
%endmacro
ST_OP 0x85, zp, r13d
ST_OP 0x95, zpx, r13d
ST_OP 0x8D, abs, r13d
ST_OP 0x9D, absx, r13d
ST_OP 0x99, absy, r13d
ST_OP 0x81, indx, r13d
ST_OP 0x91, indy, r13d
ST_OP 0x86, zp, r14d
ST_OP 0x96, zpy, r14d
ST_OP 0x8E, abs, r14d
ST_OP 0x84, zp, r15d
ST_OP 0x94, zpx, r15d
ST_OP 0x8C, abs, r15d

; Transfers
OPC 0xAA
    mov r14d, r13d
    SETNZ r14
    NEXT
OPC 0xA8
    mov r15d, r13d
    SETNZ r15
    NEXT
OPC 0x8A
    mov r13d, r14d
    SETNZ r13
    NEXT
OPC 0x98
    mov r13d, r15d
    SETNZ r13
    NEXT
OPC 0xBA
    mov r14d, esi
    SETNZ r14
    NEXT
OPC 0x9A
    mov esi, r14d
    NEXT

; Stack
OPC 0x48
    mov eax, r13d
    PUSHB
    NEXT
OPC 0x08
    mov eax, ebx
    or al, FLAG_B | FLAG_U
    PUSHB
    NEXT
OPC 0x68
    PULLB
    mov r13d, eax
    SETNZ r13
    NEXT
OPC 0x28
    PULLB
    and al, ~FLAG_B & 0xFF
    or al, FLAG_U
    mov ebx, eax
    NEXT

; ALU groups: ORA AND EOR ADC CMP SBC
%macro ALU_GROUP 2          ; %1 = base opcode, %2 = macro for eax
OPC %1 + 0x09
    OPERAND imm
    %2
    NEXT
OPC %1 + 0x05
    OPERAND zp
    %2
    NEXT
OPC %1 + 0x15
    OPERAND zpx
    %2
    NEXT
OPC %1 + 0x0D
    OPERAND abs
    %2
    NEXT
OPC %1 + 0x1D
    OPERAND absx
    %2
    NEXT
OPC %1 + 0x19
    OPERAND absy
    %2
    NEXT
OPC %1 + 0x01
    OPERAND indx
    %2
    NEXT
OPC %1 + 0x11
    OPERAND indy
    %2
    NEXT
%endmacro

ALU_GROUP 0x00, POST_ORA
ALU_GROUP 0x20, POST_AND
ALU_GROUP 0x40, POST_EOR
ALU_GROUP 0x60, POST_ADC
ALU_GROUP 0xC0, POST_CMP
ALU_GROUP 0xE0, POST_SBC

OPC 0xEB                        ; undocumented SBC #imm
    OPERAND imm
    call alu_sbc
    NEXT

%macro CMPXY 3
OPC %1
    OPERAND %2
    DO_CMP %3
    NEXT
%endmacro
CMPXY 0xE0, imm, r14d
CMPXY 0xE4, zp, r14d
CMPXY 0xEC, abs, r14d
CMPXY 0xC0, imm, r15d
CMPXY 0xC4, zp, r15d
CMPXY 0xCC, abs, r15d

%macro BIT_OP 2
OPC %1
    OPERAND %2
    and bl, ~(FLAG_N | FLAG_V | FLAG_Z) & 0xFF
    mov ecx, eax
    and cl, FLAG_N | FLAG_V
    or bl, cl
    test eax, r13d
    jnz %%nz
    or bl, FLAG_Z
%%nz:
    NEXT
%endmacro
BIT_OP 0x24, zp
BIT_OP 0x2C, abs

; Shifts on A
OPC 0x0A
    mov eax, r13d
    OP_ASL
    mov r13d, eax
    NEXT
OPC 0x4A
    mov eax, r13d
    OP_LSR
    mov r13d, eax
    NEXT
OPC 0x2A
    mov eax, r13d
    OP_ROL
    mov r13d, eax
    NEXT
OPC 0x6A
    mov eax, r13d
    OP_ROR
    mov r13d, eax
    NEXT

%macro RMW_OP 3-4
OPC %1
  %if %0 > 3
    RMW %2, %3, %4
  %else
    RMW %2, %3
  %endif
    NEXT
%endmacro

RMW_OP 0x06, zp, OP_ASL
RMW_OP 0x16, zpx, OP_ASL
RMW_OP 0x0E, abs, OP_ASL
RMW_OP 0x1E, absx, OP_ASL
RMW_OP 0x46, zp, OP_LSR
RMW_OP 0x56, zpx, OP_LSR
RMW_OP 0x4E, abs, OP_LSR
RMW_OP 0x5E, absx, OP_LSR
RMW_OP 0x26, zp, OP_ROL
RMW_OP 0x36, zpx, OP_ROL
RMW_OP 0x2E, abs, OP_ROL
RMW_OP 0x3E, absx, OP_ROL
RMW_OP 0x66, zp, OP_ROR
RMW_OP 0x76, zpx, OP_ROR
RMW_OP 0x6E, abs, OP_ROR
RMW_OP 0x7E, absx, OP_ROR
RMW_OP 0xE6, zp, OP_INC
RMW_OP 0xF6, zpx, OP_INC
RMW_OP 0xEE, abs, OP_INC
RMW_OP 0xFE, absx, OP_INC
RMW_OP 0xC6, zp, OP_DEC
RMW_OP 0xD6, zpx, OP_DEC
RMW_OP 0xCE, abs, OP_DEC
RMW_OP 0xDE, absx, OP_DEC

; Undocumented RMW combinations
%macro UNDOC_GROUP 3        ; %1 = column base, %2 = RMW op, %3 = post op
RMW_OP %1 + 0x07, zp, %2, %3
RMW_OP %1 + 0x17, zpx, %2, %3
RMW_OP %1 + 0x0F, abs, %2, %3
RMW_OP %1 + 0x1F, absx, %2, %3
RMW_OP %1 + 0x1B, absy, %2, %3
RMW_OP %1 + 0x03, indx, %2, %3
RMW_OP %1 + 0x13, indy, %2, %3
%endmacro
UNDOC_GROUP 0x00, OP_ASL, POST_ORA     ; SLO
UNDOC_GROUP 0x20, OP_ROL, POST_AND     ; RLA
UNDOC_GROUP 0x40, OP_LSR, POST_EOR     ; SRE
UNDOC_GROUP 0x60, OP_ROR, POST_ADC     ; RRA
UNDOC_GROUP 0xC0, OP_DEC, POST_CMP   ; DCP
UNDOC_GROUP 0xE0, OP_INC, POST_SBC   ; ISC

; Register increments and decrements
OPC 0xE8
    inc r14b
    SETNZ r14
    NEXT
OPC 0xC8
    inc r15b
    SETNZ r15
    NEXT
OPC 0xCA
    dec r14b
    SETNZ r14
    NEXT
OPC 0x88
    dec r15b
    SETNZ r15
    NEXT

; Flags
OPC 0x18
    and bl, ~FLAG_C & 0xFF
    NEXT
OPC 0x38
    or bl, FLAG_C
    NEXT
OPC 0x58
    and bl, ~FLAG_I & 0xFF
    NEXT
OPC 0x78
    or bl, FLAG_I
    NEXT
OPC 0xB8
    and bl, ~FLAG_V & 0xFF
    NEXT
OPC 0xD8
    and bl, ~FLAG_D & 0xFF
    NEXT
OPC 0xF8
    or bl, FLAG_D
    NEXT

; Branches
OPC 0x10
    BRANCH FLAG_N, 0
OPC 0x30
    BRANCH FLAG_N, 1
OPC 0x50
    BRANCH FLAG_V, 0
OPC 0x70
    BRANCH FLAG_V, 1
OPC 0x90
    BRANCH FLAG_C, 0
OPC 0xB0
    BRANCH FLAG_C, 1
OPC 0xD0
    BRANCH FLAG_Z, 0
OPC 0xF0
    BRANCH FLAG_Z, 1

; Jumps
OPC 0x4C
    EA_ABS
    mov r12d, edx
    NEXT
OPC 0x6C
    EA_ABS
    mov r10d, edx
    RD
    mov r11d, eax
    mov edx, r10d               ; no carry into the high byte (NMOS bug)
    mov ecx, edx
    inc cl
    mov dl, cl
    RD
    shl eax, 8
    or eax, r11d
    mov r12d, eax
    NEXT
OPC 0x20
    EA_ABS
    mov r10d, edx
    mov eax, r12d
    dec ax
    mov r11d, eax
    shr eax, 8
    PUSHB
    mov eax, r11d
    PUSHB
    mov r12d, r10d
    NEXT
OPC 0x60
    PULLB
    mov r11d, eax
    PULLB
    shl eax, 8
    or eax, r11d
    inc ax
    mov r12d, eax
    NEXT
OPC 0x40
    PULLB
    and al, ~FLAG_B & 0xFF
    or al, FLAG_U
    mov ebx, eax
    PULLB
    mov r11d, eax
    PULLB
    shl eax, 8
    or eax, r11d
    mov r12d, eax
    NEXT
OPC 0x00                        ; BRK
    inc r12w
    mov eax, r12d
    shr eax, 8
    PUSHB
    mov eax, r12d
    PUSHB
    mov eax, ebx
    or al, FLAG_B | FLAG_U
    PUSHB
    or bl, FLAG_I
    mov edx, 0xFFFE
    RD
    mov r11d, eax
    mov edx, 0xFFFF
    RD
    shl eax, 8
    or eax, r11d
    mov r12d, eax
    NEXT

; NOPs
OPC 0xEA
OPC 0x1A
OPC 0x3A
OPC 0x5A
OPC 0x7A
OPC 0xDA
OPC 0xFA
    NEXT
OPC 0x80
OPC 0x82
OPC 0x89
OPC 0xC2
OPC 0xE2
    inc r12w
    NEXT
OPC 0x04
OPC 0x44
OPC 0x64
    inc r12w
    NEXT
OPC 0x14
OPC 0x34
OPC 0x54
OPC 0x74
OPC 0xD4
OPC 0xF4
    inc r12w
    NEXT
OPC 0x0C
    EA_ABS
    RD
    NEXT
OPC 0x1C
OPC 0x3C
OPC 0x5C
OPC 0x7C
OPC 0xDC
OPC 0xFC
    EA_ABSX 1
    RD
    NEXT

; LAX and SAX
%macro LAX_OP 2
OPC %1
    OPERAND %2
    mov r13d, eax
    mov r14d, eax
    SETNZ r13
    NEXT
%endmacro
LAX_OP 0xA7, zp
LAX_OP 0xB7, zpy
LAX_OP 0xAF, abs
LAX_OP 0xBF, absy
LAX_OP 0xA3, indx
LAX_OP 0xB3, indy

%macro SAX_OP 2
OPC %1
    mov eax, r13d
    and eax, r14d
    STORE %2
    NEXT
%endmacro
SAX_OP 0x87, zp
SAX_OP 0x97, zpy
SAX_OP 0x8F, abs
SAX_OP 0x83, indx

OPC 0x0B                        ; ANC
OPC 0x2B
    OPERAND imm
    and r13d, eax
    SETNZ r13
    and bl, ~FLAG_C & 0xFF
    mov eax, r13d
    shr eax, 7
    or bl, al
    NEXT
OPC 0x4B                        ; ALR
    OPERAND imm
    and eax, r13d
    OP_LSR
    mov r13d, eax
    NEXT
OPC 0x6B                        ; ARR
    OPERAND imm
    and eax, r13d
    mov ecx, ebx
    and ecx, FLAG_C
    shl ecx, 7
    shr eax, 1
    or eax, ecx
    mov r13d, eax
    SETNZ r13
    and bl, ~(FLAG_C | FLAG_V) & 0xFF
    test al, 0x40
    jz .nc
    or bl, FLAG_C
.nc:
    mov ecx, eax
    shr ecx, 1
    xor ecx, eax
    test cl, 0x20
    jz .nv
    or bl, FLAG_V
.nv:
    NEXT
OPC 0xCB                        ; SBX
    OPERAND imm
    mov edx, r13d
    and edx, r14d
    sub edx, eax
    and bl, ~FLAG_C & 0xFF
    test edx, 0xFFFFFF00
    jnz .b
    or bl, FLAG_C
.b:
    movzx r14d, dl
    SETNZ r14
    NEXT
OPC 0xAB                        ; LXA
    OPERAND imm
    mov ecx, r13d
    or ecx, 0xEE
    and eax, ecx
    mov r13d, eax
    mov r14d, eax
    SETNZ r13
    NEXT
OPC 0x8B                        ; ANE
    OPERAND imm
    mov ecx, r13d
    or ecx, 0xEE
    and eax, ecx
    and eax, r14d
    mov r13d, eax
    SETNZ r13
    NEXT
OPC 0xBB                        ; LAS
    OPERAND absy
    and eax, esi
    mov r13d, eax
    mov r14d, eax
    mov esi, eax
    SETNZ r13
    NEXT

; SHA, SHX, SHY, TAS: value AND (high byte of base + 1)
%macro SH_STORE 0               ; edx = target, r10d = base, eax = value
    mov ecx, r10d
    shr ecx, 8
    inc ecx
    and eax, ecx
    WR
%endmacro
OPC 0x9B                        ; TAS abs,y
    EA_ABS
    mov r10d, edx
    add edx, r15d
    and edx, 0xFFFF
    mov eax, r13d
    and eax, r14d
    mov esi, eax
    SH_STORE
    NEXT
OPC 0x9F                        ; SHA abs,y
    EA_ABS
    mov r10d, edx
    add edx, r15d
    and edx, 0xFFFF
    mov eax, r13d
    and eax, r14d
    SH_STORE
    NEXT
OPC 0x93                        ; SHA (zp),y
    FETCH
    movzx edi, al
    movzx edx, byte [ram + rdi]
    inc dil
    movzx eax, byte [ram + rdi]
    shl eax, 8
    or edx, eax
    mov r10d, edx
    add edx, r15d
    and edx, 0xFFFF
    mov eax, r13d
    and eax, r14d
    SH_STORE
    NEXT
OPC 0x9C                        ; SHY abs,x
    EA_ABS
    mov r10d, edx
    add edx, r14d
    and edx, 0xFFFF
    mov eax, r15d
    SH_STORE
    NEXT
OPC 0x9E                        ; SHX abs,y
    EA_ABS
    mov r10d, edx
    add edx, r15d
    and edx, 0xFFFF
    mov eax, r14d
    SH_STORE
    NEXT

; Escape to the emulator (opcode 0x22, then an ID byte)
OPC ESC_OPCODE
    call cpu_save_regs          ; cpu_pc points to the ID byte
    call esc_handler            ; eax = 1 if handled
    test eax, eax
    jz .jam
    call cpu_load_regs
    NEXT
.jam:
    call cpu_load_regs
    dec r12w
    mov byte [cpu_jammed], 1
    NEXT

; JAM opcodes: the CPU stops until a reset
OPC 0x02
OPC 0x12
OPC 0x32
OPC 0x42
OPC 0x52
OPC 0x62
OPC 0x72
OPC 0x92
OPC 0xB2
OPC 0xD2
OPC 0xF2
    dec r12w
    mov byte [cpu_jammed], 1
    NEXT

; ---- dispatch table ------------------------------------------------------------
align 8
optable:
%assign i 0
%rep 256
    dq op_%[i]
  %assign i i+1
%endrep
