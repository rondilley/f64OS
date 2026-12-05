; machine.inc - ROMs, program file, boot, the frame loop and the keyboard.

FILE_NONE equ 0
FILE_CART equ 1
FILE_DISK equ 2
FILE_XEX  equ 3
FILE_CAS  equ 4

CONSOL_START  equ 1
CONSOL_SELECT equ 2
CONSOL_OPTION equ 4

section .bss
alignb 8
cycle_base:     resq 1
frame_count:    resd 1
file_kind:      resd 1
want_800:       resb 1          ; user choice: 400/800 machine
want_basic:     resb 1          ; user choice: BASIC on
joy_mode:       resb 1          ; 1 = arrow keys are the joystick
key_consol:     resb 1          ; START/SELECT/OPTION from F2-F4
hold_consol:    resb 1          ; START/OPTION held by the boot sequence
fire_keys:      resb 1          ; bit mask of keys that hold the fire button
cur_key:        resw 1          ; scancode (E0 flag in bit 8) of the Atari key
                resb 1
hold_frames:    resd 1
joy_keys:       resd 1          ; bits: arrows up/down/left/right, keypad dirs
mods:           resd 1          ; bit 0/1 shift L/R, 2/3 ctrl L/R, 4/5 alt L/R
key_pressed:    resb 256        ; pressed state by scancode (+128 for E0)
type_buf:       resb 64         ; autotype queue (KBCODEs)
type_len:       resd 1
type_idx:       resd 1
type_phase:     resd 1
type_timer:     resd 1
tape_state:     resd 1
tape_timer:     resd 1
tape_last:      resd 1
name_buf:       resb 128        ; program file name, zero-terminated
section .text

; ---- ROMs and the program file ----------------------------------------------------

; Copy the OS for the selected machine. rax = 0 or error message.
machine_setup_roms:
    mov r12, [boot_ptr]
    mov byte [machine_xl], 0
    cmp qword [r12 + BOOT_OSXL_SIZE], 16384
    jne .no_xl
    cmp byte [want_800], 0
    jne .no_xl
    mov byte [machine_xl], 1
    mov rsi, [r12 + BOOT_OSXL]
    lea rdi, [os_rom]
    mov ecx, 16384
    rep movsb
    jmp .basic
.no_xl:
    cmp qword [r12 + BOOT_OSB_SIZE], 10240
    jne .no_osb
    mov rsi, [r12 + BOOT_OSB]
    lea rdi, [os_rom + 0x1800]
    mov ecx, 10240
    rep movsb
    jmp .basic
.no_osb:
    ; no 800 OS: use the XL OS if there is one
    cmp qword [r12 + BOOT_OSXL_SIZE], 16384
    jne .no_os
    mov byte [want_800], 0
    jmp machine_setup_roms
.no_os:
    lea rax, [msg_no_os]
    ret
.basic:
    mov byte [basic_present], 0
    cmp qword [r12 + BOOT_BASIC_SIZE], 8192
    jne .patch
    mov rsi, [r12 + BOOT_BASIC]
    lea rdi, [basic_rom]
    mov ecx, 8192
    rep movsb
    mov byte [basic_present], 1
.patch:
    call mem_patch_sio
    call mem_patch_tape_leader
    xor eax, eax
    ret

; 1 if name_buf ends with the string at rsi (lowercase), else 0
name_ends_with:
    push rdi
    push rcx
    mov rdi, rsi
    xor ecx, ecx
.len:
    cmp byte [rdi + rcx], 0
    je .have
    inc ecx
    jmp .len
.have:
    lea rdx, [name_buf]
    xor eax, eax
.nlen:
    cmp byte [rdx + rax], 0
    je .ncmp
    inc eax
    jmp .nlen
.ncmp:
    cmp eax, ecx
    jb .no
    sub eax, ecx
    add rdx, rax
.cmp:
    test ecx, ecx
    jz .yes
    mov al, [rdx]
    cmp al, 'A'
    jb .lc
    cmp al, 'Z'
    ja .lc
    add al, 32
.lc:
    cmp al, [rdi]
    jne .no
    inc rdx
    inc rdi
    dec ecx
    jmp .cmp
.yes:
    mov eax, 1
    pop rcx
    pop rdi
    ret
