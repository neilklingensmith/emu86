; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Neil Klingensmith
; ata_pio.asm - reading a disk sector without the BIOS (boot sector).
;
; Talks directly to the primary ATA controller using port I/O:
;   1F2h sector count   1F3h-1F5h LBA bits 0-23   1F6h drive/LBA 24-27
;   1F7h command (20h = READ SECTORS) / status (bit 7 BSY, bit 3 DRQ)
;   1F0h 16-bit data register
; It reads LBA 1 (the sector after the boot sector) and prints its text.

        org 7C00h
        bits 16

start:
        xor ax, ax
        mov ds, ax
        mov es, ax
        mov ss, ax
        mov sp, 7C00h

        call wait_not_busy
        mov dx, 1F6h
        mov al, 0E0h            ; LBA mode, master drive, LBA bits 24-27 = 0
        out dx, al
        mov dx, 1F2h
        mov al, 1               ; one sector
        out dx, al
        mov dx, 1F3h
        mov al, 1               ; LBA = 1
        out dx, al
        inc dx                  ; 1F4h
        xor al, al
        out dx, al
        inc dx                  ; 1F5h
        out dx, al
        mov dx, 1F7h
        mov al, 20h             ; READ SECTORS
        out dx, al

        call wait_not_busy
.drq:   in al, dx               ; DX = 1F7h
        test al, 08h            ; DRQ: data ready?
        jz .drq

        mov di, 8000h           ; read 256 words into 0000:8000
        mov cx, 256
        mov dx, 1F0h
.read:  in ax, dx
        stosw
        loop .read

        mov si, 8000h           ; print what we read
.print: lodsb
        or al, al
        jz .done
        mov ah, 0Eh
        int 10h
        jmp .print
.done:  cli
        hlt

wait_not_busy:
        mov dx, 1F7h
.w:     in al, dx
        test al, 80h            ; BSY
        jnz .w
        ret

        times 510-($-$$) db 0
        dw 0AA55h

; sector 1 (LBA 1): the data we read
        db 'This text was read from LBA 1 with ATA PIO.', 13, 10, 0
        times 1024-($-$$) db 0
