#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Neil Klingensmith
"""Extract a 256-glyph CP437-ordered bitmap font from a Unicode bitmap font.

Usage: mkfont.py <font>[,<fallback>...] <height> <out.bin>
Fonts may be PSF2 console fonts (.psfu[.gz]) or GNU Unifont-style .hex files
(as distributed by unscii: unscii-8.hex, unscii-16.hex).
Writes 256*height bytes (one byte per glyph row, MSB = leftmost pixel)."""
import gzip, struct, sys

CP437_LOW = "\u0000☺☻♥♦♣♠•◘○◙♂♀♪♫☼►◄↕‼¶§▬↨↑↓→←∟↔▲▼"

def cp437_unicode(code):
    if code < 32:
        return CP437_LOW[code]
    if code == 0x7F:
        return "⌂"
    return bytes([code]).decode("cp437")

def load_psf2(path):
    data = open(path, "rb").read()
    if data[:2] == b"\x1f\x8b":
        data = gzip.decompress(data)
    magic, ver, hdrsize, flags, length, charsize, height, width = struct.unpack("<8I", data[:32])
    assert magic == 0x864AB572, "not a PSF2 font"
    glyphs = [data[hdrsize + i * charsize: hdrsize + (i + 1) * charsize] for i in range(length)]
    umap = {}
    if flags & 1:
        pos = hdrsize + length * charsize
        tab = data[pos:]
        idx = 0
        i = 0
        while idx < length and i < len(tab):
            # each entry: utf8 strings, 0xFE starts sequences, 0xFF terminates
            end = tab.index(b"\xff", i)
            entry = tab[i:end]
            single = entry.split(b"\xfe")[0]
            for ch in single.decode("utf-8", "replace"):
                umap.setdefault(ch, idx)
            idx += 1
            i = end + 1
    return glyphs, umap, height, width

def load_hex(path, height):
    """GNU .hex format: one line per glyph, "CODEPOINT:HEXBITMAP"."""
    glyphs, umap = [], {}
    for line in open(path, encoding="ascii"):
        line = line.strip()
        if not line or ":" not in line:
            continue
        cp, bits = line.split(":", 1)
        data = bytes.fromhex(bits)
        if len(data) != height:
            continue   # double-width (or odd) glyph
        umap.setdefault(chr(int(cp, 16)), len(glyphs))
        glyphs.append(data)
    return glyphs, umap, height, 8

def load_font(path, height):
    return load_hex(path, height) if path.endswith(".hex") else load_psf2(path)

# Substitutes for CP437 glyphs a font may lack: other code points to try, or
# "mirror:X" = character X flipped left to right.
ALTERNATES = {
    "\u263c": ["\u2600", "\u2735", "*"],   # sun
    "\u2302": ["\u25b3", "\u2206"],        # house
    "\u2310": ["mirror:\u00ac"],            # reversed not
    "\u2219": ["\u00b7", "\u22c5"],        # bullet operator
}

def mirror(rows):
    return bytes(int(f"{r:08b}"[::-1], 2) for r in rows)

def find_glyph(fonts, u, height):
    for cand in [u] + ALTERNATES.get(u, []):
        src = cand[7:] if cand.startswith("mirror:") else cand
        for glyphs, umap in fonts:
            g = umap.get(src)
            if g is not None:
                rows = glyphs[g][:height]
                return mirror(rows) if cand.startswith("mirror:") else rows
    return None

def main():
    paths, height, out = sys.argv[1].split(","), int(sys.argv[2]), sys.argv[3]
    fonts = []
    for path in paths:
        glyphs, umap, h, w = load_font(path, height)
        assert h == height and w == 8, f"{path} is {w}x{h}"
        fonts.append((glyphs, umap))
    res = bytearray()
    missing = []
    for code in range(256):
        u = cp437_unicode(code)
        if code == 0:
            res += bytes(height)
            continue
        rows = find_glyph(fonts, u, height)
        if rows is None:
            missing.append(hex(code))
            rows = bytes(height)
        res += rows
    open(out, "wb").write(res)
    if missing:
        print("missing glyphs:", " ".join(missing), file=sys.stderr)

main()