.no:
    xor eax, eax
    pop rcx
    pop rdi
    ret

; 1 if name_buf contains the string at rsi (case is ignored)
name_contains:
    push rbx
    lea rbx, [name_buf]
.start:
    cmp byte [rbx], 0
    je .no
    xor ecx, ecx
.cmp:
    mov al, [rsi + rcx]
    test al, al
    jz .yes
    mov dl, [rbx + rcx]
    test dl, dl
    jz .no
    cmp al, 'a'
    jb .u1
    cmp al, 'z'
    ja .u1
    sub al, 32
.u1:
    cmp dl, 'a'
    jb .u2
    cmp dl, 'z'
    ja .u2
    sub dl, 32
.u2:
    cmp al, dl
    jne .next
    inc ecx
    jmp .cmp
.next:
    inc rbx
    jmp .start
.yes:
    mov eax, 1
    pop rbx
    ret
.no:
    xor eax, eax
    pop rbx
    ret

; Read the boot block, set up the ROMs and the program file.
; rax = 0 or error message.
machine_init:
    push rbx
    push r12
    push r13
    mov r12, [boot_ptr]
    mov byte [joy_mode], 1
    mov rax, [r12 + BOOT_FLAGS]
    test eax, 1
    setnz byte [want_800]
    test eax, 2
    setnz byte [want_basic]

    ; name
    mov rsi, [r12 + BOOT_NAME]
    mov rcx, [r12 + BOOT_NAME_LEN]
    cmp rcx, 127
    jbe .nl
    mov ecx, 127
.nl:
    lea rdi, [name_buf]
    test rsi, rsi
    jz .noname
    rep movsb
.noname:
    mov byte [rdi], 0

    ; file
    mov dword [file_kind], FILE_NONE
    mov rsi, [r12 + BOOT_FILE]
    mov r13, [r12 + BOOT_FILE_SIZE]
    test r13, r13
    jz .roms
    test rsi, rsi
    jz .roms

    ; tags in the name
    push rsi
    lea rsi, [tag_osb]
    call name_contains
    test eax, eax
    jz .t1
    mov byte [want_800], 1
.t1:
    lea rsi, [tag_basic]
    call name_contains
    test eax, eax
    jz .t2
    mov byte [want_basic], 1
.t2:
    pop rsi

    ; by extension
    push rsi
    lea rsi, [ext_xex]
    call name_ends_with
    mov ebx, eax
    lea rsi, [ext_com]
    call name_ends_with
    or ebx, eax
    lea rsi, [ext_exe]
    call name_ends_with
    or ebx, eax
    lea rsi, [ext_obj]
    call name_ends_with
    or ebx, eax
    pop rsi
    test ebx, ebx
    jnz .xex
    push rsi
    lea rsi, [ext_atr]
    call name_ends_with
    mov ebx, eax
    lea rsi, [ext_xfd]
    call name_ends_with
    or ebx, eax
    pop rsi
    test ebx, ebx
    jnz .disk
    push rsi
    lea rsi, [ext_cas]
    call name_ends_with
    pop rsi
    test eax, eax
    jnz .cas
    ; contents: a XEX header or an ATR header
    cmp word [rsi], 0xFFFF
    je .xex
    cmp word [rsi], 0x0296
    je .disk
    jmp .cart

.xex:
    mov ecx, r13d
    call sio_mount_xex
    test eax, eax
    jz .bad_file
    mov dword [file_kind], FILE_XEX
    jmp .roms
.disk:
    mov ecx, r13d
    call sio_mount_atr
    test eax, eax
    jz .bad_file
    mov dword [file_kind], FILE_DISK
    jmp .roms
.cas:
    mov ecx, r13d
    call sio_mount_cas
    test eax, eax
    jz .bad_file
    mov dword [file_kind], FILE_CAS
    cmp dword [cas_kind], 0
    je .roms
    mov byte [want_basic], 1
    jmp .roms
.cart:
    cmp dword [rsi], 'CART'
    jne .raw
    mov edx, [rsi + 4]
    bswap edx
    mov eax, edx
    push rdx
    call cart_supported
    pop rdx
    test eax, eax
    jz .bad_cart
    lea rcx, [r13 - 16]
    add rsi, 16
    jmp .insert
