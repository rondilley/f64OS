; mem.inc - memory map, PIA, cartridges and the I/O dispatcher.
;
; The CPU reads and writes through two tables of 256 page pointers (rmap,
; wmap). A NULL entry means I/O (pages D0-D7). ROM pages have a write
; pointer to trash_page, so writes do nothing. ANTIC reads through amap,
; which differs from rmap only for the 130XE ANTIC bank and the I/O pages.

section .bss
alignb 4096
ram:            resb 65536      ; main RAM (page 0 and page 1 are always here)
xe_ram:         resb 65536      ; 130XE extended RAM: 4 banks of 16K
os_rom:         resb 16384      ; $C000-$FFFF (an 800 OS is at offset 0x1800)
basic_rom:      resb 8192
ff_page:        resb 256        ; unmapped memory reads as $FF
trash_page:     resb 256        ; writes to ROM go here
rmap:           resq 256
wmap:           resq 256
amap:           resq 256

machine_xl:     resb 1          ; 1 = 800XL/130XE, 0 = 400/800
basic_present:  resb 1
basic_on:       resb 1          ; 800: BASIC as a left cartridge
porta_or:       resb 1
porta_ddr:      resb 1
portb_or:       resb 1
portb_ddr:      resb 1
pactl:          resb 1
pbctl:          resb 1
portb_eff:      resb 1          ; XL memory control value
joy_porta:      resb 1          ; joystick input bits, active low
consol_in:      resb 1          ; START/SELECT/OPTION held: bits 0-2
trig_in:        resb 4          ; TRIG0-3 input, 0 = pressed
                resb 3

alignb 8
cart_data:      resq 1          ; cartridge image (or 0)
cart_size:      resd 1
cart_type:      resd 1          ; .CAR type number
cart_bank:      resd 1          ; current bank, -1 = cartridge off
cart_banks:     resd 1          ; number of 8K banks
cart_rd4:       resb 1          ; $8000-$9FFF is cartridge
cart_rd5:       resb 1          ; $A000-$BFFF is cartridge
                resb 2
cart_p80:       resq 1
cart_pa0:       resq 1
section .text

; ---- mapping helpers ---------------------------------------------------------
; map_pages: edi = first page, ecx = count, rdx = base pointer (+256 per page),
;            r8d = which maps: bit 0 rmap, bit 1 wmap, bit 2 amap,
;            bit 3 = ROM (wmap gets trash_page), bit 4 = same page for all
map_pages:
    push rdi
    push rcx
    push rdx
.loop:
    test r8d, 1
    jz .nr
    mov [rmap + rdi*8], rdx
.nr:
    test r8d, 2
    jz .nw
    test r8d, 8
    jz .wram
    lea rax, [trash_page]
    mov [wmap + rdi*8], rax
    jmp .nw
.wram:
    mov [wmap + rdi*8], rdx
.nw:
    test r8d, 4
    jz .na
    mov [amap + rdi*8], rdx
.na:
    test r8d, 16
    jnz .same
    add rdx, 256
.same:
    inc edi
    dec ecx
    jnz .loop
    pop rdx
    pop rcx
    pop rdi
    ret

%macro MAP 4                    ; first page, count, base, flags
    mov edi, %1
    mov ecx, %2
    lea rdx, [%3]
    mov r8d, %4
    call map_pages
%endmacro

M_RAM   equ 1 | 2 | 4
M_ROM   equ 1 | 2 | 4 | 8
M_CPU   equ 1 | 2

; Build rmap, wmap and amap from PORTB, the cartridge and the machine type.
; Keeps all registers.
mem_update_map:
    push rax
    push rcx
    push rdx
    push rdi
    push r8
    push r9

    MAP 0, 256, ram, M_RAM

    cmp byte [machine_xl], 0
    je .no_xe
    ; 130XE: bit 4 = CPU bank on (0), bit 5 = ANTIC bank on (0), bits 2-3 = bank
    movzx r9d, byte [portb_eff]
    mov eax, r9d
    shr eax, 2
    and eax, 3
    shl eax, 14
    lea rdx, [xe_ram]
    add rdx, rax
    mov r9, rdx                 ; r9 = bank base
    test byte [portb_eff], 0x10
    jnz .cpu_main
    mov edi, 0x40
    mov ecx, 64
    mov rdx, r9
    mov r8d, M_CPU
    call map_pages
