; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Neil Klingensmith
; hello.asm - the classic first program (.COM)
; Prints a message using DOS function 09h, then exits.

        org 100h

start:
        mov ah, 09h             ; DOS: print string
        mov dx, msg             ; DS:DX -> '$'-terminated string
        int 21h

        mov ax, 4C00h           ; DOS: exit with return code 0
        int 21h

msg     db 'Hello, World!', 13, 10, '$'