.raw:
    mov ecx, r13d
    call cart_type_from_raw     ; edx = type, or 0
    test edx, edx
    jz .bad_cart
.insert:
    call cart_insert
    test eax, eax
    jz .bad_cart
    mov dword [file_kind], FILE_CART
.roms:
    call machine_setup_roms
    jmp .ret
.bad_file:
    lea rax, [msg_bad_file]
    jmp .ret
.bad_cart:
    lea rax, [msg_bad_cart]
.ret:
    pop r13
    pop r12
    pop rbx
    ret

; Raw cartridge type from the size (ecx) and the name. edx = type or 0.
cart_type_from_raw:
    xor edx, edx
    cmp ecx, 8192
    jne .s16
    mov edx, 1
    ret
.s16:
    cmp ecx, 16384
    jne .s32
    mov edx, 2
    ret
.s32:
    cmp ecx, 32768
    jne .s64
    mov edx, 12
    ret
.s64:
    cmp ecx, 65536
    jne .s128
    push rsi
    push rcx
    push rbx
    mov ebx, 13                 ; XEGS 64K
    lea rsi, [tag_sparta]
    call name_contains
    test eax, eax
    jz .dia
    mov ebx, 11                 ; SpartaDOS X
    jmp .s64done
.dia:
    lea rsi, [tag_diamond]
    call name_contains
    test eax, eax
    jz .s64done
    mov ebx, 10                 ; Diamond
.s64done:
    mov edx, ebx
    pop rbx
    pop rcx
    pop rsi
    ret
.s128:
    cmp ecx, 131072
    jne .s256
    mov edx, 14
    ret
.s256:
    cmp ecx, 262144
    jne .s512
    mov edx, 23
    ret
.s512:
    cmp ecx, 524288
    jne .s1m
    mov edx, 24
    ret
.s1m:
    cmp ecx, 1048576
    jne .ret
    mov edx, 25
.ret:
    ret

; ---- boot and reset -------------------------------------------------------------------

machine_cold_boot:
    call mem_cold_reset
    ; BASIC on the 800 is a left cartridge (if no other cartridge)
    mov byte [basic_on], 0
    cmp byte [want_basic], 0
    je .nb
    mov byte [basic_on], 1
.nb:
    mov eax, -1
    cmp dword [cart_type], 0
    je .nocart
    xor eax, eax
.nocart:
    call cart_set_bank
    call video_reset
    call pokey_reset
    call sio_reset
    mov dword [audio_rpos], 0
    mov dword [audio_wpos], 0
    mov dword [cpu_n], 0
    mov byte [wsync_req], 0
    mov byte [wsync_next], 0
    mov byte [trig_in], 1
    mov byte [trig_in + 1], 1
    mov byte [trig_in + 2], 1
    cmp byte [machine_xl], 0
    jne .t3
    mov byte [trig_in + 3], 1
.t3:
    mov byte [joy_porta], 0xFF
    call cpu_reset
    mov dword [frame_count], 0
    mov dword [type_len], 0
    mov dword [type_idx], 0
    mov dword [type_phase], 0
    mov dword [tape_state], 0
    ; console keys held at power-on
    mov byte [hold_consol], 0
    mov dword [hold_frames], 0
    cmp byte [machine_xl], 0
    je .start
    cmp byte [want_basic], 0
    jne .start
    mov byte [hold_consol], CONSOL_OPTION     ; XL: BASIC off
    mov dword [hold_frames], 60
.start:
    cmp dword [file_kind], FILE_CAS
    jne .ret
    cmp dword [cas_kind], 0
    jne .tape_basic
    or byte [hold_consol], CONSOL_START       ; cassette boot
    mov dword [hold_frames], 600
    mov dword [tape_state], 1
    mov dword [tape_timer], 150     ; the OS reads START before this frame
    ret
.tape_basic:
    mov dword [tape_state], 10
    mov dword [tape_timer], 150
.ret:
    ret

; RESET key: XL resets the CPU; the 400/800 gives an NMI (NMIST bit 5).
machine_warm_reset:
    cmp byte [machine_xl], 0
    je .nmi
    call mem_reset_pia
    mov eax, -1
    cmp dword [cart_type], 0
    je .nc
    xor eax, eax