.cpu_main:
    test byte [portb_eff], 0x20
    jnz .antic_main
    mov edi, 0x40
    mov ecx, 64
    mov rdx, r9
    mov r8d, 4
    call map_pages
.antic_main:
    ; self-test ROM at $5000-$57FF: OS on (bit 0 = 1) and bit 7 = 0
    mov al, [portb_eff]
    and al, 0x81
    cmp al, 0x01
    jne .no_xe
    MAP 0x50, 8, os_rom + 0x1000, M_ROM
.no_xe:

    cmp byte [machine_xl], 0
    jne .not800
    MAP 0xC0, 16, ff_page, M_ROM | 16
.not800:

    ; cartridge, else BASIC
    cmp byte [cart_rd4], 0
    je .no_rd4
    mov edi, 0x80
    mov ecx, 32
    mov rdx, [cart_p80]
    mov r8d, M_ROM
    call map_pages
.no_rd4:
    cmp byte [cart_rd5], 0
    je .no_rd5
    mov edi, 0xA0
    mov ecx, 32
    mov rdx, [cart_pa0]
    mov r8d, M_ROM
    call map_pages
    jmp .os
.no_rd5:
    cmp byte [basic_present], 0
    je .os
    cmp byte [machine_xl], 0
    je .basic800
    test byte [portb_eff], 0x02
    jnz .os
    jmp .basic_map
.basic800:
    cmp byte [basic_on], 0
    je .os
.basic_map:
    MAP 0xA0, 32, basic_rom, M_ROM
.os:
    cmp byte [machine_xl], 0
    je .os_on
    test byte [portb_eff], 0x01
    jz .io
    MAP 0xC0, 16, os_rom, M_ROM
.os_on:
    MAP 0xD8, 40, os_rom + 0x1800, M_ROM
.io:
    xor eax, eax
    mov edi, 0xD0
.io_loop:
    mov [rmap + rdi*8], rax
    mov [wmap + rdi*8], rax
    inc edi
    cmp edi, 0xD8
    jb .io_loop
    MAP 0xD0, 8, ff_page, 4 | 16

    pop r9
    pop r8
    pop rdi
    pop rdx
    pop rcx
    pop rax
    ret

; ---- peek and poke without side effects ------------------------------------

; eax = byte at edx. Keeps all other registers.
mem_peek:
    push rcx
    and edx, 0xFFFF
    mov ecx, edx
    shr ecx, 8
    mov rcx, [rmap + rcx*8]
    test rcx, rcx
    jz .io
    and edx, 0xFF
    movzx eax, byte [rcx + rdx]
    pop rcx
    ret
.io:
    mov eax, 0xFF
    pop rcx
    ret

; Write al to edx as the CPU would, but not to I/O. Keeps all registers.
mem_poke:
    push rcx
    push rdx
    and edx, 0xFFFF
    mov ecx, edx
    shr ecx, 8
    mov rcx, [wmap + rcx*8]
    test rcx, rcx
    jz .io
    and edx, 0xFF
    mov [rcx + rdx], al
.io:
    pop rdx
    pop rcx
    ret

; ---- I/O dispatch -------------------------------------------------------------
; io_read: edx = address (D000-D7FF) -> eax. io_write: edx = address, al = value.
; Both keep all registers except rax, rcx, rdx.

io_read:
    push rdi
    push rsi
    push r8
    push r9
    push r10
    push r11
    and edx, 0xFFFF
    mov ecx, edx
    shr ecx, 8
    cmp ecx, 0xD0
    je .gtia
    cmp ecx, 0xD2
    je .pokey
    cmp ecx, 0xD3
    je .pia
    cmp ecx, 0xD4
    je .antic
    cmp ecx, 0xD5
    je .cart
    mov eax, 0xFF
    jmp .done
