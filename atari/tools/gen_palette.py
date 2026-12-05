#!/usr/bin/env python3
"""Make atari/palette.inc: the 256-color Atari NTSC palette as VGA DAC
values (6 bits per component), from a YIQ model of the GTIA colors.

Hue 0 is gray. Hues 1-15 go around the color wheel in 24-degree steps,
from gold (hue 1) through red, purple, blue, cyan and green to orange.
Usage: python3 gen_palette.py [palette.png]
"""
import math, sys

def palette():
    out = []
    for color in range(256):
        hue, lum = color >> 4, color & 15
        y = 0.06 + 0.94 * lum / 15.0
        if hue == 0:
            i = q = 0.0
        else:
            ang = math.radians(-15.0 + (hue - 1) * 24.0)
            sat = 0.22
            i, q = sat * math.cos(ang), sat * math.sin(ang)
        r = y + 0.956 * i + 0.621 * q
        g = y - 0.272 * i - 0.647 * q
        b = y - 1.106 * i + 1.703 * q
        out.append(tuple(max(0, min(255, int(round(c * 255)))) for c in (r, g, b)))
    return out

def main():
    pal = palette()
    with open('palette.inc', 'w', newline='\n') as f:
        f.write('; palette.inc - Atari NTSC palette as VGA DAC values (0-63).\n')
        f.write('; Made by tools/gen_palette.py. Index = Atari color byte.\n')
        f.write('atari_palette:\n')
        for n, (r, g, b) in enumerate(pal):
            f.write('    db %2d, %2d, %2d    ; $%02X\n' % (r >> 2, g >> 2, b >> 2, n))
    if len(sys.argv) > 1:
        import zlib, struct
        w, h = 16 * 24, 16 * 16
        rows = []
        for yy in range(h):
            row = bytearray([0])
            for xx in range(w):
                row += bytes(pal[(yy // 16) * 16 + xx // 24])
            rows.append(bytes(row))
        raw = b''.join(rows)
        def chunk(t, d):
            c = struct.pack('>I', len(d)) + t + d
            return c + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
        png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
        png += chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b'')
        open(sys.argv[1], 'wb').write(png)

if __name__ == '__main__':
    main()