.nc:
    call cart_set_bank
    call cpu_reset
    ret
.nmi:
    or byte [nmist], 0x20
    mov byte [nmi_due], 1
    mov dword [nmi_type], 3
    ret

; ---- frame --------------------------------------------------------------------------------

machine_run_frame:
    push rbx
    xor ebx, ebx
.line:
    mov [cur_line], ebx
    call antic_begin_line
    call cpu_run_line
    call antic_end_line
    call pokey_line_sample
    add qword [cycle_base], CYCLES_PER_LINE
    inc ebx
    cmp ebx, LINES_PER_FRAME
    jb .line
    inc dword [frame_count]
    pop rbx
    ret

; Input for this frame: joystick, console keys, boot sequences, autotype.
machine_frame_input:
    ; joystick 0: active-low bits in PORTA
    mov eax, [joy_keys]
    mov ecx, eax
    shr ecx, 4                  ; keypad directions
    or ecx, eax
    and ecx, 0x0F
    xor ecx, 0xFF               ; stick 1 = not pressed
    mov [joy_porta], cl
    xor eax, eax
    cmp byte [fire_keys], 0
    sete al
    mov [trig_in], al

    ; console keys and the boot holds
    cmp dword [hold_frames], 0
    je .nohold
    dec dword [hold_frames]
    jnz .nohold
    mov byte [hold_consol], 0
.nohold:
    mov al, [key_consol]
    or al, [hold_consol]
    mov [consol_in], al

    call machine_tape_script
    call machine_autotype
    ret

; Cassette sequences:
;   boot tape:  START held at power-on, then a key for the beep.
;   BASIC tape: type CLOAD (or ENTER "C:"), a key for the beep, then RUN.
machine_tape_script:
    mov eax, [tape_state]
    test eax, eax
    jz .ret
    cmp dword [tape_timer], 0
    je .due
    dec dword [tape_timer]
    ret
.due:
    cmp eax, 1
    je .boot_key
    cmp eax, 2
    je .watch
    cmp eax, 10
    je .type_load
    cmp eax, 11
    je .basic_key
    cmp eax, 12
    je .wait_end
    cmp eax, 13
    je .type_run
    mov dword [tape_state], 0
.ret:
    ret
.boot_key:
    ; press a key until the tape starts
    cmp dword [cas_reads], 0
    jne .booted
    ; The OS read START at power-on. Release it: the XL OS waits for the
    ; release before it reads the tape.
    and byte [hold_consol], ~CONSOL_START & 0xFF
    mov eax, 0x21               ; SPACE
    call type_key
    mov dword [tape_timer], 60
    ret
.booted:
    mov byte [hold_consol], 0
    mov dword [hold_frames], 0
    jmp .watch_start
.watch:
    ; A loader can open the tape again (the OS beeps and waits for a key).
    ; Press SPACE when the tape is idle, until all of the tape is read.
    cmp dword [cas_done], 0
    jne .tape_end
    mov eax, [cas_reads]
    cmp eax, [tape_last]
    jne .watch_start
    mov eax, 0x21               ; SPACE
    call type_key
.watch_start:
    mov eax, [cas_reads]
    mov [tape_last], eax
    mov dword [tape_state], 2
    mov dword [tape_timer], 90
    ret
.tape_end:
    mov dword [tape_state], 0
    ret
.type_load:
    lea rsi, [str_cload]
    cmp dword [cas_kind], 2
    jne .tl
    lea rsi, [str_enter]
.tl:
    call input_type
    mov dword [tape_state], 11
    mov dword [tape_timer], 90
    ret
.basic_key:
    cmp dword [cas_reads], 0
    jne .loading
    mov eax, 0x21
    call type_key
    mov dword [tape_timer], 60
    ret
.loading:
    mov dword [tape_state], 12
    mov eax, [cas_reads]
    mov [tape_last], eax
    mov dword [tape_timer], 120
    ret
.wait_end:
    ; the load is done at the last record, or after 2 s with no read
    cmp dword [cas_done], 0
    jne .loaded
    mov eax, [cas_reads]
    cmp eax, [tape_last]
    je .loaded
    mov [tape_last], eax
    mov dword [tape_timer], 120
    ret
