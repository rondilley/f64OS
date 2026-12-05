; sio.inc - serial devices: disk drive D1 (ATR, XFD, and a virtual boot
; disk for XEX files) and the cassette recorder (CAS).
;
; Two paths:
; 1. The OS SIO routine starts with ESC_SIO (see mem_patch_sio). The
;    handler reads the device control block at $0300 and copies the data
;    at once. This path serves the OS, DOS and most loaders, and the
;    cassette.
; 2. Programs with their own SIO code talk to POKEY. The drive here gets
;    the command frame from SEROUT (command line from PIA PBCTL) and sends
;    ACK, COMPLETE, the data and the checksum to SERIN at 19200 baud.

DCB_DEVIC equ 0x300
DCB_UNIT  equ 0x301
DCB_COMND equ 0x302
DCB_STATS equ 0x303
DCB_BUF   equ 0x304
DCB_BYT   equ 0x308
DCB_AUX1  equ 0x30A
DCB_AUX2  equ 0x30B

SIO_OK      equ 0x01
SIO_TIMEOUT equ 0x8A
SIO_NAK     equ 0x8B
SIO_ERROR   equ 0x90

DISK_NONE equ 0
DISK_IMG  equ 1
DISK_XEX  equ 2

BYTE_CYCLES equ 940             ; one byte at 19200 baud

section .bss
alignb 8
disk_data:      resq 1          ; sector data (after the ATR header)
disk_bytes:     resd 1
disk_kind:      resd 1
disk_secsize:   resd 1          ; 128 or 256
disk_sectors:   resd 1
disk_padded:    resd 1          ; 1 = 256-byte images with 256-byte boot sectors
xex_data:       resq 1
xex_size:       resd 1
xex_pos:        resd 1
xex_first:      resd 1
cas_data:       resq 1
cas_size:       resd 1
cas_pos:        resd 1          ; offset of the next chunk
cas_kind:       resd 1          ; 0 = boot tape, 1 = CLOAD, 2 = ENTER
cas_reads:      resd 1
cas_done:       resd 1
cas_total:      resd 1
disk_reads:     resd 1
sio_next:       resq 1          ; time of the next byte to SERIN (0 = none)
sio_out_t:      resq 1
sio_out_len:    resd 1
sio_out_idx:    resd 1
sio_cmd_on:     resd 1          ; command line asserted
sio_cmd_len:    resd 1
sio_wr_need:    resd 1          ; bytes still expected in a write data frame
sio_wr_len:     resd 1
sio_wr_sector:  resd 1
sio_cmd:        resb 8
sio_out:        resb 300
sio_wr_buf:     resb 300
sector_buf:     resb 256
section .text

; ---- disk image -------------------------------------------------------------

; Mount a disk image: rsi = file data, ecx = file size. eax = 1 if valid.
sio_mount_atr:
    cmp ecx, 16
    jb .xfd
    cmp word [rsi], 0x0296
    jne .xfd
    movzx eax, word [rsi + 4]   ; sector size
    cmp eax, 256
    je .ss_ok
    mov eax, 128
.ss_ok:
    mov [disk_secsize], eax
    lea rdx, [rsi + 16]
    mov [disk_data], rdx
    sub ecx, 16
    jmp .geometry
.xfd:
    mov [disk_data], rsi
    mov dword [disk_secsize], 128
    cmp ecx, 183936             ; 720 sectors of 256 bytes, padded
    jne .geometry
    mov dword [disk_secsize], 256
.geometry:
    mov [disk_bytes], ecx
    mov dword [disk_padded], 0
    mov eax, ecx
    cmp dword [disk_secsize], 256
    je .dd
    shr eax, 7
    jmp .set
.dd:
    test ecx, 0xFF
    jnz .dd_std
    mov dword [disk_padded], 1
    shr eax, 8
    jmp .set
.dd_std:
    sub eax, 384
    jb .bad
    shr eax, 8
    add eax, 3
.set:
    mov [disk_sectors], eax
    test eax, eax
    jz .bad
    mov dword [disk_kind], DISK_IMG
    mov eax, 1
    ret
.bad:
    mov dword [disk_kind], DISK_NONE
    xor eax, eax
    ret