.gtia:
    and edx, 0x1F
    call gtia_read
    jmp .done
.pokey:
    and edx, 0x0F
    call pokey_read
    jmp .done
.pia:
    and edx, 3
    call pia_read
    jmp .done
.antic:
    and edx, 0x0F
    call antic_read_reg
    jmp .done
.cart:
    xor eax, eax
    call cart_access
    mov eax, 0xFF
.done:
    movzx eax, al
    pop r11
    pop r10
    pop r9
    pop r8
    pop rsi
    pop rdi
    ret

io_write:
    push rdi
    push rsi
    push r8
    push r9
    push r10
    push r11
    and edx, 0xFFFF
    movzx eax, al
    mov ecx, edx
    shr ecx, 8
    cmp ecx, 0xD0
    je .gtia
    cmp ecx, 0xD2
    je .pokey
    cmp ecx, 0xD3
    je .pia
    cmp ecx, 0xD4
    je .antic
    cmp ecx, 0xD5
    je .cart
    jmp .done
.gtia:
    and edx, 0x1F
    call gtia_write
    jmp .done
.pokey:
    and edx, 0x0F
    call pokey_write
    jmp .done
.pia:
    and edx, 3
    call pia_write
    jmp .done
.antic:
    and edx, 0x0F
    call antic_write_reg
    jmp .done
.cart:
    mov ecx, eax
    mov eax, 1
    call cart_access
.done:
    pop r11
    pop r10
    pop r9
    pop r8
    pop rsi
    pop rdi
    ret

; ---- PIA ------------------------------------------------------------------------

pia_read:                       ; edx = register 0-3 -> al
    cmp edx, 1
    je .portb
    ja .ctl
    test byte [pactl], 4
    jz .ddra
    mov al, [porta_or]
    and al, [porta_ddr]
    mov cl, [porta_ddr]
    not cl
    and cl, [joy_porta]
    or al, cl
    ret
.ddra:
    mov al, [porta_ddr]
    ret
.portb:
    test byte [pbctl], 4
    jz .ddrb
    cmp byte [machine_xl], 0
    je .sticks23
    mov al, [portb_eff]
    ret
.sticks23:
    mov al, 0xFF
    ret
.ddrb:
    mov al, [portb_ddr]
    ret
.ctl:
    cmp edx, 2
    jne .pb
    mov al, [pactl]
    and al, 0x3F
    ret
.pb:
    mov al, [pbctl]
    and al, 0x3F
    ret

pia_write:                      ; edx = register 0-3, al = value
    cmp edx, 1
    je .portb
    ja .ctl
    test byte [pactl], 4
    jz .ddra
    mov [porta_or], al
    ret
.ddra:
    mov [porta_ddr], al
    ret
.portb:
    test byte [pbctl], 4
    jz .ddrb
    mov [portb_or], al
    jmp pia_portb_changed
.ddrb:
    mov [portb_ddr], al
    jmp pia_portb_changed
.ctl:
    cmp edx, 2
    jne .pb
    mov [pactl], al
    ret
.pb:
    mov [pbctl], al
    ; CB2 is the SIO command line: low when bits 5-3 are 110
    and al, 0x38
    cmp al, 0x30
    sete al
    movzx eax, al
    jmp sio_command_line

pia_portb_changed:
    cmp byte [machine_xl], 0
    je .ret
    mov al, [portb_or]
    and al, [portb_ddr]
    mov cl, [portb_ddr]
    not cl
    or al, cl
    cmp al, [portb_eff]
    je .ret
    mov [portb_eff], al
    call mem_update_map
.ret:
    ret

; ---- cartridges -------------------------------------------------------------------

