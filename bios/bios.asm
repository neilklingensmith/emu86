; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Neil Klingensmith
; =============================================================================
; emu86 BIOS
;
; A small PC BIOS for the emu86 teaching emulator.  It is written for the
; 8086 and drives the emulated hardware the way a real BIOS does:
;
;   8259A PICs (20h/A0h), 8253 PIT (40h), 8042 keyboard controller (60h/64h),
;   MC146818 RTC (70h), VGA text/mode 13h (B800h/A000h, CRTC at 3D4h),
;   ATA hard disk in polled PIO mode (1F0h-1F7h), 16550 UART (3F8h)
;
; Services: INT 10h video, 11h, 12h, 13h disk, 14h serial, 15h (wait), 16h
; keyboard, 18h, 19h bootstrap, 1Ah time.  When the emulator runs a .COM
; program the BIOS also installs a tiny subset of DOS (INT 20h / INT 21h).
;
; The ROM occupies segment F000h; the CPU starts at F000:FFF0.
; Assemble with:  nasm -f bin -o bios.bin bios.asm
; =============================================================================

        cpu     8086
        bits    16
        org     0

BDA_SEG         equ 0x0040
EBDA_SEG        equ 0x9FC0              ; 1 KB extended BIOS data area (639 KB base memory)
TEXT_SEG        equ 0xB800
GFX_SEG         equ 0xA000
COM_SEG         equ 0x0700              ; .COM programs: PSP at 0700:0000, code at 0700:0100

; emu86 firmware interface ports
EMU_BOOTMODE    equ 0x510               ; in: 0 = boot from disk, 1 = .COM program loaded
EMU_EXIT        equ 0x511               ; out: program finished, AL = exit code
EMU_VIDMODE     equ 0x512               ; out: tell the video card which BIOS mode is active

; BDA offsets (segment 0040h)
BDA_EQUIP       equ 0x10
BDA_MEMSIZE     equ 0x13
BDA_KBFLAGS     equ 0x17
BDA_KBFLAGS2    equ 0x18
BDA_KBHEAD      equ 0x1A
BDA_KBTAIL      equ 0x1C
BDA_VMODE       equ 0x49
BDA_VCOLS       equ 0x4A
BDA_VPAGESIZE   equ 0x4C
BDA_VPAGESTART  equ 0x4E
BDA_CURPOS      equ 0x50                ; 8 words, low byte = column, high byte = row
BDA_CURSHAPE    equ 0x60
BDA_VPAGE       equ 0x62
BDA_CRTC        equ 0x63
BDA_TICKS       equ 0x6C
BDA_MIDNIGHT    equ 0x70
BDA_DISKSTAT    equ 0x74
BDA_NUMHD       equ 0x75
BDA_KBSTART     equ 0x80
BDA_KBEND       equ 0x82
BDA_VROWS       equ 0x84
BDA_CHARHEIGHT  equ 0x85
BDA_KBFLAGS3    equ 0x96

; EBDA offsets
EB_HDCYL        equ 0x20
EB_HDHEADS      equ 0x22
EB_HDSPT        equ 0x24
EB_HDTOTAL      equ 0x26                ; dword
EB_HDPRESENT    equ 0x2A
EB_DOSSCAN      equ 0x30                ; pending scan code for DOS fn 01/07/08
EB_IDBUF        equ 0x100

; Register frame built by FRAME_ENTER (all offsets relative to BP).
F_AX            equ -16
F_BX            equ -14
F_CX            equ -12
F_DX            equ -10
F_DI            equ -8
F_SI            equ -6
F_ES            equ -4
F_DS            equ -2
F_BP            equ 0
F_IP            equ 2
F_CS            equ 4
F_FLAGS         equ 6

%macro FRAME_ENTER 0
        push    bp
        mov     bp, sp
        push    ds
        push    es
        push    si
        push    di
        push    dx
        push    cx
        push    bx
        push    ax
%endmacro

%macro FRAME_LEAVE 0
        pop     ax
        pop     bx
        pop     cx
        pop     dx
        pop     di
        pop     si
        pop     es
        pop     ds
        pop     bp
        iret
%endmacro

%macro SET_CF 0
        or      byte [bp+F_FLAGS], 0x01
%endmacro
%macro CLEAR_CF 0
        and     byte [bp+F_FLAGS], 0xFE
%endmacro
%macro SET_ZF 0
        or      byte [bp+F_FLAGS], 0x40
%endmacro
%macro CLEAR_ZF 0
        and     byte [bp+F_FLAGS], 0xBF
%endmacro

; =============================================================================
; Power-on self test
; =============================================================================
post:
        cli
        cld
        mov     ax, 0x8000              ; temporary stack at 8000:FFFE
        mov     ss, ax
        mov     sp, 0xFFFE
        mov     al, 0x01
        out     0x80, al

        ; ---- interrupt vector table: everything points at a dummy IRET
        xor     ax, ax
        mov     es, ax
        xor     di, di
        mov     cx, 256
.ivt:   mov     ax, dummy_iret
        stosw
        mov     ax, cs
        stosw
        loop    .ivt

        push    cs
        pop     ds
        mov     si, vector_table
.vec:   lodsw                           ; vector number
        cmp     ax, 0xFFFF
        je      .vecdone
        mov     di, ax
        shl     di, 1
        shl     di, 1
        lodsw                           ; handler offset
        stosw
        mov     ax, cs
        stosw
        jmp     .vec
.vecdone:
        ; 1Dh/1Eh: no parameter tables
        xor     ax, ax
        mov     [es:0x1D*4], ax
        mov     [es:0x1D*4+2], ax
        mov     [es:0x1E*4], ax
        mov     [es:0x1E*4+2], ax

        ; ---- clear the BIOS data area and the EBDA
        mov     di, 0x400
        mov     cx, 128
        xor     ax, ax
        rep stosw
        mov     ax, EBDA_SEG
        mov     es, ax
        xor     di, di
        mov     cx, 512
        xor     ax, ax
        rep stosw
        mov     byte [es:0], 1          ; EBDA size in KB

        mov     al, 0x02
        out     0x80, al

        ; ---- BIOS data area
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     word [BDA_EQUIP], 0x0020        ; 80x25 colour video, no floppy
        mov     word [BDA_MEMSIZE], 639
        mov     word [0x0E], EBDA_SEG
        mov     word [BDA_KBHEAD], 0x1E
        mov     word [BDA_KBTAIL], 0x1E
        mov     word [BDA_KBSTART], 0x1E
        mov     word [BDA_KBEND], 0x3E
        mov     word [BDA_CRTC], 0x3D4
        mov     word [0x00], 0x3F8              ; COM1 base address
        mov     byte [BDA_KBFLAGS3], 0x10       ; enhanced keyboard installed

        ; ---- 8259A interrupt controllers: master at 08h, slave at 70h
        mov     al, 0x11
        out     0x20, al
        out     0xA0, al
        mov     al, 0x08
        out     0x21, al
        mov     al, 0x70
        out     0xA1, al
        mov     al, 0x04
        out     0x21, al
        mov     al, 0x02
        out     0xA1, al
        mov     al, 0x01
        out     0x21, al
        out     0xA1, al
        mov     al, 0xF8                ; unmask IRQ0 (timer), IRQ1 (keyboard), IRQ2 (cascade)
        out     0x21, al
        mov     al, 0xFF                ; slave: all masked (disk is polled)
        out     0xA1, al

        ; ---- 8253 timer channel 0: mode 3, divisor 65536 -> 18.2 Hz
        mov     al, 0x36
        out     0x43, al
        xor     al, al
        out     0x40, al
        out     0x40, al

        mov     al, 0x03
        out     0x80, al

        ; ---- video: 80x25 colour text
        mov     ax, 0x0003
        int     0x10

        ; ---- hard disk
        call    ata_detect

        mov     al, 0x04
        out     0x80, al
        sti

        mov     dx, EMU_BOOTMODE
        in      al, dx
        cmp     al, 1
        jne     .disk
        jmp     start_com
.disk:
        mov     si, msg_banner
        call    print_str
        int     0x19                    ; bootstrap loader (does not return)
        int     0x18

; Vector table: vector number, handler offset.  Terminated by FFFFh.
vector_table:
        dw 0x00, int00_divide
        dw 0x06, int06_invalid
        dw 0x08, int08_timer
        dw 0x09, int09_keyboard
        dw 0x0A, irq_master, 0x0B, irq_master, 0x0C, irq_master
        dw 0x0D, irq_master, 0x0E, irq_master, 0x0F, irq_master
        dw 0x10, int10_video
        dw 0x11, int11_equipment
        dw 0x12, int12_memsize
        dw 0x13, int13_disk
        dw 0x14, int14_serial
        dw 0x15, int15_system
        dw 0x16, int16_keyboard
        dw 0x18, int18_nobasic
        dw 0x19, int19_boot
        dw 0x1A, int1a_time
        dw 0x1F, font8x8 + 1024
        dw 0x43, font8x8
        dw 0x70, irq_slave, 0x71, irq_slave, 0x72, irq_slave, 0x73, irq_slave
        dw 0x74, irq_slave, 0x75, irq_slave, 0x76, irq_slave, 0x77, irq_slave
        dw 0xFFFF

