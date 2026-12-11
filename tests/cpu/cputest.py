#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Neil Klingensmith
"""Differential CPU test: emu86 vs. QEMU.

Generates a bootable disk image containing a few hundred randomized
single-instruction tests.  Each test loads random register/flag values,
executes one instruction, and prints all registers, FLAGS and a checksum of a
256-byte scratch memory area to COM1.  The same image is run in QEMU and in
emu86-run and the outputs are compared, ignoring flags that Intel documents
as undefined for that instruction.

Known, intentional differences between a real 8086/80186 and QEMU's modern
CPU are avoided (PUSH SP, PUSHF bits 12-15, AAA/AAS with AL carry-out, divide
faults, shift counts >= 32 on 8086).

Usage: cputest.py <emu86-run> [--seed N] [--count N] [--qemu qemu-system-i386]
"""
import argparse, os, random, subprocess, sys, tempfile

CF, PF, AF, ZF, SF, OF, DF = 0x1, 0x4, 0x10, 0x40, 0x80, 0x800, 0x400
ALLF = CF | PF | AF | ZF | SF | OF | DF

R16 = ["ax", "bx", "cx", "dx", "si", "di", "bp"]
R8 = ["al", "ah", "bl", "bh", "cl", "ch", "dl", "dh"]
ALU = ["add", "or", "adc", "sbb", "and", "sub", "xor", "cmp"]
LOGIC = {"or", "and", "xor", "test"}


