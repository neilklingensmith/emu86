#!/usr/bin/env python3
"""Extract a 256-glyph CP437-ordered bitmap font from a Linux PSF2 console font.

Usage: mkfont.py <font.psfu[.gz]>[,<fallback.psfu>...] <height> <out.bin>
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

def main():
    paths, height, out = sys.argv[1].split(","), int(sys.argv[2]), sys.argv[3]
    fonts = []
    for path in paths:
        glyphs, umap, h, w = load_psf2(path)
        assert h == height and w == 8, f"{path} is {w}x{h}"
        fonts.append((glyphs, umap))
    res = bytearray()
    missing = []
    for code in range(256):
        u = cp437_unicode(code)
        if code == 0:
            res += bytes(height)
            continue
        for glyphs, umap in fonts:
            g = umap.get(u)
            if g is not None:
                res += glyphs[g][:height]
                break
        else:
            missing.append(hex(code))
            res += bytes(height)
    open(out, "wb").write(res)
    if missing:
        print("missing glyphs:", " ".join(missing), file=sys.stderr)

main()
