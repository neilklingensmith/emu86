; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Neil Klingensmith
; timer_irq.asm - installing an interrupt handler for the timer (IRQ 0) (.COM)
;
; The 8253 timer interrupts 18.2 times per second.  The 8259 PIC delivers
; IRQ 0 as interrupt vector 08h.  We chain our own handler in front of the
; BIOS handler, count ticks, and show a spinner in the corner of the screen.

        org 100h

        ; save the old vector 08h
        xor ax, ax
        mov es, ax
        cli                             ; no interrupts while the vector is half-written
        mov ax, [es:8*4]
        mov [old_off], ax
        mov ax, [es:8*4+2]
        mov [old_seg], ax
        ; install ours
        mov word [es:8*4], timer_handler
        mov [es:8*4+2], cs
        sti

        mov ah, 09h
        mov dx, msg
        int 21h

wait_loop:
        hlt                             ; sleep until the next interrupt
        cmp word [ticks], 36            ; about 2 seconds
        jb wait_loop

        ; restore the original handler before exiting
        cli
        mov ax, [old_off]
        mov [es:8*4], ax
        mov ax, [old_seg]
        mov [es:8*4+2], ax
        sti

        mov ah, 09h
        mov dx, done
        int 21h
        mov ax, 4C00h
        int 21h

timer_handler:
        push ax
        push bx
        push es
        inc word [cs:ticks]
        mov bx, [cs:ticks]
        and bx, 3
        mov al, [cs:spinner+bx]
        mov bx, 0B800h                  ; text video memory
        mov es, bx
        mov [es:158], al                ; row 0, column 79
        mov byte [es:159], 1Eh          ; yellow on blue
        pop es
        pop bx
        pop ax
        jmp far [cs:old_off]            ; let the BIOS handler run (it sends the EOI)

ticks   dw 0
old_off dw 0
old_seg dw 0
spinner db '|/-\'
msg     db 'Counting timer interrupts for 2 seconds...', 13, 10, '$'
done    db '36 ticks counted.', 13, 10, '$'