class Gen:
    def __init__(self, rng):
        self.r = rng

    def w(self):
        return self.r.randrange(0x10000)

    def b(self):
        return self.r.randrange(0x100)

    def mem(self, size=None):
        # memory operand inside the scratch area (BX/SI/DI/BP limited to 0..3Fh by setup)
        forms = ["[bx]", "[si]", "[di]", "[bx+si+%d]", "[bx+di+%d]", "[bp+si+%d]", "[bp+di+%d]",
                 "[si+%d]", "[di+%d]", "[bp+%d]", "[bx+%d]", "[%d]"]
        f = self.r.choice(forms)
        if "%d" in f:
            f = f % self.r.randrange(0, 0x40)
        if size:
            f = size + " " + f
        return f

    def test(self):
        """Return (instruction text lines, flag mask, register overrides)."""
        r = self.r
        kind = r.choice(["alu", "alu", "alu", "unary", "muldiv", "shift", "shift", "bcd", "misc",
                         "string", "jcc", "loop", "stack", "imul3", "lea"])
        regs = {}
        mask = ALLF
        if kind == "alu":
            op = r.choice(ALU + ["test"])
            form = r.randrange(6)
            w = r.random() < 0.5
            reg = r.choice(R16 if w else R8)
            if form == 0:
                src = r.choice(R16 if w else R8)
                ins = f"{op} {reg},{src}"
            elif form == 1:
                ins = f"{op} {reg},{self.mem()}"
            elif form == 2:
                ins = f"{op} {self.mem()},{reg}"
            elif form == 3:
                ins = f"{op} {reg},{self.w() if w else self.b()}"
            elif form == 4:
                ins = f"{op} {self.mem('word' if w else 'byte')},{self.w() if w else self.b()}"
            else:  # sign-extended imm8
                if op == "test":
                    op = "add"
                ins = f"{op} {self.mem('word') if r.random() < .5 else r.choice(R16)},byte {r.randrange(-128, 128)}"
            if op in LOGIC:
                mask &= ~AF
            return [ins], mask, regs
        if kind == "unary":
            op = r.choice(["inc", "dec", "neg", "not"])
            w = r.random() < 0.5
            tgt = r.choice([r.choice(R16 if w else R8), self.mem("word" if w else "byte")])
            return [f"{op} {tgt}"], mask, regs
        if kind == "muldiv":
            op = r.choice(["mul", "imul", "div", "idiv"])
            w = r.random() < 0.5
            if op in ("mul", "imul"):
                src = r.choice([r.choice(["bx", "cx", "si", "di"] if w else ["bl", "bh", "cl", "ch"]),
                                self.mem("word" if w else "byte")])
                return [f"{op} {src}"], CF | OF, regs
            # division: choose the divisor register and make the quotient fit
            if w:
                d = r.randrange(1, 0x10000)
                if op == "div":
                    q, rem = r.randrange(0x10000), r.randrange(d)
                    val = q * d + rem
                else:
                    ds = d - 0x10000 if d >= 0x8000 else d
                    q = r.randrange(-0x8000, 0x8000)
                    rem = r.randrange(abs(ds)) * (1 if q * ds >= 0 else -1)
                    val = q * ds + rem
                    if not (-(1 << 31) <= val < (1 << 31)):
                        val = ds
                    val &= 0xFFFFFFFF
                regs = {"cx": d, "dx": (val >> 16) & 0xFFFF, "ax": val & 0xFFFF}
                return [f"{op} cx"], 0, regs
            d = r.randrange(1, 0x100)
            if op == "div":
                val = r.randrange(0x100) * d + r.randrange(d)
            else:
                ds = d - 0x100 if d >= 0x80 else d
                q = r.randrange(-0x80, 0x80)
                rem = r.randrange(abs(ds)) * (1 if q * ds >= 0 else -1)
                val = (q * ds + rem) & 0xFFFF
            regs = {"cx": d, "ax": val}
            return [f"{op} cl"], 0, regs
        if kind == "shift":
            op = r.choice(["rol", "ror", "rcl", "rcr", "shl", "shr", "sar"])
            w = r.random() < 0.5
            bits = 16 if w else 8
            tgt = r.choice([r.choice(["ax", "bx", "dx", "si"] if w else ["al", "ah", "bl", "dh"]),
                            self.mem("word" if w else "byte")])
            how = r.randrange(3)
            if how == 0:
                count = 1
                ins = f"{op} {tgt},1"
            elif how == 1:
                count = r.choice([0, 1, 2, 3, 7, 8, 9, 15, 16, 17, r.randrange(32)])
                regs = {"cx": count | (r.randrange(256) << 8) & 0xE000}
                regs["cx"] = count
                ins = f"{op} {tgt},cl"
            else:
                count = r.randrange(32)
                ins = f"{op} {tgt},{count}"
            count &= 31
            if op in ("rcl", "rcr") and count and count % (bits + 1) == 0:
                # QEMU zeroes the operand here; real x86 CPUs leave it unchanged.
                return [f"{op} {tgt},1"], mask & ~AF, regs
            if count != 1:
                mask &= ~OF
            mask &= ~AF
            if op in ("shl", "shr", "sar") and count > bits:
                mask &= ~CF
            if op in ("shl", "shr", "sar") and count == 0:
                mask = ALLF
            return [ins], mask, regs
        if kind == "bcd":
            op = r.choice(["daa", "das", "aaa", "aas", "aam", "aad"])
            al = self.b()
            if op == "daa" or op == "das":
                mask &= ~OF
            elif op == "aaa":
                al = r.randrange(0xFA)
                mask &= ~(OF | SF | ZF | PF)
            elif op == "aas":
                al = r.randrange(6, 0x100)
                mask &= ~(OF | SF | ZF | PF)
            else:
                mask &= ~(OF | AF | CF)
                if r.random() < 0.3:
                    op += f" {r.randrange(1, 128)}"  # QEMU mishandles imm8 > 127
            regs = {"ax": (self.b() << 8) | al}
            return [op], mask, regs
        if kind == "misc":
            choice = r.choice(["cbw", "cwd", "xchg", "lahf", "sahf", "clc", "stc", "cmc", "cld", "std",
                               "xlat", "lds", "les", "popf", "mov8", "movseg"])
            if choice == "xchg":
                w = r.random() < 0.5
                a = r.choice(R16 if w else R8)
                b = r.choice([r.choice(R16 if w else R8), self.mem()])
                return [f"xchg {a},{b}"], mask, regs
            if choice == "xlat":
                regs = {"bx": r.randrange(0x40), "ax": self.w()}
                return ["xlatb"], mask, regs
            if choice in ("lds", "les"):
                return [f"{choice} si,{self.mem()}", "mov ax,es", "mov bx,ds", "mov cx,0x2000",
                        "mov es,cx", "mov ds,cx"], mask, regs
            if choice == "popf":
                return [f"mov ax,{self.w() & 0x0FD5}", "push ax", "popf"], mask, regs
            if choice == "mov8":
                return [f"mov {r.choice(R8)},{r.choice([self.mem(), str(self.b())])}"], mask, regs
            if choice == "movseg":
                return [f"mov es,{self.mem()}", "mov ax,es", "mov cx,0x2000", "mov es,cx"], mask, regs
            return [choice], mask, regs
        if kind == "string":
            op = r.choice(["movsb", "movsw", "stosb", "stosw", "lodsb", "lodsw", "cmpsb", "cmpsw",
                           "scasb", "scasw"])
            prefix = ""
            if r.random() < 0.6:
                if op.startswith(("cmps", "scas")):
                    prefix = r.choice(["repe ", "repne "])
                else:
                    prefix = "rep "
            regs = {"cx": r.randrange(0, 12), "si": r.randrange(0x18, 0x60), "di": r.randrange(0x18, 0x60)}
            lines = [r.choice(["cld", "std"]), prefix + op]
            return lines, mask, regs
        if kind == "jcc":
            cc = r.choice(["jo", "jno", "jc", "jnc", "jz", "jnz", "jbe", "ja", "js", "jns", "jp", "jnp",
                           "jl", "jge", "jle", "jg"])
            return [f"{cc} %%t", "mov dx,1", "jmp short %%e", "%%t: mov dx,2", "%%e:"], mask, regs
        if kind == "loop":
            op = r.choice(["loop", "loope", "loopne", "jcxz"])
            regs = {"cx": r.choice([0, 1, 2, 5, 0xFFFF])}
            return [f"{op} %%t", "mov dx,1", "jmp short %%e", "%%t: mov dx,2", "%%e:"], mask, regs
        if kind == "stack":
            choice = r.choice(["pushpop", "pusha", "enter", "pushimm", "popmem"])
            if choice == "pushpop":
                a, b = r.choice(R16), r.choice(R16)
                return [f"push {a}", f"pop {b}"], mask, regs
            if choice == "pusha":
                return ["pusha", "mov ax,0x1234", "mov bp,0x22", "popa"], mask, regs
            if choice == "enter":
                return [f"enter {r.randrange(0, 0x20)},{r.choice([0, 0, 1, 2, 3])}", "mov ax,sp", "mov bx,bp",
                        "leave"], mask, regs
            if choice == "pushimm":
                return [f"push {r.choice(['word ' + str(self.w()), 'byte ' + str(r.randrange(-128, 128))])}",
                        "pop dx"], mask, regs
            return [f"push word {self.w()}", f"pop word {self.mem()}"], mask, regs
        if kind == "imul3":
            src = r.choice([r.choice(R16), self.mem()])
            imm = r.choice([self.w(), r.randrange(-128, 128)])
            return [f"imul {r.choice(R16)},{src},{imm}"], CF | OF, regs
        if kind == "lea":
            return [f"lea {r.choice(R16)},{self.mem()}"], mask, regs
        raise AssertionError(kind)


