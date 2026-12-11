; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Neil Klingensmith
; twostage.asm - a two-stage boot loader in one disk image.
;
; Stage 1 (the boot sector, LBA 0) uses the BIOS extended read function
; (INT 13h, AH=42h) to load stage 2 from LBA 1 into memory at 0000:7E00,
; then jumps to it.

        org 7C00h
        bits 16

STAGE2_SECTORS equ 2

stage1:
        cli
        xor ax, ax
        mov ds, ax
        mov es, ax
        mov ss, ax
        mov sp, 7C00h
        sti
        mov [boot_drive], dl    ; the BIOS passes the boot drive in DL

        mov si, msg_loading
        call print

        mov si, dap             ; DS:SI -> disk address packet
        mov ah, 42h             ; extended read
        mov dl, [boot_drive]
        int 13h
        jc disk_error

        jmp 0000h:stage2        ; far jump to the code we just loaded

disk_error:
        mov si, msg_error
        call print
        cli
        hlt

; print: zero-terminated string at DS:SI
print:  lodsb
        or al, al
        jz .done
        mov ah, 0Eh
        int 10h
        jmp print
.done:  ret

boot_drive  db 0
dap:        db 10h, 0           ; size of packet, reserved
            dw STAGE2_SECTORS   ; number of sectors
            dw 7E00h, 0000h     ; buffer offset, segment
            dq 1                ; starting LBA
msg_loading db 'Stage 1: loading stage 2...', 13, 10, 0
msg_error   db 'Disk read error!', 13, 10, 0

        times 510-($-$$) db 0
        dw 0AA55h

; ----------------------------------------------------------------------------
; Stage 2: sector 1 onwards, loaded at 7E00h (exactly where org puts it).
; ----------------------------------------------------------------------------
stage2:
        mov si, msg_stage2
        call print
        mov si, msg_drive
        call print
        mov al, [boot_drive]
        call print_hex8
        mov si, crlf
        call print
.halt:  hlt
        jmp .halt

print_hex8:
        push ax
        mov cl, 4
        shr al, cl
        call .nib
        pop ax
.nib:   and al, 0Fh
        add al, '0'
        cmp al, '9'
        jbe .p
        add al, 7
.p:     mov ah, 0Eh
        int 10h
        ret

msg_stage2  db 'Stage 2: running at 0000:7E00', 13, 10, 0
msg_drive   db 'Booted from drive ', 0
crlf        db 'h', 13, 10, 0

        times 512*(1+STAGE2_SECTORS)-($-$$) db 0
