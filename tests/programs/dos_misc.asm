; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Neil Klingensmith
; exercises assorted INT 21h functions
        org 100h
        mov ah, 30h
        int 21h
        add al, '0'
        mov [ver], al
        mov ah, 09h
        mov dx, vmsg
        int 21h
        mov ah, 08h             ; read key, no echo
        int 21h
        mov [key], al
        mov ah, 09h
        mov dx, kmsg
        int 21h
        ; set vector 60h, read it back
        mov ax, 2560h
        mov dx, 1234h
        int 21h
        mov ax, 3560h
        int 21h
        cmp bx, 1234h
        jne .bad
        mov ax, es
        mov bx, cs
        cmp ax, bx
        jne .bad
        mov ah, 09h
        mov dx, okmsg
        int 21h
.bad:   mov ah, 02h
        mov dl, 'd'
        int 21h
        mov dl, 'o'
        int 21h
        mov dl, 'n'
        int 21h
        mov dl, 'e'
        int 21h
        ret                     ; returns to PSP:0000 -> INT 20h
vmsg    db 'version '
ver     db '?.0', 13, 10, '$'
kmsg    db 'key '
key     db '?', 13, 10, '$'
okmsg   db 'vector ok', 13, 10, '$'
