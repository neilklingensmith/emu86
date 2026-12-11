; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Neil Klingensmith
; colors.asm - writing directly to text-mode video memory at B800:0000 (.COM)
;
; Each character cell is two bytes: the character and its attribute
; (high nibble = background colour, low nibble = foreground colour).

        org 100h

        mov ax, 0B800h
        mov es, ax

        ; draw all 16 x 16 attribute combinations starting at row 2
        mov di, 2*160 + 20*2            ; row 2, column 20
        xor bl, bl                      ; BL = attribute
.row:   mov cx, 16
.cell:  mov al, '*'
        mov ah, bl
        stosw                           ; store char+attribute, DI += 2
        inc bl
        loop .cell
        add di, 160 - 32                ; next row
        test bl, bl                     ; wrapped around after 256 attributes?
        jnz .row

        ; a title using BIOS teletype output
        mov si, title
        mov ah, 0Eh
.t:     lodsb
        or al, al
        jz .done
        int 10h
        jmp .t
.done:
        ; move the cursor below the table (INT 10h/02h)
        mov ah, 02h
        xor bh, bh
        mov dx, 1300h                   ; row 19, column 0
        int 10h
        mov ax, 4C00h
        int 21h

title   db 'Text attributes: background (rows) x foreground (columns)', 0
