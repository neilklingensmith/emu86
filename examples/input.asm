; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Neil Klingensmith
; input.asm - reading a line of text with DOS function 0Ah (.COM)

        org 100h

        mov ah, 09h
        mov dx, prompt
        int 21h

        mov ah, 0Ah             ; buffered keyboard input
        mov dx, buffer          ; buffer: [max][count][chars...]
        int 21h

        ; turn the input into a '$'-terminated string
        mov bl, [buffer+1]      ; number of characters typed
        xor bh, bh
        mov byte [buffer+2+bx], '$'

        mov ah, 09h
        mov dx, hello
        int 21h
        mov ah, 09h
        mov dx, buffer+2
        int 21h
        mov ah, 09h
        mov dx, bang
        int 21h

        mov ax, 4C00h
        int 21h

prompt  db 'What is your name? $'
hello   db 13, 10, 'Hello, $'
bang    db '!', 13, 10, '$'
buffer  db 40, 0
        times 40 db 0