; Set the cartridge mapping for bank eax (-1 = off). Keeps all registers.
cart_set_bank:
    push rax
    push rcx
    push rdx
    mov [cart_bank], eax
    mov byte [cart_rd4], 0
    mov byte [cart_rd5], 0
    cmp dword [cart_type], 0
    je .done
    cmp eax, 0
    jl .done
    mov rdx, [cart_data]
    mov ecx, [cart_type]
    cmp ecx, 2
    je .std16
    cmp ecx, 40
    je .std16
    cmp ecx, 12
    jb .a0only
    cmp ecx, 14
    jbe .xegs
    cmp ecx, 23
    jb .a0only
    cmp ecx, 25
    jbe .xegs
    cmp ecx, 33
    jb .a0only
    cmp ecx, 38
    jbe .xegs
.a0only:
    ; one 8K bank at $A000
    shl rax, 13
    add rax, rdx
    mov [cart_pa0], rax
    mov byte [cart_rd5], 1
    jmp .done
.std16:
    mov [cart_p80], rdx
    lea rax, [rdx + 0x2000]
    mov [cart_pa0], rax
    mov byte [cart_rd4], 1
    mov byte [cart_rd5], 1
    jmp .done
.xegs:
    ; bank at $8000, last bank at $A000
    shl rax, 13
    add rax, rdx
    mov [cart_p80], rax
    mov eax, [cart_banks]
    dec eax
    shl rax, 13
    add rax, rdx
    mov [cart_pa0], rax
    mov byte [cart_rd4], 1
    mov byte [cart_rd5], 1
.done:
    mov al, [cart_rd5]          ; XL: TRIG3 = cartridge present
    cmp byte [machine_xl], 0
    jne .trig3
    mov al, 1                   ; 400/800: joystick 4 trigger, not pressed
.trig3:
    mov [trig_in + 3], al
    call mem_update_map
    pop rdx
    pop rcx
    pop rax
    ret

; Access to $D500-$D5FF. edx = address, eax = 1 for a write, cl = value.
cart_access:
    push rax
    push rdi
    movzx edi, dl               ; edi = low byte of the address
    mov r8d, [cart_type]
    cmp r8d, 0
    je .done
    test eax, eax
    jz .read_or_write
    ; write-only types: XEGS, switchable XEGS, Blizzard
    cmp r8d, 12
    jb .read_or_write
    cmp r8d, 14
    jbe .xegs
    cmp r8d, 23
    jb .read_or_write
    cmp r8d, 25
    jbe .xegs
    cmp r8d, 33
    jb .other_w
    cmp r8d, 38
    jbe .sxegs
.other_w:
    cmp r8d, 40
    jne .read_or_write
    mov eax, -1                 ; Blizzard: any write turns it off
    jmp .set
.xegs:
    movzx eax, cl
    mov edx, [cart_banks]
    dec edx
    and eax, edx
    jmp .set
.sxegs:
    test cl, 0x80
    jnz .off
    jmp .xegs
.read_or_write:
    cmp r8d, 8
    je .williams
    cmp r8d, 9
    je .express
    cmp r8d, 10
    je .diamond
    cmp r8d, 11
    je .sdx
    cmp r8d, 41
    je .amax128
    cmp r8d, 42
    je .amax1m
    jmp .done
.williams:                      ; $D500-$D50F
    cmp edi, 0x10
    jae .done
    test edi, 8
    jnz .off
    mov eax, edi
    and eax, 7
    jmp .set
.express:                       ; $D570-$D57F, inverted bank number
    mov eax, edi
    and eax, 0xF0
    cmp eax, 0x70
    jne .done
    jmp .inverted
.diamond:                       ; $D5D0-$D5DF
    mov eax, edi
    and eax, 0xF0
    cmp eax, 0xD0
    jne .done
    jmp .inverted
.sdx:                           ; $D5E0-$D5EF
    mov eax, edi
    and eax, 0xF0
    cmp eax, 0xE0
    jne .done