msg_banner      db 'emu86 BIOS 1.0 - 8086/80186 teaching emulator', 13, 10
                db 'Booting from hard disk...', 13, 10, 0

; =============================================================================
; Utility routines
; =============================================================================

; print_str: print the zero-terminated string at CS:SI with INT 10h/0Eh
print_str:
        push    ax
        push    bx
        push    si
        xor     bx, bx
.l:     mov     al, [cs:si]
        inc     si
        or      al, al
        jz      .d
        mov     ah, 0x0E
        int     0x10
        jmp     .l
.d:     pop     si
        pop     bx
        pop     ax
        ret

; print_hex16: print AX as four hex digits
print_hex16:
        push    ax
        push    bx
        push    cx
        push    dx
        mov     dx, ax
        mov     cx, 4
.l:     push    cx
        mov     cl, 4
        rol     dx, cl
        pop     cx
        mov     al, dl
        and     al, 0x0F
        add     al, '0'
        cmp     al, '9'
        jbe     .p
        add     al, 7
.p:     mov     ah, 0x0E
        xor     bx, bx
        int     0x10
        loop    .l
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

; halt_system: print "System halted." and stop forever
halt_system:
        mov     si, msg_halted
        call    print_str
        cli
.h:     hlt
        jmp     .h

msg_halted      db 13, 10, 'System halted.', 13, 10, 0

; terminate the running program (COM mode) with exit code AL, or halt (disk mode)
terminate:
        push    ax
        mov     dx, EMU_BOOTMODE
        in      al, dx
        cmp     al, 1
        pop     ax
        jne     halt_system
        mov     dx, EMU_EXIT
        out     dx, al
        cli
.h:     hlt
        jmp     .h

; =============================================================================
; Exceptions and default interrupt handlers
; =============================================================================
dummy_iret:
        iret

irq_master:                             ; unexpected IRQ 2-7
        push    ax
        mov     al, 0x20
        out     0x20, al
        pop     ax
        iret

irq_slave:                              ; unexpected IRQ 8-15
        push    ax
        mov     al, 0x20
        out     0xA0, al
        out     0x20, al
        pop     ax
        iret

int00_divide:
        mov     si, msg_divide
        jmp     report_fault
int06_invalid:
        mov     si, msg_invalid
report_fault:                           ; SI = message, stack = IP, CS, FLAGS
        sti
        call    print_str
        mov     bp, sp
        mov     ax, [bp+2]
        call    print_hex16
        mov     ax, 0x0E00 + ':'
        xor     bx, bx
        int     0x10
        mov     ax, [bp]
        call    print_hex16
        mov     si, msg_crlf
        call    print_str
        mov     al, 0xFF
        jmp     terminate

msg_divide      db 13, 10, 'Divide error at ', 0
msg_invalid     db 13, 10, 'Invalid opcode at ', 0
msg_crlf        db 13, 10, 0

; =============================================================================
; INT 08h - timer tick (IRQ 0), 18.2 times per second
; =============================================================================
int08_timer:
        push    ax
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        add     word [BDA_TICKS], 1
        adc     word [BDA_TICKS+2], 0
        cmp     word [BDA_TICKS+2], 0x18        ; midnight is 1800B0h ticks
        jb      .ok
        cmp     word [BDA_TICKS], 0xB0
        jb      .ok
        mov     word [BDA_TICKS], 0
        mov     word [BDA_TICKS+2], 0
        mov     byte [BDA_MIDNIGHT], 1
.ok:    int     0x1C                    ; user timer hook
        mov     al, 0x20                ; EOI
        out     0x20, al
        pop     ds
        pop     ax
        iret

; =============================================================================
; INT 09h - keyboard (IRQ 1): translate set-1 scan codes into the BIOS buffer
; =============================================================================
int09_keyboard:
        push    ax
        push    bx
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        in      al, 0x60
        cmp     al, 0xE0
        jne     .notE0
        or      byte [BDA_KBFLAGS3], 0x02       ; remember the E0 prefix
        jmp     .eoi
.notE0:
        mov     ah, al                  ; AH = raw code
        and     al, 0x7F                ; AL = key number
        ; ----- shift / ctrl / alt
        mov     bl, 0x02
        cmp     al, 0x2A                ; left shift
        je      .mod
        mov     bl, 0x01
        cmp     al, 0x36                ; right shift
        je      .mod
        mov     bl, 0x04
        cmp     al, 0x1D                ; ctrl
        je      .mod
        mov     bl, 0x08
        cmp     al, 0x38                ; alt
        je      .mod
        test    ah, 0x80
        jnz     .done                   ; other key releases are ignored
        ; ----- lock keys
        mov     bl, 0x40
        cmp     al, 0x3A                ; caps lock
        je      .toggle
        mov     bl, 0x20
        cmp     al, 0x45                ; num lock
        je      .toggle
        mov     bl, 0x10
        cmp     al, 0x46                ; scroll lock
        je      .toggle

        ; ----- translate a key press into (scan << 8) | ascii
        mov     bh, al                  ; BH = scan code
        test    byte [BDA_KBFLAGS3], 0x02
        jz      .notext
        ; extended (E0) key
        xor     al, al
        cmp     bh, 0x1C                ; keypad enter
        jne     .e1
        mov     al, 0x0D
.e1:    cmp     bh, 0x35                ; keypad /
        jne     .store
        mov     al, '/'
        jmp     .store
.notext:
        cmp     bh, 0x47
        jb      .main
        cmp     bh, 0x53
        ja      .nokey
        ; keypad
        mov     bl, bh
        sub     bl, 0x47
        xor     bh, bh
        mov     al, [cs:kbd_keypad+bx]
        mov     bh, bl
        add     bh, 0x47
        cmp     al, '-'
        je      .store
        cmp     al, '+'
        je      .store
        mov     bl, [BDA_KBFLAGS]
        test    bl, 0x08                ; alt: no ascii
        jnz     .zero
        test    bl, 0x20                ; num lock
        jz      .kpnonum
        test    bl, 0x03
        jz      .store                  ; num lock without shift: digits
        jmp     .zero
.kpnonum:
        test    bl, 0x03
        jnz     .store                  ; shift without num lock: digits
.zero:  xor     al, al
        jmp     .store
.nokey: cmp     bh, 0x57                ; F11/F12
        jb      .done
        cmp     bh, 0x58
        ja      .done
        add     bh, 0x2E                ; scan codes 85h/86h
        xor     al, al
        jmp     .store
.main:
        mov     bl, bh
        xor     bh, bh
        mov     al, [BDA_KBFLAGS]
        test    al, 0x08                ; alt
        jnz     .altkey
        test    al, 0x04                ; ctrl
        jnz     .ctrlkey
        mov     ah, al                  ; AH = flags
        mov     al, [cs:kbd_normal+bx]
        test    ah, 0x03                ; shift
        jz      .noshift
        mov     al, [cs:kbd_shift+bx]
.noshift:
        test    ah, 0x40                ; caps lock swaps case of letters
        jz      .gotchar
        cmp     al, 'a'
        jb      .chkup
        cmp     al, 'z'
        ja      .gotchar
        sub     al, 0x20
        jmp     .gotchar
.chkup: cmp     al, 'A'
        jb      .gotchar
        cmp     al, 'Z'
        ja      .gotchar
        add     al, 0x20
        jmp     .gotchar
.ctrlkey:
        mov     al, [cs:kbd_ctrl+bx]
        jmp     .gotchar
.altkey:
        xor     al, al
.gotchar:
        mov     bh, bl
        or      al, al
        jnz     .store
        cmp     bh, 0x3B                ; keys without ascii that are still reported:
        jae     .store                  ; F1-F10 etc.
        test    byte [BDA_KBFLAGS], 0x0C  ; alt/ctrl combinations
        jnz     .store
        cmp     bh, 0x0F                ; shift-tab
        je      .store
        jmp     .done
.store:
        mov     ah, bh                  ; AX = scan:ascii
        mov     bx, [BDA_KBTAIL]
        push    bx
        add     bx, 2
        cmp     bx, [BDA_KBEND]
        jb      .nowrap
        mov     bx, [BDA_KBSTART]
.nowrap:
        cmp     bx, [BDA_KBHEAD]
        pop     bx                      ; (flags preserved by POP)
        je      .done                   ; buffer full: drop the key
        mov     [bx], ax
        add     bx, 2
        cmp     bx, [BDA_KBEND]
        jb      .nowrap2
        mov     bx, [BDA_KBSTART]
.nowrap2:
        mov     [BDA_KBTAIL], bx
        jmp     .done
.toggle:
        xor     [BDA_KBFLAGS], bl
        jmp     .done
.mod:
        test    ah, 0x80
        jnz     .release
        or      [BDA_KBFLAGS], bl
        jmp     .done
.release:
        not     bl
        and     [BDA_KBFLAGS], bl
.done:
        and     byte [BDA_KBFLAGS3], 0xFD       ; clear E0 flag
.eoi:
        mov     al, 0x20
        out     0x20, al
        pop     ds
        pop     bx
        pop     ax
        iret

; scan code -> ASCII tables for scan codes 00h-46h
kbd_normal:
        db 0, 27, '1234567890-=', 8, 9
        db 'qwertyuiop[]', 13, 0
        db "asdfghjkl;'`", 0, '\'
        db 'zxcvbnm,./', 0, '*', 0, ' ', 0
        times 0x47-($-kbd_normal) db 0
