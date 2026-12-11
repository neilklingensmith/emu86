#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Neil Klingensmith
"""End-to-end tests: run the example programs headless and check the screen."""
import subprocess, sys, os

emu, examples = sys.argv[1], sys.argv[2]
here = os.path.dirname(os.path.abspath(__file__))

CASES = [
    # file, extra args, input, expected substrings
    ("hello.asm", [], "", ["Hello, World!"]),
    ("bootsector.asm", [], "", ["Hello from the boot sector!"]),
    ("input.asm", [], "Grace\\n", ["What is your name? Grace", "Hello, Grace!"]),
    ("keys.asm", [], "aZ\\n\\e", ["scan=1E  ascii=61  'a'", "scan=2C  ascii=5A  'Z'", "scan=01  ascii=1B"]),
    ("timer_irq.asm", [], "", ["36 ticks counted."]),
    ("colors.asm", [], "", ["Text attributes"]),
    ("graphics.asm", ["--max", "3000000"], "", ["[graphics mode 13h]"]),
    ("twostage.asm", ["--max", "3000000"], "", ["Stage 2: running at 0000:7E00", "Booted from drive 80h"]),
    ("ata_pio.asm", [], "", ["This text was read from LBA 1 with ATA PIO."]),
    ("procedures.asm", [], "", ["1234 + 4321 = 5555", "factorial(7) = 5040"]),
    ("clock.asm", [], "", ["The time is "]),
    (os.path.join(here, "dos_misc.asm"), [], "x", ["version 5.0", "key x", "vector ok", "done"]),
    (os.path.join(here, "cpu186.asm"), ["--cpu", "8086"], "", []),  # expected to stop (see below)
]

fails = 0
for name, extra, inp, expect in CASES:
    path = name if os.path.isabs(name) else os.path.join(examples, name)
    args = [emu, "--screen", *extra]
    if inp:
        args += ["--input", inp]
    r = subprocess.run(args + [path], capture_output=True, text=True, timeout=120)
    out = r.stdout
    ok = all(e in out for e in expect)
    if name.endswith("cpu186.asm"):
        ok = r.returncode == 4 and "80186 instruction" in r.stderr
    if not ok:
        fails += 1
        print(f"FAIL {os.path.basename(name)} (rc={r.returncode})\n--- stdout\n{out}--- stderr\n{r.stderr}")
    else:
        print(f"ok   {os.path.basename(name)}")
sys.exit(1 if fails else 0)