.loaded:
    mov dword [tape_state], 13
    mov dword [tape_timer], 30
    ret
.type_run:
    lea rsi, [str_run]
    call input_type
    mov dword [tape_state], 0
    ret

; Queue one KBCODE (al) for autotype.
type_key:
    mov ecx, [type_len]
    cmp ecx, 64
    jae .ret
    mov [type_buf + rcx], al
    inc dword [type_len]
.ret:
    ret

; Queue the zero-terminated ASCII string at rsi.
input_type:
.l:
    movzx eax, byte [rsi]
    test eax, eax
    jz .ret
    inc rsi
    cmp eax, 0x7F
    jae .l
    movzx eax, byte [ascii_kbcode + rax]
    cmp eax, 0xFF
    je .l
    call type_key
    jmp .l
.ret:
    ret

; One autotype step per frame: 3 frames down, 3 frames up.
machine_autotype:
    mov ecx, [type_idx]
    cmp ecx, [type_len]
    jb .active
    mov dword [type_len], 0
    mov dword [type_idx], 0
    ret
.active:
    cmp dword [type_timer], 0
    je .step
    dec dword [type_timer]
    ret
.step:
    cmp dword [type_phase], 0
    jne .release
    movzx eax, byte [type_buf + rcx]
    push rax
    shr eax, 6
    and eax, 1
    call pokey_shift
    pop rax
    call pokey_key_down
    mov dword [type_phase], 1
    mov dword [type_timer], 3
    ret
.release:
    call pokey_key_up
    xor eax, eax
    call pokey_shift
    mov dword [type_phase], 0
    mov dword [type_timer], 3
    inc dword [type_idx]
    ret

; ---- keyboard ---------------------------------------------------------------------------
; key_event: ecx = scancode (0-7F), edi = 1 after E0, edx = 1 for release.

MOD_SHIFT equ 3
MOD_CTRL  equ 12

key_event:
    push rbx
    push r12
    push r13
%ifdef KEYDEBUG
    push rax
    push rcx
    push rdx
    mov eax, edi
    shl eax, 8
    or eax, ecx
    shl edx, 12
    or eax, edx
    mov ecx, 4
    call dbg_hex
    mov al, ' '
    call dbg_putc
    pop rdx
    pop rcx
    pop rax
%endif
    mov r12d, ecx
    mov r13d, edx
    mov ebx, ecx
    test edi, edi
    jz .noe0
    or ebx, 0x80                ; ebx = key index (E0 keys at +128)
.noe0:
    ; repeated make codes (typematic) do nothing
    test r13d, r13d
    jnz .rel
    cmp byte [key_pressed + rbx], 0
    jne .done
    mov byte [key_pressed + rbx], 1
    jmp .go
.rel:
    mov byte [key_pressed + rbx], 0
.go:
    ; modifiers
    cmp ebx, 0x2A
    je .lshift
    cmp ebx, 0x36
    je .rshift
    cmp ebx, 0x1D
    je .lctrl
    cmp ebx, 0x9D
    je .rctrl
    cmp ebx, 0x38
    je .lalt
    cmp ebx, 0xB8
    je .ralt
    ; joystick: keypad (always), arrows (joystick mode)
    cmp ebx, 0x48
    je .kp_up
    cmp ebx, 0x50
    je .kp_down
    cmp ebx, 0x4B
    je .kp_left
    cmp ebx, 0x4D
    je .kp_right
    cmp ebx, 0x47
    je .kp_ul
    cmp ebx, 0x49
    je .kp_ur
    cmp ebx, 0x4F
    je .kp_dl
    cmp ebx, 0x51
    je .kp_dr
    cmp ebx, 0x52
    je .fire_kp0
    cmp ebx, 0x4C
    je .fire_kp5
    cmp byte [joy_mode], 0
    je .not_joy
    cmp ebx, 0xC8
    je .ar_up
    cmp ebx, 0xD0
    je .ar_down
    cmp ebx, 0xCB
    je .ar_left
    cmp ebx, 0xCD
    je .ar_right