; Sector ecx -> rdx = address in the image, eax = size (0 if no sector).
disk_sector_addr:
    xor eax, eax
    cmp ecx, 1
    jb .ret
    cmp ecx, [disk_sectors]
    ja .ret
    mov rdx, [disk_data]
    lea eax, [rcx - 1]
    cmp dword [disk_secsize], 256
    je .dd
    shl eax, 7
    add rdx, rax
    mov eax, 128
    ret
.dd:
    cmp dword [disk_padded], 0
    jne .padded
    cmp ecx, 3
    ja .dd_big
    shl eax, 7
    add rdx, rax
    mov eax, 128
    ret
.dd_big:
    sub eax, 3
    shl eax, 8
    add eax, 384
    add rdx, rax
    mov eax, 256
    ret
.padded:
    shl eax, 8
    add rdx, rax
    mov eax, 256
    cmp ecx, 3
    ja .ret
    mov eax, 128
.ret:
    ret

; Read sector ecx into sector_buf. eax = size, or 0 if there is no sector.
disk_read_sector:
    push rsi
    push rdi
    push rcx
    cmp dword [disk_kind], DISK_XEX
    je .xex
    cmp dword [disk_kind], DISK_IMG
    jne .none
    call disk_sector_addr
    test eax, eax
    jz .none
    mov rsi, rdx
    lea rdi, [sector_buf]
    mov ecx, eax
    push rax
    rep movsb
    pop rax
    jmp .ret
.xex:
    ; sector 1 = the boot loader, the others are empty
    cmp ecx, 1
    jb .none
    cmp ecx, 720
    ja .none
    lea rdi, [sector_buf]
    xor eax, eax
    mov ecx, 128
    rep stosb
    pop rcx
    push rcx
    cmp ecx, 1
    jne .xex_size
    lea rsi, [xex_boot_sector]
    lea rdi, [sector_buf]
    mov ecx, xex_boot_end - xex_boot_sector
    rep movsb
.xex_size:
    mov eax, 128
    jmp .ret
.none:
    xor eax, eax
.ret:
    inc dword [disk_reads]
    pop rcx
    pop rdi
    pop rsi
    ret

; Write sector_buf to sector ecx. eax = 1 if done.
disk_write_sector:
    push rsi
    push rdi
    push rcx
    cmp dword [disk_kind], DISK_IMG
    jne .no
    call disk_sector_addr
    test eax, eax
    jz .no
    mov rdi, rdx
    lea rsi, [sector_buf]
    mov ecx, eax
    rep movsb
    mov eax, 1
    jmp .ret
.no:
    xor eax, eax
.ret:
    pop rcx
    pop rdi
    pop rsi
    ret

disk_status_bytes:              ; sector_buf = 4 status bytes
    mov byte [sector_buf], 0x10 ; motor on
    cmp dword [disk_secsize], 256
    jne .sd
    or byte [sector_buf], 0x20
.sd:
    cmp dword [disk_sectors], 1040
    jne .ed
    or byte [sector_buf], 0x80
.ed:
    mov byte [sector_buf + 1], 0xFF
    mov byte [sector_buf + 2], 0xE0
    mov byte [sector_buf + 3], 0x00
    ret

disk_percom_bytes:              ; sector_buf = 12 PERCOM bytes
    mov byte [sector_buf], 40   ; tracks
    mov byte [sector_buf + 1], 0
    mov eax, [disk_sectors]
    xor edx, edx
    mov ecx, 40
    div ecx
    mov [sector_buf + 2], ah
    mov [sector_buf + 3], al
    mov byte [sector_buf + 4], 0
    mov byte [sector_buf + 5], 0
    cmp dword [disk_secsize], 256
    jne .fm
    mov byte [sector_buf + 5], 4
.fm:
    mov eax, [disk_secsize]
    mov [sector_buf + 6], ah
    mov [sector_buf + 7], al
    mov byte [sector_buf + 8], 0xFF
    mov dword [sector_buf + 9], 0
    ret

; ---- XEX virtual boot disk ----------------------------------------------------