HARNESS = r"""
        cpu 186
        bits 16
        org 0
; ---------------------------------------------------------------- sector 0: loader
        cli
        xor ax, ax
        mov ss, ax
        mov sp, 0x7000
        mov ds, ax
        sti
        mov [0x600], dl              ; boot drive
        ; copy ourselves... we run at 0000:7C00 with org 0 -> use CS = 07C0
        jmp 0x07C0:loader
loader:
        mov ax, cs
        mov ds, ax
        mov word [dap_seg], 0x1000
        mov word [dap_lba], 1
.again: cmp word [sectors_left], 0
        je .done
        mov ax, [sectors_left]
        cmp ax, 64
        jbe .n
        mov ax, 64
.n:     mov [dap_count], ax
        sub [sectors_left], ax
        mov si, dap
        mov ah, 0x42
        xor bx, bx
        mov es, bx
        mov dl, [es:0x600]
        int 0x13
        jc .fail
        mov ax, [dap_count]
        add [dap_lba], ax
        mov cl, 5
        shl ax, cl
        add [dap_seg], ax
        jmp .again
.done:  jmp 0x1000:0
.fail:  mov al, '!'
        mov dx, 0x3F8
        out dx, al
        cli
        hlt
dap:            db 16, 0
dap_count:      dw 0
dap_off:        dw 0
dap_seg:        dw 0
dap_lba:        dd 0, 0
sectors_left:   dw 128
        times 510-($-$$) db 0
        dw 0xAA55
; ---------------------------------------------------------------- tests (loaded at 1000:0000)
        section tests follows=.text vstart=0
tests_start:
        mov ax, 0x2000
        mov es, ax
        xor di, di
        mov si, initdata
        mov ax, cs
        mov ds, ax
        mov cx, 128
        cld
        rep movsw
        jmp main

putc:                                   ; AL -> COM1
        push dx
        push ax
        mov dx, 0x3FD
.w:     in al, dx
        test al, 0x20
        jz .w
        pop ax
        mov dx, 0x3F8
        out dx, al
        pop dx
        ret

puthex:                                 ; AX as 4 hex digits + space
        push cx
        push ax
        push bx
        mov bx, ax
        mov cx, 4
.l:     push cx
        mov cl, 4
        rol bx, cl
        pop cx
        mov al, bl
        and al, 15
        add al, '0'
        cmp al, '9'
        jbe .p
        add al, 7
.p:     call putc
        loop .l
        mov al, ' '
        call putc
        pop bx
        pop ax
        pop cx
        ret

dump:                                   ; print registers, flags and memory checksum
        pushf
        mov [cs:sv_ax], ax
        pop ax
        mov [cs:sv_fl], ax
        mov [cs:sv_sp], sp
        add word [cs:sv_sp], 2
        mov ax, [cs:sv_ax]
        call puthex
        mov ax, bx
        call puthex
        mov ax, cx
        call puthex
        mov ax, dx
        call puthex
        mov ax, si
        call puthex
        mov ax, di
        call puthex
        mov ax, bp
        call puthex
        mov ax, [cs:sv_sp]
        call puthex
        mov ax, [cs:sv_fl]
        call puthex
        ; checksum of 2000:0000-00FF
        push ds
        mov ax, 0x2000
        mov ds, ax
        xor bx, bx
        xor ax, ax
.ck:    mov cl, 1
        rol ax, cl
        xor ax, [bx]
        add bx, 2
        cmp bx, 0x100
        jb .ck
        pop ds
        call puthex
        mov al, 10
        call putc
        ret
sv_ax:  dw 0
sv_fl:  dw 0
sv_sp:  dw 0
initdata:
"""