.inverted:
    mov eax, edi
    and eax, 0x0F
    xor eax, 7
    cmp eax, 8
    jae .off
    jmp .set
.amax128:                       ; $D500-$D51F
    cmp edi, 0x20
    jae .done
    test edi, 0x10
    jnz .off
    mov eax, edi
    and eax, 0x0F
    jmp .set
.amax1m:                        ; $D500-$D5FF
    test edi, 0x80
    jnz .off
    mov eax, edi
    jmp .set
.off:
    mov eax, -1
.set:
    cmp eax, [cart_banks]
    jl .ok
    cmp eax, -1
    jne .done
.ok:
    call cart_set_bank
.done:
    pop rdi
    pop rax
    ret

; Insert a cartridge. rsi = data, ecx = size, edx = type. eax = 0 if not supported.
cart_insert:
    mov [cart_data], rsi
    mov [cart_size], ecx
    mov [cart_type], edx
    mov eax, ecx
    shr eax, 13
    mov [cart_banks], eax
    cmp eax, 0
    je .bad
    xor eax, eax
    call cart_set_bank
    mov eax, 1
    ret
.bad:
    mov dword [cart_type], 0
    xor eax, eax
    ret

cart_remove:
    mov dword [cart_type], 0
    mov dword [cart_banks], 0
    mov eax, -1
    jmp cart_set_bank

; Supported .CAR types: eax = type -> eax = 1 if supported
cart_supported:
    cmp eax, 1
    je .yes
    cmp eax, 2
    je .yes
    cmp eax, 8
    jb .no
    cmp eax, 14
    jbe .yes
    cmp eax, 23
    jb .no
    cmp eax, 25
    jbe .yes
    cmp eax, 33
    jb .no
    cmp eax, 38
    jbe .yes
    cmp eax, 40
    jb .no
    cmp eax, 42
    jbe .yes
.no:
    xor eax, eax
    ret
.yes:
    mov eax, 1
    ret

; ---- reset --------------------------------------------------------------------

mem_cold_reset:
    push rdi
    push rcx
    push rax
    lea rdi, [ram]
    mov ecx, 65536
    xor eax, eax
    rep stosb
    lea rdi, [xe_ram]
    mov ecx, 65536
    rep stosb
    pop rax
    pop rcx
    pop rdi
    ; fall through
mem_reset_pia:
    mov byte [porta_or], 0
    mov byte [porta_ddr], 0
    mov byte [portb_or], 0
    mov byte [portb_ddr], 0
    mov byte [pactl], 0
    mov byte [pbctl], 0
    mov byte [portb_eff], 0xFF
    call mem_update_map
    ret

; Patch the OS: the SIO routine starts with ESC_SIO, then RTS.
mem_patch_sio:
    movzx eax, byte [os_rom + 0xE459 - 0xC000]
    cmp eax, 0x4C               ; JMP abs
    jne .ret
    movzx eax, word [os_rom + 0xE45A - 0xC000]
    cmp eax, 0xC000
    jb .ret
    cmp eax, 0xFFF0
    jae .ret
    sub eax, 0xC000
    lea rdx, [os_rom]
    ; r8d = sum of the new bytes - sum of the old bytes
    mov r8d, ESC_OPCODE + ESC_SIO + 0x60
    movzx ecx, byte [rdx + rax]
    sub r8d, ecx
    movzx ecx, byte [rdx + rax + 1]
    sub r8d, ecx
    movzx ecx, byte [rdx + rax + 2]
    sub r8d, ecx
    mov byte [rdx + rax], ESC_OPCODE
    mov byte [rdx + rax + 1], ESC_SIO
    mov byte [rdx + rax + 2], 0x60      ; RTS
    ; The XL OS tests its ROM checksums at power-on (a bad sum starts the
    ; self test). Correct the sum for the half that holds the patch:
    ; $C000 for $C000-$DFFF, $FFF8 for $E000-$FFFF.
    ; AltirraOS has no checksums (the words are 0): do not change them.
    cmp byte [machine_xl], 0
    je .ret
    xor ecx, ecx
    cmp eax, 0x2000
    jb .sum
    mov ecx, 0x3FF8