.not_joy:
    ; function keys
    cmp ebx, 0x3C
    je .f2
    cmp ebx, 0x3D
    je .f3
    cmp ebx, 0x3E
    je .f4
    test r13d, r13d
    jnz .release_key
    cmp ebx, 0x3B
    je .f1
    cmp ebx, 0x3F
    je .f5
    cmp ebx, 0x40
    je .f6
    cmp ebx, 0x41
    je .f7
    cmp ebx, 0x42
    je .f8
    cmp ebx, 0x43
    je .f9
    cmp ebx, 0x44
    je .f10
    cmp ebx, 0x58
    je .f12
    ; an Atari key
    call scancode_kbcode        ; ebx = key -> eax = KBCODE or -1
    cmp eax, -1
    je .done
    mov [cur_key], bx
    push rax
    xor eax, eax
    test dword [mods], MOD_SHIFT
    setnz al
    test dword [rsp], 0x40
    jz .sh
    mov eax, 1
.sh:
    call pokey_shift
    pop rax
    call pokey_key_down
    jmp .done
.release_key:
    cmp [cur_key], bx
    jne .done
    mov word [cur_key], 0xFFFF
    call pokey_key_up
    jmp .done

%macro MODBIT 1
    mov eax, %1
    test r13d, r13d
    jnz %%clr
    or [mods], eax
    jmp %%upd
%%clr:
    not eax
    and [mods], eax
%%upd:
%endmacro

.lshift:
    MODBIT 1
    jmp .shift_upd
.rshift:
    MODBIT 2
.shift_upd:
    xor eax, eax
    test dword [mods], MOD_SHIFT
    setnz al
    call pokey_shift
    jmp .done
.lctrl:
    MODBIT 4
    jmp .done
.rctrl:
    MODBIT 8
    mov eax, 1
    jmp .fire
.lalt:
    MODBIT 16
    mov eax, 2
    jmp .fire
.ralt:
    MODBIT 32
    mov eax, 4
    jmp .fire
.fire_kp0:
    mov eax, 8
    jmp .fire
.fire_kp5:
    mov eax, 16
.fire:
    test r13d, r13d
    jnz .fire_up
    or [fire_keys], al
    jmp .done
.fire_up:
    not al
    and [fire_keys], al
    jmp .done

; joystick bits: arrows 0-3, keypad 4-7 (up, down, left, right)
%macro JOYBIT 1
    mov eax, %1
    test r13d, r13d
    jnz %%up
    or [joy_keys], eax
    jmp .done
%%up:
    not eax
    and [joy_keys], eax
    jmp .done
%endmacro
.kp_up:
    JOYBIT 0x10
.kp_down:
    JOYBIT 0x20
.kp_left:
    JOYBIT 0x40
.kp_right:
    JOYBIT 0x80
.kp_ul:
    JOYBIT 0x50
.kp_ur:
    JOYBIT 0x90
.kp_dl:
    JOYBIT 0x60
.kp_dr:
    JOYBIT 0xA0
.ar_up:
    JOYBIT 0x01
.ar_down:
    JOYBIT 0x02
.ar_left:
    JOYBIT 0x04
.ar_right:
    JOYBIT 0x08

%macro CONSOLBIT 1
    mov al, %1
    test r13d, r13d
    jnz %%up
    or [key_consol], al
    jmp .done
%%up:
    not al
    and [key_consol], al
    jmp .done
%endmacro
.f2:
    CONSOLBIT CONSOL_OPTION
.f3:
    CONSOLBIT CONSOL_SELECT
.f4:
    CONSOLBIT CONSOL_START

.f1:
    lea rsi, [msg_help2]
    call osd_message
    jmp .done
.f5:
    test dword [mods], MOD_SHIFT
    jnz .cold
    call machine_warm_reset
    lea rsi, [msg_reset]
    call osd_message
    jmp .done
.cold:
    call machine_cold_boot
    lea rsi, [msg_cold]
    call osd_message
    jmp .done
.f6:
    mov eax, 0x11               ; HELP
    mov word [cur_key], 0x40
    call pokey_key_down
    jmp .done
.f7:
    call pokey_break
    jmp .done
.f8:
    xor byte [joy_mode], 1
    mov dword [joy_keys], 0
    lea rsi, [msg_joy_on]
    cmp byte [joy_mode], 0
    jne .f8m
    lea rsi, [msg_joy_off]
.f8m:
    call osd_message
    jmp .done