; Boot sector, loaded at $0700. The loop calls ESC_XEXLOAD until the end
; of the file; it calls INITAD after each segment that sets it, then
; jumps to RUNAD.
xex_boot_sector:
    db 0x00, 0x01, 0x00, 0x07, 0x16, 0x07   ; flags, 1 sector, $0700, init $0716
    db ESC_OPCODE, ESC_XEXLOAD              ; $0706
    db 0xB0, 0x06                           ; $0708 BCS $0710
    db 0x20, 0x13, 0x07                     ; $070A JSR $0713
    db 0x4C, 0x06, 0x07                     ; $070D JMP $0706
    db 0x6C, 0xE0, 0x02                     ; $0710 JMP ($02E0)
    db 0x6C, 0xE2, 0x02                     ; $0713 JMP ($02E2)
    db 0x60                                 ; $0716 RTS
xex_boot_end:

sio_mount_xex:                  ; rsi = data, ecx = size. eax = 1 if valid.
    xor eax, eax
    cmp ecx, 6
    jb .ret
    cmp word [rsi], 0xFFFF
    jne .ret
    mov [xex_data], rsi
    mov [xex_size], ecx
    mov dword [xex_pos], 0
    mov dword [xex_first], 1
    mov dword [disk_kind], DISK_XEX
    mov dword [disk_secsize], 128
    mov dword [disk_sectors], 720
    mov eax, 1
.ret:
    ret

; byte at xex_pos -> eax, or -1 at the end
xex_byte:
    mov eax, [xex_pos]
    cmp eax, [xex_size]
    jae .end
    inc dword [xex_pos]
    mov rdx, [xex_data]
    movzx eax, byte [rdx + rax]
    ret
.end:
    mov eax, -1
    ret

; word -> eax, or -1
xex_word:
    call xex_byte
    cmp eax, -1
    je .ret
    mov r8d, eax
    call xex_byte
    cmp eax, -1
    je .ret
    shl eax, 8
    or eax, r8d
.ret:
    ret

; ESC_XEXLOAD: load segments until one sets INITAD (C = 0) or the end (C = 1).
sio_xex_load_call:
    push rbx
    push r12
    push r13
    inc dword [cpu_pc]          ; skip the ID byte
.segment:
    call xex_word
    cmp eax, -1
    je .eof
    cmp eax, 0xFFFF
    jne .start
    call xex_word
    cmp eax, -1
    je .eof
.start:
    mov r12d, eax               ; start
    call xex_word
    cmp eax, -1
    je .eof
    mov r13d, eax               ; end
    cmp r13d, r12d
    jb .eof
    cmp dword [xex_first], 0
    je .copy
    mov dword [xex_first], 0
    mov eax, r12d               ; default RUNAD = first segment
    mov [ram + 0x2E0], ax
.copy:
    mov ebx, r12d
.copy_loop:
    call xex_byte
    cmp eax, -1
    je .eof
    mov edx, ebx
    call mem_poke
    inc ebx
    cmp ebx, r13d
    jbe .copy_loop
    ; did the segment write INITAD ($02E2-$02E3)?
    cmp r12d, 0x2E3
    ja .segment
    cmp r13d, 0x2E2
    jb .segment
    and byte [cpu_p], ~FLAG_C & 0xFF
    jmp .ret
.eof:
    or byte [cpu_p], FLAG_C
.ret:
    mov eax, 1
    pop r13
    pop r12
    pop rbx
    ret

; ---- cassette -------------------------------------------------------------------

sio_mount_cas:                  ; rsi = data, ecx = size. eax = 1 if valid.
    xor eax, eax
    cmp ecx, 8
    jb .ret
    mov [cas_data], rsi
    mov [cas_size], ecx
    mov dword [cas_pos], 0
    mov dword [cas_reads], 0
    mov dword [cas_done], 0
    ; kind from the first data record: bytes 3-4 of the record
    mov dword [cas_kind], 0
    call cas_find_data          ; rdx = record, ecx = length
    test ecx, ecx
    jz .valid
    cmp ecx, 7
    jb .valid
    movzx eax, byte [rdx + 3]   ; first data byte
    cmp al, '0'
    jb .not_enter
    cmp al, '9'
    ja .not_enter
    mov dword [cas_kind], 2     ; LIST text: ENTER "C:"
    jmp .valid
.not_enter:
    cmp byte [rdx + 4], 0       ; boot record: byte 1 = number of records
    jne .valid
    cmp al, 0
    jne .valid
    mov dword [cas_kind], 1     ; tokenized BASIC: CLOAD
.valid:
    ; count the data records: the tape is done after the last one
    mov dword [cas_pos], 0
    mov dword [cas_total], 0
