; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Neil Klingensmith
; clock.asm - reading the real-time clock (.COM)
; INT 1Ah/02h returns the time in BCD: CH = hours, CL = minutes, DH = seconds.

        org 100h

        mov ah, 09h
        mov dx, msg
        int 21h

        mov ah, 02h
        int 1Ah
        mov al, ch
        call print_bcd
        mov al, ':'
        call putc
        mov al, cl
        call print_bcd
        mov al, ':'
        call putc
        mov al, dh
        call print_bcd

        mov ax, 4C00h
        int 21h

; print_bcd: print the two BCD digits in AL
print_bcd:
        push ax
        shr al, 4
        add al, '0'
        call putc
        pop ax
        and al, 0Fh
        add al, '0'
        ; fall through
putc:   push ax
        mov ah, 0Eh
        int 10h
        pop ax
        ret

msg     db 'The time is $'
