; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Neil Klingensmith
; bootsector.asm - a minimal boot sector.
; The BIOS loads this sector to 0000:7C00 and jumps to it with DL = boot drive.

        org 7C00h
        bits 16

start:
        cli
        xor ax, ax
        mov ds, ax
        mov ss, ax
        mov sp, 7C00h
        sti

        mov si, msg
.print:
        lodsb                   ; AL = [DS:SI], SI++
        or al, al
        jz .done
        mov ah, 0Eh             ; BIOS teletype output
        mov bx, 0007h
        int 10h
        jmp .print
.done:
        cli
        hlt

msg     db 'Hello from the boot sector!', 13, 10, 0

        times 510-($-$$) db 0
        dw 0AA55h               ; boot signature