.f9:
    xor byte [want_800], 1
    call machine_setup_roms
    test rax, rax
    jz .f9ok
    xor byte [want_800], 1
    call machine_setup_roms
.f9ok:
    call machine_cold_boot
    lea rsi, [msg_xl]
    cmp byte [machine_xl], 0
    jne .f9m
    lea rsi, [msg_800]
.f9m:
    call osd_message
    jmp .done
.f10:
    xor byte [want_basic], 1
    call machine_cold_boot
    lea rsi, [msg_basic_on]
    cmp byte [want_basic], 0
    jne .f10m
    lea rsi, [msg_basic_off]
.f10m:
    call osd_message
    jmp .done
.f12:
    mov byte [quit_req], 1
.done:
    pop r13
    pop r12
    pop rbx
    ret

; KBCODE for key ebx (E0 keys +128) with the current modifiers. eax = -1 if none.
scancode_kbcode:
    ; special keys first
    cmp ebx, 0x1C
    je .ret_c
    cmp ebx, 0x9C               ; keypad Enter
    je .ret_c
    cmp ebx, 0x0E
    je .back
    cmp ebx, 0x0F
    je .tab
    cmp ebx, 0x01
    je .esc
    cmp ebx, 0x3A
    je .caps
    cmp ebx, 0xD3
    je .del
    cmp ebx, 0xD2
    je .ins
    cmp ebx, 0xC7
    je .home
    cmp ebx, 0xCF
    je .end
    cmp ebx, 0xC9
    je .pgup
    cmp ebx, 0xC8
    je .up
    cmp ebx, 0xD0
    je .down
    cmp ebx, 0xCB
    je .left
    cmp ebx, 0xCD
    je .right
    cmp ebx, 0x80
    jae .none
    ; printable: PC character -> Atari key
    test dword [mods], MOD_CTRL
    jnz .ctrl
    movzx eax, byte [sc_ascii + rbx]
    test dword [mods], MOD_SHIFT
    jz .lo
    movzx eax, byte [sc_ascii_sh + rbx]
.lo:
    test eax, eax
    jz .none
    movzx eax, byte [ascii_kbcode + rax]
    cmp eax, 0xFF
    je .none
    ret
.ctrl:
    movzx eax, byte [sc_ascii + rbx]
    test eax, eax
    jz .none
    movzx eax, byte [ascii_kbcode + rax]
    cmp eax, 0xFF
    je .none
    and eax, 0x3F
    or eax, 0x80
    test dword [mods], MOD_SHIFT
    jz .r
    or eax, 0x40
.r:
    ret
.ret_c:
    mov eax, 0x0C
    jmp .mod
.back:
    mov eax, 0x34
    jmp .mod
.tab:
    mov eax, 0x2C
    jmp .mod
.esc:
    mov eax, 0x1C
    jmp .mod
.caps:
    mov eax, 0x3C
    jmp .mod
.del:
    mov eax, 0xB4               ; CTRL+BACKSPACE: delete character
    ret
.ins:
    mov eax, 0xB7               ; CTRL+>: insert character
    ret
.home:
    mov eax, 0x76               ; SHIFT+<: CLEAR
    ret
.end:
    mov eax, 0x27               ; Atari (inverse) key
    ret
.pgup:
    mov eax, 0x11               ; HELP
    ret
.up:
    mov eax, 0x8E
    ret
.down:
    mov eax, 0x8F
    ret
.left:
    mov eax, 0x86
    ret
.right:
    mov eax, 0x87
    ret
.mod:
    test dword [mods], MOD_SHIFT
    jz .m1
    or eax, 0x40
.m1:
    test dword [mods], MOD_CTRL
    jz .m2
    or eax, 0x80
.m2:
    ret
.none:
    mov eax, -1
    ret

; ---- tables -------------------------------------------------------------------------------