.count:
    call cas_find_data
    test ecx, ecx
    jz .counted
    inc dword [cas_total]
    jmp .count
.counted:
    mov dword [cas_pos], 0
    mov eax, 1
.ret:
    ret

; Next "data" chunk from cas_pos: rdx = record, ecx = length (0 = none).
; cas_pos moves past it.
cas_find_data:
.loop:
    mov eax, [cas_pos]
    lea r8d, [rax + 8]
    cmp r8d, [cas_size]
    ja .none
    mov rdx, [cas_data]
    add rdx, rax
    movzx ecx, word [rdx + 4]   ; chunk length
    lea r8d, [rax + 8]
    add r8d, ecx
    cmp r8d, [cas_size]
    ja .none
    mov [cas_pos], r8d
    cmp dword [rdx], 'data'
    jne .loop
    add rdx, 8
    ret
.none:
    xor ecx, ecx
    ret

; ---- patched SIO ------------------------------------------------------------------

; ESC_SIO handler: the DCB is at $0300. Result in Y, N and DSTATS.
sio_patched_call:
    push rbx
    push r12
    push r13
    push r14
    inc dword [cpu_pc]          ; skip the ID byte
    movzx eax, byte [ram + DCB_DEVIC]
    movzx ecx, byte [ram + DCB_UNIT]
    add eax, ecx
    dec eax                     ; device ID
    movzx r12d, byte [ram + DCB_COMND]
    movzx r13d, word [ram + DCB_BUF]
    movzx r14d, word [ram + DCB_BYT]
    movzx ebx, word [ram + DCB_AUX1]
    cmp byte [ram + DCB_DEVIC], 0x60
    je .cassette
    cmp eax, 0x31
    jne .timeout
    cmp dword [disk_kind], DISK_NONE
    je .timeout
    cmp r12d, 'R'
    je .read
    cmp r12d, 'W'
    je .write
    cmp r12d, 'P'
    je .write
    cmp r12d, 'S'
    je .status
    cmp r12d, '!'
    je .format
    cmp r12d, '"'
    je .format
    cmp r12d, 'N'
    je .percom
    cmp r12d, 'O'
    je .ok
    mov eax, SIO_NAK
    jmp .result
.read:
    mov ecx, ebx
    call disk_read_sector
    test eax, eax
    jz .error
.to_mem:
    ; copy min(DBYT, size) bytes from sector_buf to the buffer
    cmp r14d, eax
    jbe .len
    mov r14d, eax
.len:
    xor ecx, ecx
.copy:
    cmp ecx, r14d
    jae .ok
    mov al, [sector_buf + rcx]
    lea edx, [r13 + rcx]
    call mem_poke
    inc ecx
    jmp .copy
.write:
    mov ecx, ebx
    call disk_sector_addr
    test eax, eax
    jz .error
    mov r8d, eax
    xor ecx, ecx
.wcopy:
    cmp ecx, r8d
    jae .wdo
    lea edx, [r13 + rcx]
    push rax
    call mem_peek
    mov [sector_buf + rcx], al
    pop rax
    inc ecx
    jmp .wcopy
.wdo:
    mov ecx, ebx
    call disk_write_sector
    test eax, eax
    jz .error
    jmp .ok
.status:
    call disk_status_bytes
    mov eax, 4
    jmp .to_mem
.percom:
    call disk_percom_bytes
    mov eax, 12
    jmp .to_mem
.format:
    cmp dword [disk_kind], DISK_IMG
    jne .error
    mov rdi, [disk_data]
    mov ecx, [disk_bytes]
    xor eax, eax
    rep stosb
    lea rdi, [sector_buf]
    mov ecx, 256
    mov al, 0xFF
    rep stosb
    mov eax, [disk_secsize]
    jmp .to_mem
.cassette:
    cmp dword [cas_size], 0
    je .timeout
    cmp r12d, 'R'
    jne .ok                     ; writes are ignored
    call cas_find_data
    test ecx, ecx
    jz .cas_end
    inc dword [cas_reads]
    mov eax, [cas_reads]
    cmp eax, [cas_total]        ; the last record of the tape
    jb .cas_copy
    mov dword [cas_done], 1
.cas_copy:
    cmp r14d, ecx
    jbe .cas_len
    mov r14d, ecx