FOOTER = r"""
        mov al, 'E'
        call putc
        mov al, 'N'
        call putc
        mov al, 'D'
        call putc
        mov al, 10
        call putc
        mov al, 0
        out 0xF4, al                    ; QEMU isa-debug-exit
        cli
        hlt
image_end:
"""


def build(seed, count, workdir):
    rng = random.Random(seed)
    g = Gen(rng)
    out = [HARNESS]
    out.append("        db " + ",".join(str(rng.randrange(256)) for _ in range(256)))
    out.append("main:")
    masks = []
    descs = []
    for i in range(count):
        lines, mask, regs = g.test()
        values = {
            "ax": g.w(), "bx": rng.randrange(0x40), "cx": g.w(), "dx": g.w(),
            "si": rng.randrange(0x40), "di": rng.randrange(0x40), "bp": rng.randrange(0x40),
        }
        values.update(regs)
        flags = rng.randrange(0x10000) & (CF | PF | AF | ZF | SF | OF | DF)
        out.append(f"; test {i}: {' / '.join(lines)}")
        out.append("        mov ax, 0x2000\n        mov ds, ax\n        mov es, ax\n        mov ss, ax\n        mov sp, 0xF000")
        out.append(f"        mov ax, {flags}\n        push ax\n        popf")
        for reg, v in values.items():
            out.append(f"        mov {reg}, {v & 0xFFFF}")
        for ln in lines:
            ln = ln.replace("%%t", f"t{i}").replace("%%e", f"e{i}")
            out.append("        " + ln if not ln.endswith(":") and ":" not in ln.split()[0] else ln)
        out.append("        call dump")
        masks.append(mask)
        descs.append(" / ".join(l.replace("%%t", "T").replace("%%e", "E") for l in lines))
    out.append(FOOTER)
    asm = os.path.join(workdir, f"cputest{seed}.asm")
    img = os.path.join(workdir, f"cputest{seed}.img")
    open(asm, "w").write("\n".join(out) + "\n")
    res = subprocess.run(["nasm", "-f", "bin", "-o", img, asm], capture_output=True, text=True)
    if res.returncode:
        print(res.stderr)
        sys.exit(2)
    data = open(img, "rb").read()
    if len(data) > 0x10000 + 512:
        print("too many tests for one segment")
        sys.exit(2)
    open(img, "ab").write(bytes(512 + 0x10000 - len(data) + 512 * 8))
    return img, masks, descs