; US PC set-1 scancode -> ASCII (unshifted, shifted)
sc_ascii:
    db 0, 0, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', 0, 0
    db 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', 0, 0, 'a', 's'
    db 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', 0x27, '`', 0, '\', 'z', 'x', 'c', 'v'
    db 'b', 'n', 'm', ',', '.', '/', 0, '*', 0, ' ', 0, 0, 0, 0, 0, 0
    db 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, '-', 0, 0, 0, '+', 0
    times 128 - 0x50 db 0
sc_ascii_sh:
    db 0, 0, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', 0, 0
    db 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', 0, 0, 'A', 'S'
    db 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0, '|', 'Z', 'X', 'C', 'V'
    db 'B', 'N', 'M', '<', '>', '?', 0, '*', 0, ' ', 0, 0, 0, 0, 0, 0
    db 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, '-', 0, 0, 0, '+', 0
    times 128 - 0x50 db 0

; ASCII -> Atari KBCODE (0x40 = SHIFT). 0xFF = no key. 13 = RETURN.
ascii_kbcode:
    times 13 db 0xFF
    db 0x0C                                         ; CR
    times 32 - 14 db 0xFF
    ;   sp    !     "     #     $     %     &     '
    db 0x21, 0x5F, 0x5E, 0x5A, 0x58, 0x5D, 0x5B, 0x73
    ;   (     )     *     +     ,     -     .     /
    db 0x70, 0x72, 0x07, 0x06, 0x20, 0x0E, 0x22, 0x26
    ;   0     1     2     3     4     5     6     7
    db 0x32, 0x1F, 0x1E, 0x1A, 0x18, 0x1D, 0x1B, 0x33
    ;   8     9     :     ;     <     =     >     ?
    db 0x35, 0x30, 0x42, 0x02, 0x36, 0x0F, 0x37, 0x66
    ;   @     A     B     C     D     E     F     G
    db 0x75, 0x7F, 0x55, 0x52, 0x7A, 0x6A, 0x78, 0x7D
    ;   H     I     J     K     L     M     N     O
    db 0x79, 0x4D, 0x41, 0x45, 0x40, 0x65, 0x63, 0x48
    ;   P     Q     R     S     T     U     V     W
    db 0x4A, 0x6F, 0x68, 0x7E, 0x6D, 0x4B, 0x50, 0x6E
    ;   X     Y     Z     [     \     ]     ^     _
    db 0x56, 0x6B, 0x57, 0x60, 0x46, 0x62, 0x47, 0x4E
    ;   `     a     b     c     d     e     f     g
    db 0xFF, 0x3F, 0x15, 0x12, 0x3A, 0x2A, 0x38, 0x3D
    ;   h     i     j     k     l     m     n     o
    db 0x39, 0x0D, 0x01, 0x05, 0x00, 0x25, 0x23, 0x08
    ;   p     q     r     s     t     u     v     w
    db 0x0A, 0x2F, 0x28, 0x3E, 0x2D, 0x0B, 0x10, 0x2E
    ;   x     y     z     {     |     }     ~
    db 0x16, 0x2B, 0x17, 0xFF, 0x4F, 0xFF, 0xFF, 0xFF

ext_xex: db ".xex", 0
ext_com: db ".com", 0
ext_exe: db ".exe", 0
ext_obj: db ".obj", 0
ext_atr: db ".atr", 0
ext_xfd: db ".xfd", 0
ext_cas: db ".cas", 0
tag_osb: db "[OSb]", 0
tag_basic: db "[Basic]", 0
tag_sparta: db "Sparta", 0
tag_diamond: db "Diamond", 0
str_cload: db "CLOAD", 13, 0
str_enter: db 'ENTER "C:"', 13, 0
str_run: db "RUN", 13, 0

msg_no_os:     db "ATARI: no OS ROM. Put ATARIXL.ROM or ATARIOSB.ROM in /atari/roms.", 0
msg_bad_file:  db "ATARI: the file is not a valid XEX, ATR or CAS file.", 0
msg_bad_cart:  db "ATARI: cartridge type is not supported.", 0
msg_help2:     db "F8 JOY F9 XL/800 F10 BASIC SHIFT+F5 COLD", 0
msg_reset:     db "RESET", 0
msg_cold:      db "COLD START", 0
msg_joy_on:    db "ARROW KEYS = JOYSTICK", 0
msg_joy_off:   db "ARROW KEYS = CURSOR KEYS", 0
msg_xl:        db "MACHINE: 130XE", 0
msg_800:       db "MACHINE: 800", 0
msg_basic_on:  db "BASIC ON", 0
msg_basic_off: db "BASIC OFF", 0
