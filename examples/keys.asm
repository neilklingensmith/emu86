; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Neil Klingensmith
; keys.asm - shows the scan code and ASCII code of each key (.COM)
; Uses the BIOS keyboard service INT 16h.  Press Esc to quit.

        org 100h

        mov si, title
        call print
again:
        xor ah, ah              ; INT 16h/00h: wait for a key, AH = scan, AL = ASCII
        int 16h
        mov bx, ax              ; keep the key in BX (print uses AX)
        mov si, scanmsg
        call print
        mov al, bh
        call printhex8
        mov si, asciimsg
        call print
        mov al, bl
        call printhex8
        cmp bl, ' '             ; show printable characters
        jb .np
        mov si, quote
        call print
        mov al, bl
        mov ah, 0Eh
        int 10h
        mov al, "'"
        mov ah, 0Eh
        int 10h
.np:    mov si, crlf
        call print
        cmp bl, 27              ; Esc?
        jne again
        mov ax, 4C00h
        int 21h

; print: print the zero-terminated string at DS:SI
print:  lodsb
        or al, al
        jz .done
        mov ah, 0Eh
        int 10h
        jmp print
.done:  ret

; printhex8: print AL as two hex digits
printhex8:
        push ax
        push cx
        mov cl, 4
        push ax
        shr al, cl
        call .digit
        pop ax
        call .digit
        pop cx
        pop ax
        ret
.digit: and al, 0Fh
        add al, '0'
        cmp al, '9'
        jbe .out
        add al, 7
.out:   mov ah, 0Eh
        int 10h
        ret

title    db 'Press keys (Esc quits)', 13, 10, 0
scanmsg  db 'scan=', 0
asciimsg db '  ascii=', 0
quote    db "  '", 0
crlf     db 13, 10, 0
