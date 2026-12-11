#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Neil Klingensmith
"""Cross-check the emu86 disassembler against ndisasm on random code.
Usage: compare_ndisasm.py <disasm_tool> [count]"""
import random, subprocess, sys, tempfile, os

tool = sys.argv[1]
count = int(sys.argv[2]) if len(sys.argv) > 2 else 20000
rng = random.Random(1234)

# Opcodes ndisasm decodes differently for reasons that are not bugs:
#  0F (386+ two-byte opcodes), 63-67 (286/386), D8-DF (we print 'esc'),
#  F1 (int1/icebp), 9B (ndisasm merges wait with FPU ops), D6 (salc), 0F
SKIP_FIRST = {0x0F, 0x63, 0x64, 0x65, 0x66, 0x67, 0xD8, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD, 0xDE, 0xDF,
              0xF1, 0x9B, 0xD6, 0xF0}
PREFIXES = {0x26, 0x2E, 0x36, 0x3E, 0xF2, 0xF3}

import re
def normalize(t):
    t = " ".join(t.strip().split())
    t = re.sub(r"\b(byte|word) ", "", t)            # size keywords (style only)
    t = re.sub(r"0xffffffffffff([0-9a-f]{4})", lambda m: "-0x%x" % (0x10000 - int(m.group(1), 16)), t)
    t = re.sub(r"0xffffffffffffff([0-9a-f]{2})", lambda m: "-0x%x" % (0x100 - int(m.group(1), 16)), t)
    t = re.sub(r"([ ,])\+0x", r"\g<1>0x", t)
    t = t.replace("jmp short ", "jmp ")
    for a, b in (("bnd ", "repne "), ("xacquire ", "repne "), ("xrelease ", "rep "), ("{pn} ", "cs "), ("{pt} ", "ds ")):
        if t.startswith(a): t = b + t[len(a):]
    t = t.replace("near ", "")
    for a, b in (("xrelease ", "rep "), ("xacquire ", "repne ")):
        t = t.replace(a, b)
    t = re.sub(r"^((es|cs|ss|ds) )+(?=(loop|jcxz))", "", t)   # unused segment prefix
    m = re.match(r"(.*xchg) (.*),(.*)$", t)           # operand order of xchg
    if m:
        a, b = sorted([m.group(2), m.group(3)])
        t = f"{m.group(1)} {a},{b}"
    return t

def is_8086_alias(b, i):
    """Opcode forms that are valid on the 8086 but rejected by ndisasm."""
    op = b[i]
    reg = (b[i + 1] >> 3) & 7 if i + 1 < len(b) else 0
    if op == 0x82: return True
    if op in (0xC6, 0xC7, 0x8F) and reg != 0: return True
    if op in (0x8C, 0x8E) and reg > 3: return True
    if op in (0xF6, 0xF7) and reg == 1: return True
    if op in (0xD0, 0xD1, 0xD2, 0xD3, 0xC0, 0xC1) and reg == 6: return True
    return False

samples = []
while len(samples) < count:
    b = bytes(rng.randrange(256) for _ in range(12))
    i = 0
    while i < len(b) and b[i] in PREFIXES:
        i += 1
    if i > 1 or i >= len(b) or b[i] in SKIP_FIRST or is_8086_alias(b, i):
        continue
    samples.append(b)

ours = subprocess.run([tool], input="\n".join(s.hex() for s in samples) + "\n",
                      capture_output=True, text=True).stdout.splitlines()
fails = 0
with tempfile.TemporaryDirectory() as d:
    path = os.path.join(d, "x.bin")
    for s, mine in zip(samples, ours):
        open(path, "wb").write(s)
        out = subprocess.run(["ndisasm", "-b", "16", path], capture_output=True, text=True).stdout.splitlines()
        parts = out[0].split(None, 2)
        hexbytes, text = parts[1], parts[2] if len(parts) > 2 else ""
        ref_len = len(hexbytes) // 2
        mlen, mtext = mine.split(" ", 1)
        if (text.startswith("db ") or text in ("es", "cs", "ss", "ds", "rep", "repne", "udw") or text.startswith("v")) and mtext.startswith("db "):
            continue
        # ndisasm prints a segment prefix alone on its own line when unused
        if int(mlen) != ref_len or normalize(mtext) != normalize(text):
            fails += 1
            if fails <= 40:
                print(f"{s.hex()[:16]}: ndisasm [{ref_len}] '{text}'   emu86 [{mlen}] '{mtext}'")
print(f"{len(samples)} samples, {fails} mismatches")
sys.exit(1 if fails else 0)