.cas_len:
    xor ecx, ecx
.cas_loop:
    cmp ecx, r14d
    jae .ok
    mov al, [rdx + rcx]
    push rdx
    lea edx, [r13 + rcx]
    call mem_poke
    pop rdx
    inc ecx
    jmp .cas_loop
.cas_end:
    mov dword [cas_done], 1
    jmp .timeout
.ok:
    mov eax, SIO_OK
    jmp .result
.error:
    mov eax, SIO_ERROR
    jmp .result
.timeout:
    mov eax, SIO_TIMEOUT
.result:
%ifdef SIODEBUG
    push rax
    push rcx
    push rax
    movzx eax, byte [ram + DCB_DEVIC]
    mov ecx, 2
    call dbg_hex
    mov eax, r12d
    call dbg_hex
    movzx eax, word [cpu_pc]
    mov ecx, 4
    call dbg_hex
    pop rax
    mov ecx, 2
    call dbg_hex
    mov al, 10
    call dbg_putc
    pop rcx
    pop rax
%endif
    mov [ram + DCB_STATS], al
    mov [ram + 0x30], al        ; STATUS: AltirraOS reads the result here
    mov [cpu_y], eax
    movzx ecx, al
    mov dl, [cpu_p]
    and dl, ~(FLAG_N | FLAG_Z) & 0xFF
    or dl, [nz_table + rcx]
    mov [cpu_p], dl
    mov byte [ram + 0x42], 0    ; CRITIC off
    mov eax, 1
    pop r14
    pop r13
    pop r12
    pop rbx
    ret

; ESC dispatcher, called by the CPU. eax = 1 if the ID is known.
esc_handler:
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    movzx edx, word [cpu_pc]
    call mem_peek
    cmp eax, ESC_SIO
    je .sio
    cmp eax, ESC_XEXLOAD
    je .xex
    xor eax, eax
    jmp .ret
.sio:
    call sio_patched_call
    jmp .ret
.xex:
    call sio_xex_load_call
.ret:
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    ret

; ---- hardware SIO (the drive answers on POKEY) -------------------------------------

; checksum of ecx bytes at rsi -> al
sio_checksum:
    xor eax, eax
.l:
    test ecx, ecx
    jz .ret
    add al, [rsi]
    adc al, 0
    inc rsi
    dec ecx
    jmp .l
.ret:
    ret

; Append al to the output queue.
sio_queue_byte:
    mov ecx, [sio_out_len]
    cmp ecx, 300
    jae .ret
    mov [sio_out + rcx], al
    inc dword [sio_out_len]
.ret:
    ret

; Queue COMPLETE, eax bytes of sector_buf and their checksum.
sio_queue_data:
    push rsi
    push rbx
    mov ebx, eax
    mov al, 'C'
    call sio_queue_byte
    xor edx, edx
.l:
    cmp edx, ebx
    jae .ck
    mov al, [sector_buf + rdx]
    push rdx
    call sio_queue_byte
    pop rdx
    inc edx
    jmp .l
.ck:
    lea rsi, [sector_buf]
    mov ecx, ebx
    call sio_checksum
    call sio_queue_byte
    pop rbx
    pop rsi
    ret

; Start sending the queue: first byte at cycle rdi + rax.
sio_start_queue:
    add rax, rdi
    mov [sio_out_t], rax
    mov dword [sio_out_idx], 0
    mov [sio_next], rax
    ret

sio_command_line:               ; eax = 1 when asserted (keeps rbx..r15)
    mov [sio_cmd_on], eax
    test eax, eax
    jz .ret
    mov dword [sio_cmd_len], 0
    mov dword [sio_wr_need], 0
.ret:
    ret

; A byte from POKEY SEROUT (al) is at the device at cycle rdi.
sio_serout:
    push rbx
    push rsi
    movzx ebx, al
    cmp dword [sio_cmd_on], 0
    je .data
    mov ecx, [sio_cmd_len]
    cmp ecx, 5
    jae .ret
    mov [sio_cmd + rcx], bl
    inc ecx
    mov [sio_cmd_len], ecx
    cmp ecx, 5
    jne .ret
    call sio_do_command
    jmp .ret