def run_qemu(qemu, img):
    with tempfile.NamedTemporaryFile(suffix=".txt", delete=False) as f:
        path = f.name
    subprocess.run(["timeout", "60", qemu, "-drive", f"file={img},format=raw,if=ide", "-display", "none",
                    "-serial", f"file:{path}", "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04",
                    "-no-reboot", "-monitor", "none"], capture_output=True)
    text = open(path).read()
    os.unlink(path)
    return text.splitlines()


def run_emu(emu, img):
    r = subprocess.run([emu, "--boot", img, "--max", "50000000"], capture_output=True, text=True, timeout=120)
    return r.stdout.splitlines()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("emu")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--count", type=int, default=400)
    ap.add_argument("--runs", type=int, default=1)
    ap.add_argument("--qemu", default="qemu-system-i386")
    a = ap.parse_args()
    total_fail = 0
    with tempfile.TemporaryDirectory() as d:
        for run in range(a.runs):
            seed = a.seed + run
            img, masks, descs = build(seed, a.count, d)
            q = run_qemu(a.qemu, img)
            e = run_emu(a.emu, img)
            if not q or q[-1] != "END":
                print(f"seed {seed}: QEMU did not finish ({len(q)} lines)")
                total_fail += 1
                continue
            if not e or e[-1] != "END":
                print(f"seed {seed}: emu86 did not finish ({len(e)} lines); last: {e[-1:] if e else ''}")
            fails = 0
            for i, (ql, el) in enumerate(zip(q[:-1], e)):
                qv, ev = ql.split(), el.split()
                mask = masks[i]
                same = qv[:8] == ev[:8] and qv[9] == ev[9] and \
                    (int(qv[8], 16) & mask) == (int(ev[8], 16) & mask)
                if not same:
                    fails += 1
                    if fails <= 15:
                        print(f"seed {seed} test {i}: {descs[i]}  (flag mask {mask:04X})")
                        print("   qemu : " + ql)
                        print("   emu86: " + el)
                    if fails == 1 and qv[9] != ev[9]:
                        print("   (memory checksum differs; later tests may cascade)")
            if len(e) < len(q):
                fails += 1
            print(f"seed {seed}: {a.count} tests, {fails} mismatches")
            total_fail += fails
    sys.exit(1 if total_fail else 0)


main()
