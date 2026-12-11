# emu86 — an 8086/80186 PC emulator, debugger and IDE for teaching

emu86 is a teaching tool in the spirit of emu8086, for Linux. It has three programs:

| Program     | What it is |
|-------------|------------|
| `emu86-ide` | Editor for NASM-syntax assembly: syntax highlighting, templates, examples, assemble (Ctrl+B) with clickable errors, **F5 = assemble and run in the emulator**. |
| `emu86`     | The emulator/debugger (a separate program). Source-level stepping, breakpoints, registers, flags, memory, stack, variables, disassembly, devices, I/O-port log, VGA screen, serial console. |
| `emu86-run` | Command-line runner (no GUI) for scripted testing and autograding. |

## Building

Requirements: a C++20 compiler, CMake ≥ 3.16, NASM, Qt 6 (Widgets, Network) and Python 3.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build          # disassembler vs ndisasm, examples, CPU vs QEMU (needs qemu-system-i386)
sudo cmake --install build      # optional
```

Without Qt, only the core library and `emu86-run` are built.

## Using it

1. Start `emu86-ide`, pick *File → New .COM Program* (or *New Boot Sector*, or an example).
2. Press **F5**. The IDE saves, assembles with NASM, and loads the program into the emulator
   (starting it if needed; a running emulator is reused).
3. The emulator stops at the first instruction of the program.

Debugger keys: **F5** run · **F6** pause · **F7** step into · **F8** step over · **Shift+F8** step out ·
**Alt+F7** one instruction · **Shift+F7** step back · **F4** run to cursor · **F9** / click margin: breakpoint ·
**Ctrl+R** reset. The speed box animates execution (1–5000 instructions/s), runs in real time
(1 MIPS, so the 18.2 Hz timer behaves like a PC), or as fast as possible. Registers, flags and memory
(double-click a byte) can be edited while paused. Click the screen to type into the program.

You can also open files directly: `emu86 prog.asm`, `emu86 prog.com`, `emu86 disk.img`.

### Program types

* **.COM program** (`org 100h`): loaded at 0700:0100, CS=DS=ES=SS=0700h, SP=FFFEh. A small built-in
  DOS supports INT 20h and INT 21h functions 00, 01, 02, 06–0C, 0E, 19, 1A, 25, 2A, 2C, 30, 35, 4C, 4D.
* **Boot sector / disk image** (`org 7C00h`, ends with `dw 0AA55h`): the assembled file becomes the hard
  disk. The BIOS loads sector 0 to 0000:7C00 and jumps to it with DL=80h; more sectors can be read with
  INT 13h (CHS or LBA extensions) or directly through the ATA ports. This is the mode for OS work.

The type is detected automatically (`org 7C00h` or an AA55 signature ⇒ boot sector) and can be forced in the IDE.

### CPU model

The default is the **80186**, because common teaching code uses `push imm`, `shl reg, imm`, `pusha`,
`enter/leave`. Select **8086** for strict mode: 186 instructions stop the program with an explanation.

## The machine

* 1 MB RAM (+ HMA with A20), 640 KB conventional.
* BIOS written from scratch in NASM (`bios/bios.asm`) — students can step into it; its source is shown in
  the *bios.asm* tab. Services: INT 10h (text modes, mode 13h, cursor, scroll, teletype, palette, write
  string), 11h, 12h, 13h (hard disk), 14h, 15h (86h wait), 16h, 18h, 19h, 1Ah (ticks, RTC).
* Devices: dual 8259 PIC, 8253 PIT, 8042 keyboard controller (scan code set 1, A20, reset), CMOS RTC,
  16550 COM1, VGA (80×25 / 40×25 text, 320×200×256, CRTC cursor registers, DAC), ATA hard disk (PIO,
  CHS and LBA28), port 92h.
* Extra ports: `E9h` debug console (write a character), `80h` POST code, `511h` exit the emulator
  with code AL, `510h`/`512h` used internally by the BIOS.

## emu86-run

```sh
emu86-run --screen examples/hello.asm           # print the text screen when the program ends
emu86-run --input 'Neil\n' --screen examples/input.asm
emu86-run --boot --max 2000000 --screen --regs mbr.asm
emu86-run --cpu 8086 --trace prog.com
```

Serial (COM1) and port E9h output always go to stdout. Exit status: the program's exit code; 4 = unsupported instruction; 5 = instruction limit reached.

## Correctness testing

* `tests/cpu/cputest.py` generates random instructions, runs them on emu86 and on QEMU, and compares
  registers, flags (undefined flags masked) and memory. 15,200 tests across 40 seeds pass.
* `tests/disasm/compare_ndisasm.py` compares the disassembler with `ndisasm` on random byte streams.

## Limitations

* No floppy drive; only one hard disk. Disk writes are kept in memory, not saved to the image.
* *Step back* restores registers and memory but not device state (timer, PIC, screen registers…).
* No 32-bit / protected mode yet (planned: 80386).

## License

emu86 is released under the [MIT License](LICENSE). Copyright (c) 2026 Neil Klingensmith.
You may use, copy, modify and redistribute it, including in other courses and projects,
as long as the copyright and license notice are kept.

The screen and BIOS fonts (`data/font8x16.bin`, `data/font8x8.bin`) are generated from
[unscii](http://viznut.fi/unscii/) by Viznut (`unscii-16` and `unscii-8`), which is in the
public domain. To regenerate them:

```sh
python3 tools/mkfont.py unscii-16.hex 16 data/font8x16.bin
python3 tools/mkfont.py unscii-8.hex 8 data/font8x8.bin
```