.data:
    mov ecx, [sio_wr_need]
    test ecx, ecx
    jz .ret
    mov edx, [sio_wr_len]
    mov [sio_wr_buf + rdx], bl
    inc dword [sio_wr_len]
    dec dword [sio_wr_need]
    jnz .ret
    ; data frame complete: write it, then ACK and COMPLETE
    mov ecx, [sio_wr_len]
    dec ecx
    lea rsi, [sio_wr_buf]
    lea rdi, [sector_buf]
    push rcx
    rep movsb
    pop rcx
    mov ecx, [sio_wr_sector]
    call disk_write_sector
    mov dword [sio_out_len], 0
    mov al, 'A'
    call sio_queue_byte
    mov al, 'C'
    call sio_queue_byte
    mov rdi, [audio_t]
    mov eax, 1000
    call sio_start_queue
.ret:
    pop rsi
    pop rbx
    ret

; The command frame is complete. rdi = time.
sio_do_command:
    push r12
    mov r12, rdi
    mov dword [sio_out_len], 0
    lea rsi, [sio_cmd]
    mov ecx, 4
    call sio_checksum
    cmp al, [sio_cmd + 4]
    jne .ret                    ; bad checksum: no answer
    movzx eax, byte [sio_cmd]
    cmp eax, 0x31
    jne .ret                    ; only D1 answers
    cmp dword [disk_kind], DISK_NONE
    je .ret
    movzx ecx, word [sio_cmd + 2]   ; sector
    movzx eax, byte [sio_cmd + 1]
    and eax, 0x7F
    cmp eax, 'R'
    je .read
    cmp eax, 'S'
    je .status
    cmp eax, 'W'
    je .write
    cmp eax, 'P'
    je .write
    cmp eax, 'N'
    je .percom
    cmp eax, '!'
    je .format
    mov al, 'N'                 ; NAK
    call sio_queue_byte
    jmp .send
.read:
    push rcx
    mov al, 'A'
    call sio_queue_byte
    pop rcx
    call disk_read_sector
    test eax, eax
    jz .err
    call sio_queue_data
    jmp .send
.err:
    mov al, 'E'
    call sio_queue_byte
    jmp .send
.status:
    mov al, 'A'
    call sio_queue_byte
    call disk_status_bytes
    mov eax, 4
    call sio_queue_data
    jmp .send
.percom:
    mov al, 'A'
    call sio_queue_byte
    call disk_percom_bytes
    mov eax, 12
    call sio_queue_data
    jmp .send
.format:
    mov al, 'A'
    call sio_queue_byte
    lea rdi, [sector_buf]
    push rcx
    mov ecx, 256
    mov al, 0xFF
    rep stosb
    pop rcx
    mov eax, [disk_secsize]
    call sio_queue_data
    jmp .send
.write:
    mov [sio_wr_sector], ecx
    call disk_sector_addr
    test eax, eax
    jz .err_nak
    inc eax                     ; data and checksum
    mov [sio_wr_need], eax
    mov dword [sio_wr_len], 0
    mov al, 'A'
    call sio_queue_byte
    jmp .send
.err_nak:
    mov al, 'N'
    call sio_queue_byte
.send:
    mov rdi, r12
    mov eax, 1500
    call sio_start_queue
.ret:
    pop r12
    ret

; Send the queued bytes that are due. rdi = now.
sio_run:
    mov qword [sio_next], 0
.l:
    mov ecx, [sio_out_idx]
    cmp ecx, [sio_out_len]
    jae .ret
    mov rax, [sio_out_t]
    cmp rax, rdi
    ja .later
    mov al, [sio_out + rcx]
    mov [serin], al
    inc dword [sio_out_idx]
    add qword [sio_out_t], BYTE_CYCLES
    test byte [irqen], 0x20
    jz .l
    and byte [irqst], ~0x20 & 0xFF
    call pokey_update_irq
    jmp .l
.later:
    mov [sio_next], rax
.ret:
    ret

sio_reset:
    mov qword [sio_next], 0
    mov dword [sio_out_len], 0
    mov dword [sio_out_idx], 0
    mov dword [sio_cmd_on], 0
    mov dword [sio_cmd_len], 0
    mov dword [sio_wr_need], 0
    mov dword [cas_pos], 0
    mov dword [cas_reads], 0
    mov dword [cas_done], 0
    mov dword [disk_reads], 0
    mov dword [xex_pos], 0
    mov dword [xex_first], 1
    ret