kbd_shift:
        db 0, 27, '!@#$%^&*()_+', 8, 0
        db 'QWERTYUIOP{}', 13, 0
        db 'ASDFGHJKL:"~', 0, '|'
        db 'ZXCVBNM<>?', 0, '*', 0, ' ', 0
        times 0x47-($-kbd_shift) db 0
kbd_ctrl:
        db 0, 27, 0, 0, 0, 0, 0, 30, 0, 0, 0, 0, 31, 0, 127, 0
        db 17, 23, 5, 18, 20, 25, 21, 9, 15, 16, 27, 29, 10, 0
        db 1, 19, 4, 6, 7, 8, 10, 11, 12, 0, 0, 0, 0, 28
        db 26, 24, 3, 22, 2, 14, 13, 0, 0, 0, 0, 0, 0, ' ', 0
        times 0x47-($-kbd_ctrl) db 0
kbd_keypad:
        db '789-456+1230.'

; =============================================================================
; INT 16h - keyboard services
; =============================================================================
int16_keyboard:
        sti
        FRAME_ENTER
        mov     bx, BDA_SEG
        mov     ds, bx
        cmp     ah, 0x00
        je      .read
        cmp     ah, 0x10
        je      .read
        cmp     ah, 0x01
        je      .check
        cmp     ah, 0x11
        je      .check
        cmp     ah, 0x02
        je      .shift
        cmp     ah, 0x12
        je      .shift
        cmp     ah, 0x05
        je      .push
        jmp     .exit
.read:                                  ; wait for a key
        cli
        mov     bx, [BDA_KBHEAD]
        cmp     bx, [BDA_KBTAIL]
        jne     .have
        sti                             ; STI's one-instruction delay makes
        hlt                             ; this STI/HLT pair race free
        jmp     .read
.have:  mov     ax, [bx]
        add     bx, 2
        cmp     bx, [BDA_KBEND]
        jb      .nw
        mov     bx, [BDA_KBSTART]
.nw:    mov     [BDA_KBHEAD], bx
        sti
        mov     [bp+F_AX], ax
        jmp     .exit
.check:
        cli
        mov     bx, [BDA_KBHEAD]
        cmp     bx, [BDA_KBTAIL]
        sti
        je      .empty
        mov     ax, [bx]
        mov     [bp+F_AX], ax
        CLEAR_ZF
        jmp     .exit
.empty: SET_ZF
        jmp     .exit
.shift:
        mov     al, [BDA_KBFLAGS]
        mov     [bp+F_AX], al
        jmp     .exit
.push:                                  ; store CX in the buffer
        cli
        mov     bx, [BDA_KBTAIL]
        mov     si, bx
        add     si, 2
        cmp     si, [BDA_KBEND]
        jb      .pw
        mov     si, [BDA_KBSTART]
.pw:    cmp     si, [BDA_KBHEAD]
        je      .full
        mov     [bx], cx
        mov     [BDA_KBTAIL], si
        mov     byte [bp+F_AX], 0
        jmp     .pdone
.full:  mov     byte [bp+F_AX], 1
.pdone: sti
.exit:  FRAME_LEAVE

; =============================================================================
; INT 10h - video services
; =============================================================================
int10_video:
        sti
        cld
        FRAME_ENTER
        mov     si, BDA_SEG
        mov     ds, si
        cmp     ah, 0x1A
        ja      .exit
        mov     bl, ah
        xor     bh, bh
        shl     bx, 1
        mov     si, [cs:int10_table+bx]
        mov     bx, [bp+F_BX]
        call    si
.exit:  FRAME_LEAVE

int10_table:
        dw vid_setmode, vid_shape, vid_setcursor, vid_getcursor     ; 00-03
        dw vid_lightpen, vid_setpage, vid_scrollup, vid_scrolldown  ; 04-07
        dw vid_readchar, vid_writecharattr, vid_writechar, vid_nop  ; 08-0B
        dw vid_putpixel, vid_getpixel, vid_teletype, vid_getmode    ; 0C-0F
        dw vid_palette, vid_font, vid_altselect, vid_writestring    ; 10-13
        dw vid_nop, vid_nop, vid_nop, vid_nop                       ; 14-17
        dw vid_nop, vid_nop, vid_dcc                                ; 18-1A

vid_nop:
        ret