.sum:
    cmp word [rdx + rcx], 0
    je .ret
    add [rdx + rcx], r8w
.ret:
    ret

; Write byte al at offset ecx of os_rom. On the XL, correct the ROM checksum
; of that half ($C000 for $C000-$DFFF, $FFF8 for $E000-$FFFF), but only if the
; ROM has one (AltirraOS has 0 there).
rom_poke:
    push rdx
    push r8
    push r9
    lea rdx, [os_rom]
    movzx r8d, al
    movzx r9d, byte [rdx + rcx]
    sub r8d, r9d                ; delta
    mov [rdx + rcx], al
    cmp byte [machine_xl], 0
    je .done
    xor r9d, r9d
    cmp ecx, 0x2000
    jb .sum
    mov r9d, 0x3FF8
.sum:
    cmp word [rdx + r9], 0
    je .done
    add [rdx + r9], r8w
.done:
    pop r9
    pop r8
    pop rdx
    ret

; The OS waits 9.6 s for the tape leader when it opens the cassette to read.
; The patched SIO reads a record at once, so make the wait 2 frames.
;   AltirraOS: a delay table (low bytes, then high bytes).
;   OS-B:      LDY #$40 / LDX #$02 / LDA #3 / STA CDTMF3
;   XL OS:     LDX PALNTS / LDY ylo,X / LDA yhi,X / ... / LDA #3 / STA CDTMF3
mem_patch_tape_leader:
    push rbx
    lea rdx, [os_rom]
    xor ecx, ecx
    cmp byte [machine_xl], 0
    jne .find
    mov ecx, 0x1800             ; an 800 OS starts at $D800
.find:
    cmp dword [rdx + rcx], 0x0FB44080       ; AltirraOS table
    jne .osb
    cmp dword [rdx + rcx + 4], 0x043C0A78
    jne .osb
    cmp word [rdx + rcx + 8], 0x0002
    jne .osb
    inc ecx
    mov al, 2
    call rom_poke               ; open for read: low byte
    add ecx, 7
    xor eax, eax
    call rom_poke               ; high byte
    jmp .ret
.osb:
    cmp dword [rdx + rcx], 0x02A240A0       ; LDY #$40, LDX #$02
    jne .xl
    cmp dword [rdx + rcx + 4], 0x2A8D03A9   ; LDA #3, STA $022A
    jne .xl
    inc ecx
    mov al, 2
    call rom_poke
    add ecx, 2
    xor eax, eax
    call rom_poke
    jmp .ret
.xl:
    cmp word [rdx + rcx], 0x62A6            ; LDX $62
    jne .next
    cmp byte [rdx + rcx + 2], 0xBC          ; LDY abs,X
    jne .next
    cmp byte [rdx + rcx + 5], 0xBD          ; LDA abs,X
    jne .next
    movzx ebx, word [rdx + rcx + 3]         ; low bytes (NTSC, PAL)
    movzx eax, word [rdx + rcx + 6]         ; high bytes
    sub ebx, 0xC000
    jb .next
    sub eax, 0xC000
    jb .next
    cmp eax, 0x3FF0
    jae .next
    cmp ebx, 0x3FF0
    jae .next
    cmp word [rdx + rcx + 8], 0xA9AA        ; TAX, LDA #3, STA $022A
    jne .next
    cmp word [rdx + rcx + 10], 0x8D03
    jne .next
    cmp word [rdx + rcx + 12], 0x022A
    jne .next
    mov ecx, eax
    xor eax, eax
    call rom_poke
    inc ecx
    call rom_poke
    mov ecx, ebx
    mov al, 2
    call rom_poke
    inc ecx
    call rom_poke
    jmp .ret
.next:
    inc ecx
    cmp ecx, 16384 - 20
    jb .find
.ret:
    pop rbx
    ret
