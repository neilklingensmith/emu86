; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Neil Klingensmith
; procedures.asm - procedures, the stack, and recursion (.COM)
;
; Arguments are passed on the stack; each procedure builds a stack frame
; with BP so it can reach them at [bp+4], [bp+6], ...

        org 100h

main:
        ; print 1234 + 4321 = sum (in hexadecimal digits)
        push word 4321h
        push word 1234h
        call add_two            ; AX = sum
        add sp, 4               ; caller removes the arguments
        mov bx, ax
        push word 1234h
        call print_hex
        add sp, 2
        mov si, plus
        call print_str
        push word 4321h
        call print_hex
        add sp, 2
        mov si, equals
        call print_str
        push bx
        call print_hex
        add sp, 2
        mov si, crlf
        call print_str

        ; factorial(7) computed recursively, printed in decimal
        mov si, factmsg
        call print_str
        push word 7
        call factorial
        add sp, 2
        call print_dec
        mov si, crlf
        call print_str

        mov ax, 4C00h
        int 21h

; add_two(a, b): returns a + b in AX
add_two:
        push bp
        mov bp, sp
        mov ax, [bp+4]          ; first argument
        add ax, [bp+6]          ; second argument
        pop bp
        ret

; factorial(n): returns n! in AX (recursive)
factorial:
        push bp
        mov bp, sp
        mov ax, [bp+4]          ; n
        cmp ax, 1
        jbe .base
        dec ax
        push ax
        call factorial          ; AX = (n-1)!
        add sp, 2
        mul word [bp+4]         ; AX = n * (n-1)!
.base:  pop bp
        ret

; print_hex(value): print a 16-bit value as 4 hex digits
print_hex:
        push bp
        mov bp, sp
        push ax
        push cx
        push dx
        mov dx, [bp+4]
        mov cx, 4
.digit: rol dx, 4               ; next nibble into the low 4 bits (80186: rol by imm)
        mov al, dl
        and al, 0Fh
        add al, '0'
        cmp al, '9'
        jbe .out
        add al, 7
.out:   mov ah, 0Eh
        int 10h
        loop .digit
        pop dx
        pop cx
        pop ax
        pop bp
        ret

; print_dec: print AX in decimal
print_dec:
        mov bx, 10
        xor cx, cx
.div:   xor dx, dx
        div bx                  ; AX = AX / 10, DX = remainder
        push dx
        inc cx
        or ax, ax
        jnz .div
.pr:    pop ax
        add al, '0'
        mov ah, 0Eh
        int 10h
        loop .pr
        ret

; print_str: zero-terminated string at DS:SI
print_str:
        push ax
.l:     lodsb
        or al, al
        jz .d
        mov ah, 0Eh
        int 10h
        jmp .l
.d:     pop ax
        ret

plus    db ' + ', 0
equals  db ' = ', 0
crlf    db 13, 10, 0
factmsg db 'factorial(7) = ', 0