; ---- AH=00h: set video mode AL (bit 7 set = don't clear the screen)
vid_setmode:
        mov     ah, al
        and     al, 0x7F
        cmp     al, 0x13
        je      .ok
        cmp     al, 3
        jbe     .ok
        mov     al, 3                   ; unsupported modes become 80x25 text
.ok:    mov     [BDA_VMODE], al
        mov     dx, EMU_VIDMODE
        out     dx, al
        mov     word [BDA_VCOLS], 80
        mov     word [BDA_VPAGESIZE], 0x1000
        mov     byte [BDA_CHARHEIGHT], 16
        cmp     al, 1
        ja      .not40
        mov     word [BDA_VCOLS], 40
        mov     word [BDA_VPAGESIZE], 0x0800
.not40: cmp     al, 0x13
        jne     .nm13
        mov     word [BDA_VCOLS], 40
        mov     word [BDA_VPAGESIZE], 0xFA00
        mov     byte [BDA_CHARHEIGHT], 8
.nm13:  mov     byte [BDA_VROWS], 24
        mov     word [BDA_VPAGESTART], 0
        mov     byte [BDA_VPAGE], 0
        push    ds
        pop     es
        mov     di, BDA_CURPOS
        mov     cx, 8
        push    ax
        xor     ax, ax
        rep stosw
        pop     ax
        mov     word [BDA_CURSHAPE], 0x0607
        test    ah, 0x80
        jnz     .noclear
        cmp     al, 0x13
        je      .clrgfx
        mov     cx, TEXT_SEG
        mov     es, cx
        xor     di, di
        mov     cx, 0x4000
        mov     ax, 0x0720
        rep stosw
        jmp     .noclear
.clrgfx:
        mov     cx, GFX_SEG
        mov     es, cx
        xor     di, di
        mov     cx, 32000
        xor     ax, ax
        rep stosw
.noclear:
        mov     cx, 0x0607
        call    set_cursor_shape_hw
        mov     dx, 0x3D4               ; display start address = 0
        mov     ax, 0x000C
        out     dx, ax
        mov     ax, 0x000D
        out     dx, ax
        call    update_hw_cursor
        ret

; ---- AH=01h: cursor shape CH = start line, CL = end line
vid_shape:
        mov     [BDA_CURSHAPE], cx
        call    set_cursor_shape_hw
        ret

; program the CRTC cursor start/end registers from CX (CGA style values are
; scaled to the 16 line VGA character cell)
set_cursor_shape_hw:
        mov     ah, ch
        and     ah, 0x60
        and     ch, 0x1F
        and     cl, 0x1F
        cmp     cl, 7
        ja      .noscale
        cmp     ch, 7
        ja      .noscale
        shl     ch, 1
        inc     ch
        shl     cl, 1
.noscale:
        or      ch, ah
        mov     dx, 0x3D4
        mov     al, 0x0A
        mov     ah, ch
        out     dx, ax
        mov     al, 0x0B
        mov     ah, cl
        out     dx, ax
        ret

; ---- AH=02h: set cursor position: BH = page, DH = row, DL = column
vid_setcursor:
        mov     bl, bh
        and     bx, 7
        shl     bx, 1
        mov     [BDA_CURPOS+bx], dx
        call    update_hw_cursor
        ret

; ---- AH=03h: get cursor position and shape
vid_getcursor:
        mov     bl, bh
        and     bx, 7
        shl     bx, 1
        mov     ax, [BDA_CURPOS+bx]
        mov     [bp+F_DX], ax
        mov     ax, [BDA_CURSHAPE]
        mov     [bp+F_CX], ax
        ret

vid_lightpen:
        mov     byte [bp+F_AX+1], 0
        ret

; ---- AH=05h: select active display page AL
vid_setpage:
        cmp     byte [BDA_VMODE], 0x13
        je      .r
        and     al, 7
        mov     [BDA_VPAGE], al
        xor     ah, ah
        mul     word [BDA_VPAGESIZE]
        mov     [BDA_VPAGESTART], ax
        shr     ax, 1                   ; CRTC start address is in characters
        mov     cx, ax
        mov     dx, 0x3D4
        mov     al, 0x0C
        mov     ah, ch
        out     dx, ax
        mov     al, 0x0D
        mov     ah, cl
        out     dx, ax
        call    update_hw_cursor
.r:     ret

; update_hw_cursor: copy the active page's cursor position into the CRTC
update_hw_cursor:
        cmp     byte [BDA_VMODE], 0x13
        je      .r
        mov     bl, [BDA_VPAGE]
        xor     bh, bh
        shl     bx, 1
        mov     dx, [BDA_CURPOS+bx]
        mov     al, dh
        mul     byte [BDA_VCOLS]
        xor     dh, dh
        add     ax, dx
        mov     cx, [BDA_VPAGESTART]
        shr     cx, 1
        add     ax, cx
        mov     cx, ax
        mov     dx, 0x3D4
        mov     al, 0x0E
        mov     ah, ch
        out     dx, ax
        mov     al, 0x0F
        mov     ah, cl
        out     dx, ax
.r:     ret

; text_offset: DI = offset in B800h of row DH, column DL on page BH
text_offset:
        push    ax
        push    dx
        mov     al, bh
        and     ax, 7
        mul     word [BDA_VPAGESIZE]
        mov     di, ax
        pop     dx
        push    dx
        mov     al, dh
        mul     byte [BDA_VCOLS]
        xor     dh, dh
        add     ax, dx
        shl     ax, 1
        add     di, ax
        pop     dx
        pop     ax
        ret

; ---- AH=06h/07h: scroll window up/down
vid_scrollup:
        xor     si, si
        jmp     scroll_window
vid_scrolldown:
        mov     si, 1
        ; fall through

; scroll_window
;   AL = lines (0 = clear window), BH = fill attribute (text) or colour (mode 13h)
;   CH,CL = top row, left column; DH,DL = bottom row, right column
;   SI = 0 up, 1 down.  DS = BDA.
SW_DIR          equ -2
SW_STRIDE       equ -4
SW_WIDTHW       equ -6
SW_LEFT         equ -8
SW_TOP          equ -10
SW_HEIGHT       equ -12
SW_N            equ -14
SW_FILL         equ -16
scroll_window:
        push    bp
        mov     bp, sp
        sub     sp, 16
        mov     [bp+SW_DIR], si
        ; clamp the window to the screen
        mov     ah, [BDA_VCOLS]
        dec     ah
        cmp     dl, ah
        jbe     .c1
        mov     dl, ah
.c1:    cmp     dh, 24
        jbe     .c2
        mov     dh, 24
.c2:    cmp     ch, dh
        ja      .ret
        cmp     cl, dl
        ja      .ret
        ; lineMul / cell size / stride / fill
        mov     ah, 1                   ; AH = lines per character row
        cmp     byte [BDA_VMODE], 0x13
        jne     .text
        mov     ah, 8
        mov     word [bp+SW_STRIDE], 320
        mov     bl, bh
        mov     [bp+SW_FILL], bx        ; colour in both bytes
        ; width in words = (right-left+1)*4, left = left*8
        push    ax
        mov     al, dl
        sub     al, cl
        inc     al
        xor     ah, ah
        shl     ax, 1
        shl     ax, 1
        mov     [bp+SW_WIDTHW], ax
        mov     al, cl
        xor     ah, ah
        push    cx
        mov     cl, 3
        shl     ax, cl
        pop     cx
        mov     [bp+SW_LEFT], ax
        pop     ax
        push    ax
        mov     ax, GFX_SEG
        mov     es, ax
        pop     ax
        jmp     .common
.text:
        push    ax
        mov     ax, [BDA_VCOLS]
        shl     ax, 1
        mov     [bp+SW_STRIDE], ax
        mov     bl, ' '
        mov     [bp+SW_FILL], bx        ; attribute:space
        mov     al, dl
        sub     al, cl
        inc     al
        xor     ah, ah
        mov     [bp+SW_WIDTHW], ax
        mov     al, cl
        xor     ah, ah
        shl     ax, 1
        add     ax, [BDA_VPAGESTART]
        mov     [bp+SW_LEFT], ax
        mov     ax, TEXT_SEG
        mov     es, ax
        pop     ax
.common:
        ; top line, height and count in pixel/char lines
        push    ax
        mov     bl, ah                  ; BL = line multiplier
        mov     al, ch
        mul     bl
        mov     [bp+SW_TOP], ax
        mov     al, dh
        sub     al, ch
        inc     al
        mul     bl
        mov     [bp+SW_HEIGHT], ax
        pop     ax                      ; AL = requested lines
        mul     bl
        mov     [bp+SW_N], ax
        or      ax, ax
        jz      .clearall
        cmp     ax, [bp+SW_HEIGHT]
        jb      .move
.clearall:
        mov     ax, [bp+SW_HEIGHT]
        mov     [bp+SW_N], ax
.move:
        push    ds
        push    es
        pop     ds                      ; DS = ES = video memory
        mov     cx, [bp+SW_HEIGHT]
        sub     cx, [bp+SW_N]           ; CX = lines to copy
        jz      .fill
        cmp     word [bp+SW_DIR], 0
        jne     .down
        xor     bx, bx                  ; BX = line index (0 .. CX-1)
.uploop:
        mov     ax, [bp+SW_TOP]
        add     ax, bx
        call    .lineaddr               ; DI = destination
        push    di
        mov     ax, [bp+SW_TOP]
        add     ax, bx
        add     ax, [bp+SW_N]
        call    .lineaddr
        mov     si, di
        pop     di
        push    cx
        mov     cx, [bp+SW_WIDTHW]
        rep movsw
        pop     cx
        inc     bx
        loop    .uploop
        mov     bx, [bp+SW_HEIGHT]      ; fill the bottom N lines
        sub     bx, [bp+SW_N]
        jmp     .fill2
.down:
        mov     bx, [bp+SW_HEIGHT]
        dec     bx                      ; BX = destination line index
.downloop:
        mov     ax, [bp+SW_TOP]
        add     ax, bx
        call    .lineaddr
        push    di
        mov     ax, [bp+SW_TOP]
        add     ax, bx
        sub     ax, [bp+SW_N]
        call    .lineaddr
        mov     si, di
        pop     di
        push    cx
        mov     cx, [bp+SW_WIDTHW]
        rep movsw
        pop     cx
        dec     bx
        loop    .downloop
        xor     bx, bx                  ; fill the top N lines
        jmp     .fill2
.fill:
        xor     bx, bx
.fill2:
        mov     cx, [bp+SW_N]
.filloop:
        mov     ax, [bp+SW_TOP]
        add     ax, bx
        call    .lineaddr
        push    cx
        mov     cx, [bp+SW_WIDTHW]
        mov     ax, [bp+SW_FILL]
        rep stosw
        pop     cx
        inc     bx
        loop    .filloop
        pop     ds
.ret:   mov     sp, bp
        pop     bp
        ret
.lineaddr:                              ; DI = left + AX * stride
        push    dx
        mul     word [bp+SW_STRIDE]
        add     ax, [bp+SW_LEFT]
        mov     di, ax
        pop     dx
        ret

; ---- AH=08h: read character and attribute at the cursor (page BH)
vid_readchar:
        cmp     byte [BDA_VMODE], 0x13
        jne     .t
        mov     word [bp+F_AX], 0
        ret
.t:     mov     bl, bh
        and     bx, 7
        shl     bx, 1
        mov     dx, [BDA_CURPOS+bx]
        mov     bh, [bp+F_BX+1]
        call    text_offset
        mov     ax, TEXT_SEG
        mov     es, ax
        mov     ax, [es:di]
        mov     [bp+F_AX], ax
        ret

; ---- AH=09h: write character AL with attribute BL, CX times
vid_writecharattr:
        mov     ah, bl
        jmp     write_chars
; ---- AH=0Ah: write character AL, CX times (attribute unchanged)
vid_writechar:
        mov     ah, 0xFF                ; flag: keep attribute
write_chars:
        jcxz    .r
        cmp     byte [BDA_VMODE], 0x13
        je      .gfx
        push    ax
        mov     bl, bh
        and     bx, 7
        shl     bx, 1
        mov     dx, [BDA_CURPOS+bx]
        mov     bh, [bp+F_BX+1]
        call    text_offset
        mov     bx, TEXT_SEG
        mov     es, bx
        pop     ax
        cmp     byte [bp+F_AX+1], 0x0A
        je      .charonly
        rep stosw
        ret
.charonly:
        stosb
        inc     di
        loop    .charonly
.r:     ret
.gfx:   mov     bl, [bp+F_BX]           ; colour
        mov     dx, [BDA_CURPOS]
.gl:    push    cx
        push    dx
        call    gfx_drawchar
        pop     dx
        pop     cx
        inc     dl
        cmp     dl, 40
        jb      .gn
        xor     dl, dl
        inc     dh
.gn:    loop    .gl
        ret

; gfx_drawchar: draw character AL in colour BL at text cell DH,DL (mode 13h)
gfx_drawchar:
        push    ax
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    ds
        push    es
        cmp     dh, 25
        jae     .done
        cmp     dl, 40
        jae     .done
        mov     cx, GFX_SEG
        mov     es, cx
        ; DI = (row*8)*320 + col*8   (column first: MUL overwrites DX)
        push    ax
        mov     al, dl
        xor     ah, ah
        mov     cl, 3
        shl     ax, cl
        mov     di, ax
        mov     al, dh
        xor     ah, ah
        mov     cx, 2560
        mul     cx
        add     di, ax
        pop     ax
        ; SI = font8x8 + char*8
        xor     ah, ah
        mov     cl, 3
        shl     ax, cl
        add     ax, font8x8
        mov     si, ax
        push    cs
        pop     ds
        mov     dh, 8
.row:   lodsb
        mov     ah, al
        mov     cx, 8
.px:    shl     ah, 1
        jnc     .bg
        mov     [es:di], bl
        jmp     .nx
.bg:    mov     byte [es:di], 0
.nx:    inc     di
        loop    .px
        add     di, 312
        dec     dh
        jnz     .row
.done:  pop     es
        pop     ds
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     ax
        ret

; ---- AH=0Ch: write pixel AL at CX,DX (mode 13h)
vid_putpixel:
        cmp     byte [BDA_VMODE], 0x13
        jne     .r
        cmp     cx, 320
        jae     .r
        cmp     dx, 200
        jae     .r
        push    ax
        mov     ax, 320
        mul     dx
        add     ax, cx
        mov     di, ax
        mov     ax, GFX_SEG
        mov     es, ax
        pop     ax
        mov     [es:di], al
.r:     ret

; ---- AH=0Dh: read pixel at CX,DX -> AL
vid_getpixel:
        cmp     byte [BDA_VMODE], 0x13
        jne     .r
        mov     ax, 320
        mul     dx
        add     ax, cx
        mov     di, ax
        mov     ax, GFX_SEG
        mov     es, ax
        mov     al, [es:di]
        mov     [bp+F_AX], al
.r:     ret

; ---- AH=0Eh: teletype output AL (BL = colour in graphics mode)
vid_teletype:
        mov     bh, [BDA_VPAGE]
        mov     si, bx
        mov     bl, bh
        xor     bh, bh
        shl     bx, 1
        mov     dx, [BDA_CURPOS+bx]     ; DH = row, DL = column
        mov     bx, si
        cmp     al, 7
        je      .ret                    ; bell: no speaker
        cmp     al, 8
        je      .bs
        cmp     al, 13
        je      .cr
        cmp     al, 10
        je      .lf
        ; printable character
        cmp     byte [BDA_VMODE], 0x13
        je      .gfx
        call    text_offset
        mov     cx, TEXT_SEG
        mov     es, cx
        mov     [es:di], al
        jmp     .adv
.gfx:   call    gfx_drawchar
.adv:   inc     dl
        cmp     dl, [BDA_VCOLS]
        jb      .setpos
        xor     dl, dl
.lf:    inc     dh
        cmp     dh, 25
        jb      .setpos
        dec     dh
        push    dx
        mov     ax, 0x0601              ; scroll the whole screen up one line
        mov     bh, 0x07
        cmp     byte [BDA_VMODE], 0x13
        jne     .sc
        xor     bh, bh
.sc:    xor     cx, cx
        mov     dh, 24
        mov     dl, [BDA_VCOLS]
        dec     dl
        xor     si, si
        call    scroll_window
        pop     dx
        jmp     .setpos
.bs:    or      dl, dl
        jz      .setpos
        dec     dl
        jmp     .setpos
.cr:    xor     dl, dl
.setpos:
        mov     bl, [BDA_VPAGE]
        xor     bh, bh
        shl     bx, 1
        mov     [BDA_CURPOS+bx], dx
        call    update_hw_cursor
.ret:   ret

; ---- AH=0Fh: get video mode
vid_getmode:
        mov     al, [BDA_VMODE]
        mov     ah, [BDA_VCOLS]
        mov     [bp+F_AX], ax
        mov     al, [BDA_VPAGE]
        mov     [bp+F_BX+1], al
        ret

; ---- AH=10h: palette registers
vid_palette:
        cmp     al, 0x00
        je      .setattr
        cmp     al, 0x03
        je      .blink
        cmp     al, 0x10
        je      .setdac
        cmp     al, 0x12
        je      .setblock
        cmp     al, 0x15
        je      .getdac
        cmp     al, 0x17
        je      .getblock
        ret
.setattr:                               ; BL = register, BH = value
        mov     dx, 0x3DA
        in      al, dx
        mov     dx, 0x3C0
        mov     al, bl
        out     dx, al
        mov     al, bh
        out     dx, al
        mov     al, 0x20
        out     dx, al
        ret
.blink:                                 ; BL = 0 intensity, 1 blink
        mov     dx, 0x3DA
        in      al, dx
        mov     dx, 0x3C0
        mov     al, 0x10
        out     dx, al
        mov     al, 0x04
        or      bl, bl
        jz      .b0
        mov     al, 0x0C
.b0:    out     dx, al
        mov     al, 0x20
        out     dx, al
        ret
.setdac:                                ; BX = index, DH,CH,CL = R,G,B
        mov     al, bl
        mov     dx, 0x3C8
        out     dx, al
        inc     dx
        mov     al, [bp+F_DX+1]
        out     dx, al
        mov     al, ch
        out     dx, al
        mov     al, cl
        out     dx, al
        ret
.setblock:                              ; BX = first, CX = count, ES:DX = table
        mov     al, bl
        mov     si, dx
        mov     es, [bp+F_ES]
        mov     dx, 0x3C8
        out     dx, al
        inc     dx
        jcxz    .sbr
.sb:    mov     al, [es:si]
        out     dx, al
        mov     al, [es:si+1]
        out     dx, al
        mov     al, [es:si+2]
        out     dx, al
        add     si, 3
        loop    .sb
.sbr:   ret
.getdac:
        mov     al, bl
        mov     dx, 0x3C7
        out     dx, al
        mov     dx, 0x3C9
        in      al, dx
        mov     [bp+F_DX+1], al
        in      al, dx
        mov     [bp+F_CX+1], al
        in      al, dx
        mov     [bp+F_CX], al
        ret
.getblock:
        mov     al, bl
        mov     di, dx
        mov     es, [bp+F_ES]
        mov     dx, 0x3C7
        out     dx, al
        mov     dx, 0x3C9
        jcxz    .gbr
.gb:    in      al, dx
        stosb
        in      al, dx
        stosb
        in      al, dx
        stosb
        loop    .gb
.gbr:   ret

; ---- AH=11h: character generator (only AL=30h, get font information)
vid_font:
        cmp     al, 0x30
        jne     .r
        mov     word [bp+F_CX], 16
        mov     byte [bp+F_DX], 24
        mov     word [bp+F_ES], cs
        mov     word [bp+F_BP], font8x8
        cmp     bh, 4
        jne     .r
        mov     word [bp+F_BP], font8x8 + 1024
.r:     ret

; ---- AH=12h: alternate select (BL=10h: get EGA information)
vid_altselect:
        cmp     bl, 0x10
        jne     .r
        mov     word [bp+F_BX], 0x0003  ; colour, 256 KB
        mov     word [bp+F_CX], 0x0009
.r:     ret

; ---- AH=13h: write string ES:BP, CX chars, at DH,DL (active page), attribute BL
;      AL bit 0 = leave the cursor after the string, bit 1 = string has char/attr pairs
vid_writestring:
        jcxz    .r
        mov     si, [bp+F_BP]
        mov     es, [bp+F_ES]
        mov     bl, [BDA_VPAGE]
        xor     bh, bh
        shl     bx, 1
        mov     di, bx                  ; DI = page * 2
        push    word [BDA_CURPOS+di]    ; remember the old cursor
        mov     [BDA_CURPOS+di], dx
        mov     bx, [bp+F_BX]
.l:     mov     al, [es:si]
        inc     si
        test    byte [bp+F_AX], 2
        jz      .noattr
        mov     bl, [es:si]
        inc     si
.noattr:
        push    cx
        push    si
        push    es
        push    di
        push    bx
        cmp     al, 13
        je      .tty
        cmp     al, 10
        je      .tty
        cmp     al, 8
        je      .tty
        cmp     al, 7
        je      .tty
        cmp     byte [BDA_VMODE], 0x13
        je      .tty
        mov     dx, [BDA_CURPOS+di]     ; store char+attribute, then let the
        mov     bh, [BDA_VPAGE]         ; teletype code advance the cursor
        call    text_offset
        mov     cx, TEXT_SEG
        mov     es, cx
        mov     ah, bl
        mov     [es:di], ax
.tty:   call    vid_teletype
        pop     bx
        pop     di
        pop     es
        pop     si
        pop     cx
        loop    .l
        pop     dx
        test    byte [bp+F_AX], 1
        jnz     .r
        mov     [BDA_CURPOS+di], dx     ; restore the cursor
        call    update_hw_cursor
.r:     ret

; ---- AH=1Ah: display combination code
vid_dcc:
        or      al, al
        jnz     .r
        mov     byte [bp+F_AX], 0x1A
        mov     word [bp+F_BX], 0x0008  ; VGA with colour display
.r:     ret

; =============================================================================
; INT 11h / INT 12h
; =============================================================================
int11_equipment:
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     ax, [BDA_EQUIP]
        pop     ds
        iret

int12_memsize:
        push    ds
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     ax, [BDA_MEMSIZE]
        pop     ds
        iret

; =============================================================================
; ATA hard disk (primary master), polled PIO
; =============================================================================
ata_detect:
        push    ds
        push    es
        mov     dx, 0x3F6
        mov     al, 0x02                ; nIEN: no interrupts, we poll
        out     dx, al
        mov     dx, 0x1F6
        mov     al, 0xA0
        out     dx, al
        mov     dx, 0x1F7
        in      al, dx
        cmp     al, 0xFF
        je      .none
        or      al, al
        jz      .none
        mov     al, 0xEC                ; IDENTIFY DEVICE
        out     dx, al
        call    ata_wait_drq
        jc      .none
        mov     ax, EBDA_SEG
        mov     es, ax
        mov     di, EB_IDBUF
        mov     cx, 256
        mov     dx, 0x1F0
.rd:    in      ax, dx
        stosw
        loop    .rd
        mov     ax, [es:EB_IDBUF+2]     ; word 1: cylinders
        mov     [es:EB_HDCYL], ax
        mov     ax, [es:EB_IDBUF+6]     ; word 3: heads
        mov     [es:EB_HDHEADS], ax
        mov     ax, [es:EB_IDBUF+12]    ; word 6: sectors per track
        mov     [es:EB_HDSPT], ax
        mov     ax, [es:EB_IDBUF+120]   ; words 60-61: LBA sectors
        mov     [es:EB_HDTOTAL], ax
        mov     ax, [es:EB_IDBUF+122]
        mov     [es:EB_HDTOTAL+2], ax
        mov     byte [es:EB_HDPRESENT], 1
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     byte [BDA_NUMHD], 1
.none:  pop     es
        pop     ds
        ret

; ata_wait_ready: wait while BSY is set.  CF = 1 on timeout.
ata_wait_ready:
        push    ax
        push    cx
        push    dx
        mov     dx, 0x1F7
        mov     cx, 0xFFFF
.w:     in      al, dx
        test    al, 0x80
        jz      .ok
        loop    .w
        stc
        jmp     .r
.ok:    clc
.r:     pop     dx
        pop     cx
        pop     ax
        ret

; ata_wait_drq: wait for BSY clear, then require DRQ.  CF = 1 on error.
ata_wait_drq:
        push    ax
        push    cx
        push    dx
        mov     dx, 0x1F7
        mov     cx, 0xFFFF
.w:     in      al, dx
        test    al, 0x80
        jz      .nb
        loop    .w
        jmp     .err
.nb:    test    al, 0x01                ; ERR
        jnz     .err
        test    al, 0x08                ; DRQ
        jz      .err
        clc
        jmp     .r
.err:   stc
.r:     pop     dx
        pop     cx
        pop     ax
        ret

; ata_rw: transfer sectors
;   SI:DI = LBA (SI = high word), CL = count (1-255), CH = 0 read / 1 write
;   ES:BX = buffer (advanced by segment so >64 KB transfers work)
;   returns CF = 1 and AH = error code on failure
ata_rw:
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    es
.next:  call    ata_wait_ready
        jc      .timeout
        mov     dx, 0x1F6
        mov     ax, si
        mov     al, ah
        and     al, 0x0F
        or      al, 0xE0                ; LBA mode, master
        out     dx, al
        mov     dx, 0x1F2
        mov     al, 1
        out     dx, al
        inc     dx
        mov     ax, di
        out     dx, al                  ; LBA 0-7
        inc     dx
        mov     al, ah
        out     dx, al                  ; LBA 8-15
        inc     dx
        mov     ax, si
        out     dx, al                  ; LBA 16-23
        mov     dx, 0x1F7
        mov     al, 0x20                ; READ SECTORS
        or      ch, ch
        jz      .cmd
        mov     al, 0x30                ; WRITE SECTORS
.cmd:   out     dx, al
        call    ata_wait_drq
        jc      .ioerr
        push    cx
        cmp     ch, 0
        mov     cx, 256
        mov     dx, 0x1F0
        jne     .write
.rd:    in      ax, dx
        mov     [es:bx], ax
        add     bx, 2
        loop    .rd
        jmp     .xfered
.write: mov     ax, [es:bx]
        out     dx, ax
        add     bx, 2
        loop    .write
        call    ata_wait_ready
        mov     dx, 0x1F7
        in      al, dx
        test    al, 0x01
        pop     cx
        jnz     .ioerr
        push    cx
.xfered:
        pop     cx
        sub     bx, 512
        mov     ax, es
        add     ax, 0x20
        mov     es, ax
        add     di, 1
        adc     si, 0
        dec     cl
        jnz     .next
        xor     ah, ah
        clc
        jmp     .r
.timeout:
        mov     ah, 0x80
        stc
        jmp     .r
.ioerr: mov     ah, 0x04                ; sector not found / read error
        stc
.r:     pop     es
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        ret

; =============================================================================
; INT 13h - disk services (drive 80h = ATA master)
; =============================================================================
int13_disk:
        sti
        FRAME_ENTER
        cmp     ah, 0x00                ; reset works for any drive
        je      .ok
        cmp     dl, 0x80
        jne     .baddrive
        push    ax
        mov     ax, EBDA_SEG
        mov     ds, ax
        pop     ax
        cmp     byte [EB_HDPRESENT], 1
        jne     .notready
        cmp     ah, 0x01
        je      .status
        cmp     ah, 0x02
        je      .readwrite
        cmp     ah, 0x03
        je      .readwrite
        cmp     ah, 0x04
        je      .ok
        cmp     ah, 0x08
        je      .params
        cmp     ah, 0x0C
        je      .ok
        cmp     ah, 0x0D
        je      .ok
        cmp     ah, 0x10
        je      .ok
        cmp     ah, 0x11
        je      .ok
        cmp     ah, 0x15
        je      .type
        cmp     ah, 0x41
        je      .extcheck
        cmp     ah, 0x42
        je      .extrw
        cmp     ah, 0x43
        je      .extrw
        cmp     ah, 0x48
        je      .extparams
        mov     ah, 0x01                ; invalid function
        jmp     .fail

.status:
        mov     ax, BDA_SEG
        mov     ds, ax
        mov     ah, [BDA_DISKSTAT]
        mov     [bp+F_AX+1], ah
        CLEAR_CF
        jmp     .exit

.readwrite:                             ; AL = count, CH/CL = cyl/sector, DH = head
        or      al, al
        jz      .badparam
        mov     bl, cl
        and     bl, 0x3F                ; BL = sector (1-based)
        jz      .badparam
        xor     bh, bh
        cmp     bx, [EB_HDSPT]
        ja      .notfound
        mov     al, cl
        mov     cl, 6
        shr     al, cl
        mov     ah, al
        mov     al, ch                  ; AX = cylinder
        cmp     ax, [EB_HDCYL]
        jae     .notfound
        mov     cl, dh
        xor     ch, ch                  ; CX = head
        cmp     cx, [EB_HDHEADS]
        jae     .notfound
        mul     word [EB_HDHEADS]       ; cyl * heads (fits in 16 bits)
        add     ax, cx
        mul     word [EB_HDSPT]         ; DX:AX = (cyl*heads + head) * spt
        dec     bx
        add     ax, bx
        adc     dx, 0
        mov     si, dx
        mov     di, ax
        mov     cl, [bp+F_AX]           ; count
        mov     ch, 0
        cmp     byte [bp+F_AX+1], 0x03
        jne     .rw2
        mov     ch, 1
.rw2:   mov     es, [bp+F_ES]
        mov     bx, [bp+F_BX]
        call    ata_rw
        jc      .fail
        mov     al, [bp+F_AX]
        jmp     .okal

.params:
        mov     ax, [EB_HDCYL]
        dec     ax                      ; max cylinder
        mov     ch, al
        mov     cl, 6
        shl     ah, cl
        mov     cl, ah
        or      cl, [EB_HDSPT]
        mov     [bp+F_CX], cx
        mov     al, [EB_HDHEADS]
        dec     al
        mov     [bp+F_DX+1], al
        mov     byte [bp+F_DX], 1       ; one hard disk
        mov     word [bp+F_AX], 0
        mov     word [bp+F_BX], 0
        jmp     .ok

.type:
        mov     ax, [EB_HDTOTAL]
        mov     [bp+F_DX], ax
        mov     ax, [EB_HDTOTAL+2]
        mov     [bp+F_CX], ax
        mov     byte [bp+F_AX+1], 0x03  ; fixed disk
        CLEAR_CF
        mov     ah, 0
        jmp     .setstat

.extcheck:
        cmp     bx, 0x55AA
        jne     .badparam1
        mov     word [bp+F_BX], 0xAA55
        mov     word [bp+F_CX], 0x0001  ; fixed disk access subset
        mov     byte [bp+F_AX+1], 0x21
        CLEAR_CF
        jmp     .exit
.badparam1:
        mov     ah, 0x01
        jmp     .fail

.extrw:                                 ; DS:SI = disk address packet
        mov     ds, [bp+F_DS]
        mov     si, [bp+F_SI]
        cmp     word [si+12], 0         ; LBA above 2^32 not supported
        jne     .notfound
        cmp     word [si+14], 0
        jne     .notfound
        mov     ax, [si+2]              ; sector count
        or      ax, ax
        jz      .ok
        les     bx, [si+4]              ; buffer
        mov     di, [si+8]
        mov     dx, [si+10]
        mov     si, dx                  ; SI:DI = LBA
        mov     dx, ax                  ; DX = sectors left
        mov     ch, 0
        cmp     byte [bp+F_AX+1], 0x43
        jne     .ex1
        mov     ch, 1
.ex1:   mov     cl, 255
        cmp     dx, 255
        jae     .ex2
        mov     cl, dl
.ex2:   call    ata_rw
        jc      .fail
        push    cx
        xor     ch, ch
        sub     dx, cx
        add     di, cx
        adc     si, 0
        mov     ax, es                  ; advance buffer by CX*512 bytes
        push    cx
        mov     cl, 5
        pop     cx
        push    dx
        mov     dx, cx
        mov     cl, 5
        shl     dx, cl
        add     ax, dx
        mov     es, ax
        pop     dx
        pop     cx
        or      dx, dx
        jnz     .ex1
        jmp     .ok

.extparams:                             ; DS:SI = result buffer
        push    ds
        pop     es                      ; ES = EBDA
        mov     ds, [bp+F_DS]
        mov     si, [bp+F_SI]
        mov     word [si], 0x1A
        mov     word [si+2], 0x0002     ; CHS information valid
        mov     ax, [es:EB_HDCYL]
        mov     [si+4], ax
        mov     word [si+6], 0
        mov     ax, [es:EB_HDHEADS]
        mov     [si+8], ax
        mov     word [si+10], 0
        mov     ax, [es:EB_HDSPT]
        mov     [si+12], ax
        mov     word [si+14], 0
        mov     ax, [es:EB_HDTOTAL]
        mov     [si+16], ax
        mov     ax, [es:EB_HDTOTAL+2]
        mov     [si+18], ax
        mov     word [si+20], 0
        mov     word [si+22], 0
        mov     word [si+24], 512
        jmp     .ok

.baddrive:
        mov     ah, 0x01
        jmp     .fail
.notready:
        mov     ah, 0x80
        jmp     .fail
.badparam:
        mov     ah, 0x01
        jmp     .fail
.notfound:
        mov     ah, 0x04
.fail:  mov     [bp+F_AX+1], ah
        SET_CF
        jmp     .setstat
.okal:  mov     [bp+F_AX], al
.ok:    mov     byte [bp+F_AX+1], 0
        CLEAR_CF
        xor     ah, ah
.setstat:
        mov     bx, BDA_SEG
        mov     ds, bx
        mov     [BDA_DISKSTAT], ah
.exit:  FRAME_LEAVE

; =============================================================================
; INT 14h - serial port (COM1 only)
; =============================================================================
int14_serial:
        sti
        FRAME_ENTER
        or      dx, dx
        jnz     .timeout
        mov     dx, 0x3F8
        cmp     ah, 0x00
        je      .status
        cmp     ah, 0x01
        je      .send
        cmp     ah, 0x02
        je      .recv
        cmp     ah, 0x03
        je      .status
        jmp     .exit
.send:  mov     bl, al
        mov     dx, 0x3FD
        mov     cx, 0xFFFF
.sw:    in      al, dx
        test    al, 0x20
        jnz     .sready
        loop    .sw
        jmp     .timeout
.sready:
        mov     dx, 0x3F8
        mov     al, bl
        out     dx, al
        mov     dx, 0x3FD
        in      al, dx
        mov     [bp+F_AX+1], al
        jmp     .exit
.recv:  mov     dx, 0x3FD
        mov     cx, 0xFFFF
.rw:    in      al, dx
        test    al, 0x01
        jnz     .rready
        loop    .rw
        jmp     .timeout
.rready:
        and     al, 0x1E
        mov     [bp+F_AX+1], al
        mov     dx, 0x3F8
        in      al, dx
        mov     [bp+F_AX], al
        jmp     .exit
.status:
        mov     dx, 0x3FD
        in      al, dx
        mov     [bp+F_AX+1], al
        inc     dx
        in      al, dx
        mov     [bp+F_AX], al
        jmp     .exit
.timeout:
        or      byte [bp+F_AX+1], 0x80
.exit:  FRAME_LEAVE

; =============================================================================
; INT 15h - system services (AH=86h wait, AH=88h extended memory)
; =============================================================================
int15_system:
        sti
        FRAME_ENTER
        cmp     ah, 0x86
        je      .wait
        cmp     ah, 0x88
        je      .extmem
        mov     byte [bp+F_AX+1], 0x86  ; function not supported
        SET_CF
        jmp     .exit
.extmem:
        mov     word [bp+F_AX], 0
        CLEAR_CF
        jmp     .exit
.wait:                                  ; CX:DX = microseconds (55 ms resolution)
        mov     ax, dx
        mov     dx, cx
        mov     bx, 54925
        cmp     dx, bx
        jae     .maxwait
        div     bx
        inc     ax
        jmp     .w0
.maxwait:
        mov     ax, 0xFFFF
.w0:    mov     cx, ax                  ; CX = ticks to wait
        mov     bx, BDA_SEG
        mov     ds, bx
        mov     bx, [BDA_TICKS]
.w1:    hlt
        mov     ax, [BDA_TICKS]
        sub     ax, bx
        cmp     ax, cx
        jb      .w1
        CLEAR_CF
        mov     byte [bp+F_AX+1], 0
.exit:  FRAME_LEAVE

; =============================================================================
; INT 18h / INT 19h - bootstrap
; =============================================================================
int18_nobasic:
        sti
        mov     si, msg_noboot
        call    print_str
        jmp     halt_system

int19_boot:
        sti
        xor     ax, ax
        mov     es, ax
        mov     bx, 0x7C00
        mov     ax, 0x0201              ; read 1 sector
        mov     cx, 0x0001              ; cylinder 0, sector 1
        mov     dx, 0x0080              ; head 0, drive 80h
        int     0x13
        jc      .nodisk
        cmp     word [es:0x7DFE], 0xAA55
        jne     .nosig
        cli
        xor     ax, ax
        mov     ds, ax
        mov     es, ax
        mov     ss, ax
        mov     sp, 0x7C00
        xor     bx, bx
        xor     cx, cx
        xor     si, si
        xor     di, di
        xor     bp, bp
        mov     dx, 0x0080              ; DL = boot drive
        sti
        jmp     0x0000:0x7C00
.nodisk:
        mov     si, msg_nodisk
        call    print_str
        jmp     halt_system
.nosig:
        mov     si, msg_nosig
        call    print_str
        jmp     halt_system

msg_noboot      db 'No bootable device.', 13, 10, 0
msg_nodisk      db 'No hard disk (or it could not be read).', 13, 10, 0
msg_nosig       db 'The boot sector does not end with the signature 55h AAh', 13, 10
                db '(add  "times 510-($-$$) db 0"  and  "dw 0xAA55"  at the end).', 13, 10, 0

; =============================================================================
; INT 1Ah - time of day
; =============================================================================
int1a_time:
        sti
        FRAME_ENTER
        mov     bx, BDA_SEG
        mov     ds, bx
        cmp     ah, 0x00
        je      .getticks
        cmp     ah, 0x01
        je      .setticks
        cmp     ah, 0x02
        je      .gettime
        cmp     ah, 0x04
        je      .getdate
        cmp     ah, 0x03
        je      .okexit
        cmp     ah, 0x05
        je      .okexit
        SET_CF
        jmp     .exit
.getticks:
        cli
        mov     ax, [BDA_TICKS]
        mov     [bp+F_DX], ax
        mov     ax, [BDA_TICKS+2]
        mov     [bp+F_CX], ax
        mov     al, [BDA_MIDNIGHT]
        mov     byte [BDA_MIDNIGHT], 0
        sti
        mov     [bp+F_AX], al
        jmp     .exit
.setticks:
        cli
        mov     [BDA_TICKS], dx
        mov     [BDA_TICKS+2], cx
        mov     byte [BDA_MIDNIGHT], 0
        sti
        jmp     .exit
.gettime:
        mov     al, 4
        call    cmos_read
        mov     [bp+F_CX+1], al         ; CH = hours (BCD)
        mov     al, 2
        call    cmos_read
        mov     [bp+F_CX], al           ; CL = minutes
        mov     al, 0
        call    cmos_read
        mov     [bp+F_DX+1], al         ; DH = seconds
        mov     byte [bp+F_DX], 0
        jmp     .okexit
.getdate:
        mov     al, 0x32
        call    cmos_read
        mov     [bp+F_CX+1], al         ; CH = century
        mov     al, 9
        call    cmos_read
        mov     [bp+F_CX], al           ; CL = year
        mov     al, 8
        call    cmos_read
        mov     [bp+F_DX+1], al         ; DH = month
        mov     al, 7
        call    cmos_read
        mov     [bp+F_DX], al           ; DL = day
.okexit:
        CLEAR_CF
.exit:  FRAME_LEAVE

; cmos_read: AL = register -> AL = value
cmos_read:
        out     0x70, al
        in      al, 0x71
        ret

; bcd2bin: AL (BCD) -> AL (binary)
bcd2bin:
        push    cx
        mov     ch, al
        and     ch, 0x0F
        mov     cl, 4
        shr     al, cl
        mov     cl, 10
        mul     cl
        add     al, ch
        pop     cx
        ret

; =============================================================================
; .COM program support: a tiny subset of MS-DOS
; =============================================================================
start_com:
        mov     ax, COM_SEG
        mov     es, ax
        mov     word [es:0x00], 0x20CD          ; INT 20h at PSP:0000
        mov     word [es:0x02], EBDA_SEG        ; top of memory
        mov     byte [es:0x80], 0               ; empty command tail
        mov     byte [es:0x81], 0x0D
        xor     ax, ax                          ; install INT 20h / 21h
        mov     es, ax
        mov     word [es:0x20*4], int20_terminate
        mov     word [es:0x20*4+2], cs
        mov     word [es:0x21*4], int21_dos
        mov     word [es:0x21*4+2], cs
        mov     word [es:0x27*4], int20_terminate
        mov     word [es:0x27*4+2], cs
        cli
        mov     ax, COM_SEG
        mov     ds, ax
        mov     es, ax
        mov     ss, ax
        mov     sp, 0xFFFE
        mov     word [0xFFFE], 0                ; RET from the program -> PSP:0000 (INT 20h)
        xor     ax, ax
        xor     bx, bx
        xor     cx, cx
        xor     dx, dx
        xor     si, si
        xor     di, di
        xor     bp, bp
        sti
        jmp     COM_SEG:0x0100

int20_terminate:
        xor     al, al
        jmp     terminate

int21_dos:
        sti
        FRAME_ENTER
        cmp     ah, 0x4C
        je      dos_exit
        cmp     ah, 0x00
        je      dos_exit0
        cmp     ah, 0x0C
        ja      .high
        mov     bl, ah
        xor     bh, bh
        shl     bx, 1
        mov     si, [cs:dos_table+bx]
        mov     bx, [bp+F_BX]
        call    si
        jmp     dos_return
.high:  cmp     ah, 0x19
        je      dos_getdrive
        cmp     ah, 0x0E
        je      dos_setdrive
        cmp     ah, 0x1A
        je      dos_return
        cmp     ah, 0x25
        je      dos_setvect
        cmp     ah, 0x2A
        je      dos_getdate
        cmp     ah, 0x2C
        je      dos_gettime
        cmp     ah, 0x30
        je      dos_version
        cmp     ah, 0x35
        je      dos_getvect
        cmp     ah, 0x4D
        je      dos_retcode
        ; unsupported function: AX = 1 (invalid function), CF = 1
        mov     word [bp+F_AX], 1
        SET_CF
dos_return:
        FRAME_LEAVE

dos_table:
        dw dos_return_near, dos_readecho, dos_putchar, dos_nop     ; 00-03
        dw dos_nop, dos_nop, dos_directio, dos_readraw             ; 04-07
        dw dos_readraw, dos_putstr, dos_bufinput, dos_instatus     ; 08-0B
        dw dos_flush                                               ; 0C

dos_nop:
dos_return_near:
        ret

dos_exit0:
        xor     al, al
dos_exit:
        jmp     terminate

; read a key for DOS: AL = character (extended keys return 0, then the scan code)
dos_getkey:
        push    ds
        mov     bx, EBDA_SEG
        mov     ds, bx
        mov     al, [EB_DOSSCAN]
        or      al, al
        jz      .read
        mov     byte [EB_DOSSCAN], 0
        pop     ds
        ret
.read:  xor     ah, ah
        int     0x16
        or      al, al
        jz      .ext
        cmp     al, 0xE0
        jne     .r
        or      ah, ah
        jz      .r
.ext:   mov     [EB_DOSSCAN], ah
        xor     al, al
.r:     pop     ds
        ret

; output AL to the screen
dos_out:
        push    ax
        push    bx
        mov     ah, 0x0E
        xor     bx, bx
        int     0x10
        pop     bx
        pop     ax
        ret

dos_readecho:                           ; AH=01h
        call    dos_getkey
        mov     [bp+F_AX], al
        or      al, al
        jz      .r
        call    dos_out
.r:     ret

dos_putchar:                            ; AH=02h, DL = character
        mov     al, dl
        call    dos_out
        mov     [bp+F_AX], al
        ret

dos_directio:                           ; AH=06h
        cmp     dl, 0xFF
        je      .input
        mov     al, dl
        call    dos_out
        mov     [bp+F_AX], al
        ret
.input: push    ds
        mov     bx, EBDA_SEG
        mov     ds, bx
        cmp     byte [EB_DOSSCAN], 0
        pop     ds
        jne     .have
        mov     ah, 0x01
        int     0x16
        jnz     .have
        mov     byte [bp+F_AX], 0
        SET_ZF
        ret
.have:  call    dos_getkey
        mov     [bp+F_AX], al
        CLEAR_ZF
        ret

dos_readraw:                            ; AH=07h/08h
        call    dos_getkey
        mov     [bp+F_AX], al
        ret

dos_putstr:                             ; AH=09h, DS:DX = '$'-terminated string
        mov     ds, [bp+F_DS]
        mov     si, dx
.l:     mov     al, [si]
        cmp     al, '$'
        je      .d
        call    dos_out
        inc     si
        jmp     .l
.d:     mov     byte [bp+F_AX], '$'
        ret

dos_bufinput:                           ; AH=0Ah, DS:DX = buffer
        mov     es, [bp+F_DS]
        mov     di, dx
        mov     cl, [es:di]             ; CL = buffer size
        xor     ch, ch                  ; CH = characters typed
        or      cl, cl
        jz      .r
.l:     call    dos_getkey
        or      al, al
        jnz     .chr
        call    dos_getkey              ; discard the extended scan code
        jmp     .l
.chr:   cmp     al, 13
        je      .enter
        cmp     al, 8
        je      .bs
        mov     bl, ch
        inc     bl
        cmp     bl, cl                  ; leave room for the CR
        jae     .l
        mov     bl, ch
        xor     bh, bh
        mov     [es:di+bx+2], al
        inc     ch
        call    dos_out
        jmp     .l
.bs:    or      ch, ch
        jz      .l
        dec     ch
        mov     al, 8
        call    dos_out
        mov     al, ' '
        call    dos_out
        mov     al, 8
        call    dos_out
        jmp     .l
.enter: mov     bl, ch
        xor     bh, bh
        mov     byte [es:di+bx+2], 13
        mov     [es:di+1], ch
        call    dos_out
.r:     ret

dos_instatus:                           ; AH=0Bh
        mov     ah, 0x01
        int     0x16
        mov     al, 0
        jz      .r
        mov     al, 0xFF
.r:     mov     [bp+F_AX], al
        ret

dos_flush:                              ; AH=0Ch: flush, then run function AL
.fl:    mov     ah, 0x01
        int     0x16
        jz      .done
        xor     ah, ah
        int     0x16
        jmp     .fl
.done:  mov     al, [bp+F_AX]
        cmp     al, 0x01
        je      dos_readecho
        cmp     al, 0x06
        je      dos_directio
        cmp     al, 0x07
        je      dos_readraw
        cmp     al, 0x08
        je      dos_readraw
        cmp     al, 0x0A
        je      dos_bufinput
        ret

dos_getdrive:                           ; AH=19h
        mov     byte [bp+F_AX], 2       ; C:
        jmp     dos_return
dos_setdrive:                           ; AH=0Eh
        mov     byte [bp+F_AX], 3
        jmp     dos_return

dos_setvect:                            ; AH=25h: vector AL = DS:DX
        xor     bx, bx
        mov     es, bx
        mov     bl, al
        shl     bx, 1
        shl     bx, 1
        cli
        mov     [es:bx], dx
        mov     ax, [bp+F_DS]
        mov     [es:bx+2], ax
        sti
        jmp     dos_return

dos_getvect:                            ; AH=35h: ES:BX = vector AL
        xor     bx, bx
        mov     es, bx
        mov     bl, al
        shl     bx, 1
        shl     bx, 1
        mov     ax, [es:bx]
        mov     [bp+F_BX], ax
        mov     ax, [es:bx+2]
        mov     [bp+F_ES], ax
        jmp     dos_return

dos_getdate:                            ; AH=2Ah
        mov     al, 0x32
        call    cmos_read
        call    bcd2bin
        mov     bl, 100
        mul     bl
        mov     cx, ax
        mov     al, 9
        call    cmos_read
        call    bcd2bin
        xor     ah, ah
        add     cx, ax
        mov     [bp+F_CX], cx
        mov     al, 8
        call    cmos_read
        call    bcd2bin
        mov     [bp+F_DX+1], al
        mov     al, 7
        call    cmos_read
        call    bcd2bin
        mov     [bp+F_DX], al
        mov     al, 6
        call    cmos_read
        call    bcd2bin
        dec     al                      ; CMOS: 1 = Sunday; DOS: 0 = Sunday
        mov     [bp+F_AX], al
        jmp     dos_return

dos_gettime:                            ; AH=2Ch
        mov     al, 4
        call    cmos_read
        call    bcd2bin
        mov     [bp+F_CX+1], al
        mov     al, 2
        call    cmos_read
        call    bcd2bin
        mov     [bp+F_CX], al
        mov     al, 0
        call    cmos_read
        call    bcd2bin
        mov     [bp+F_DX+1], al
        mov     byte [bp+F_DX], 0
        jmp     dos_return

dos_version:                            ; AH=30h
        mov     word [bp+F_AX], 0x0005  ; DOS 5.0
        mov     word [bp+F_BX], 0
        mov     word [bp+F_CX], 0
        jmp     dos_return

dos_retcode:                            ; AH=4Dh
        mov     word [bp+F_AX], 0
        jmp     dos_return

; =============================================================================
; Fonts and fixed ROM locations
; =============================================================================
        times 0xE000-($-$$) db 0xFF
font8x8:                                ; complete 8x8 font (INT 43h), upper half at +400h (INT 1Fh)
        incbin  "font8x8.bin"

        times 0xFA6E-($-$$) db 0xFF
font8x8_low:                            ; IBM compatible location of characters 00h-7Fh
        incbin  "font8x8.bin", 0, 1024

        times 0xFFF0-($-$$) db 0xFF
reset_vector:
        jmp     0xF000:post
        db      '12/11/26'
        db      0
        db      0xFC                    ; model byte: AT
        db      0
