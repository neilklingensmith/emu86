#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Neil Klingensmith
"""Embed the BIOS ROM (and its source/listing/map for source-level debugging)
into a C++ file.  Usage: bin2c.py out.cpp bios.bin bios.asm bios.lst bios.map"""
import sys

def cstr(data):
    # emit as a byte array to avoid string literal length limits
    return ",".join(str(b) for b in data)

out, rom, src, lst, mp = sys.argv[1:6]
with open(out, "w") as f:
    f.write('#include "machine.h"\n#include "biosdata.h"\nnamespace emu86 {\n')
    for name, path, text in (("kRom", rom, False), ("kSrc", src, True), ("kLst", lst, True), ("kMap", mp, True)):
        data = open(path, "rb").read()
        f.write(f"static const unsigned char {name}[] = {{{cstr(data) or '0'}}};\n")
        f.write(f"static const unsigned long {name}Len = {len(data)};\n")
    f.write("""
const std::vector<uint8_t> &builtinBios()
{
    static const std::vector<uint8_t> rom(kRom, kRom + kRomLen);
    return rom;
}
std::string builtinBiosSource() { return std::string(reinterpret_cast<const char *>(kSrc), kSrcLen); }
std::string builtinBiosListing() { return std::string(reinterpret_cast<const char *>(kLst), kLstLen); }
std::string builtinBiosMap() { return std::string(reinterpret_cast<const char *>(kMap), kMapLen); }
}  // namespace emu86
""")
