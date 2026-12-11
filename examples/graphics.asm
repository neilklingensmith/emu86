; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Neil Klingensmith
; graphics.asm - VGA mode 13h: 320x200 pixels, 256 colours (.COM)
;
; In mode 13h video memory is a linear array of bytes at A000:0000;
; the pixel at (x, y) is at offset y*320 + x.

        org 100h

        mov ax, 0013h           ; set video mode 13h
        int 10h

        mov ax, 0A000h
        mov es, ax

        ; colour bars: x/2 picks the colour from the default palette
        xor di, di
        xor dx, dx              ; DX = y
.y:     xor cx, cx              ; CX = x
.x:     mov ax, cx
        add ax, dx
        shr ax, 1
        stosb
        inc cx
        cmp cx, 320
        jb .x
        inc dx
        cmp dx, 200
        jb .y

        ; text works in graphics mode too (BL = colour)
        mov si, msg
        mov bl, 15
.t:     lodsb
        or al, al
        jz .key
        mov ah, 0Eh
        int 10h
        jmp .t

.key:   xor ah, ah              ; wait for a key
        int 16h
        mov ax, 0003h           ; back to text mode
        int 10h
        mov ax, 4C00h
        int 21h

msg     db 'Mode 13h - press a key', 0
