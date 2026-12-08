#!/usr/bin/env python3
"""Alpha-gamma remap for lv_font_conv output (C3, external review
2026-12-08, adopted by the owner).

WHY: lv_font_conv quantizes coverage linearly. At bpp 4 a stem
whose true coverage is ~15% lands in bucket 2/15 ~= 13% and the
stroke renders thinner than drawn. Remapping the alpha channel
with a^0.85 lifts the low buckets (bucket 2 -> ~4.5/15 at bpp 4;
the same curve at bpp 8) and restores the drawn stroke weight
without touching glyph geometry. Applied ONLY to the text fonts
(see build_fonts.sh); the big display-numeral fonts keep linear
alpha — their strokes are many pixels wide, quantization is not
their problem.

USAGE (from panel-fw/):
    python3 tools/fonts/font_gamma.py src/fonts/font_body.c 4
The second argument is the font's bpp (4 or 8). The script
rewrites the file in place and is NOT idempotent by design:
build_fonts.sh always regenerates from the TTF first, then
applies this step exactly once.
"""
import re
import sys

GAMMA = 0.85


def remap(v, bpp):
    if bpp == 8:
        return round(255 * (v / 255) ** GAMMA)
    hi, lo = v >> 4, v & 0xF  # bpp 4 packs two pixels per byte
    f = lambda n: round(15 * (n / 15) ** GAMMA)
    return (f(hi) << 4) | f(lo)


def main():
    path, bpp = sys.argv[1], int(sys.argv[2])
    src = open(path).read()
    start = src.index('glyph_bitmap[] = {')
    end = src.index('};', start)
    block = src[start:end]
    vals = [int(x, 16) for x in re.findall(r'0x[0-9a-fA-F]+', block)]
    out_vals = [remap(v, bpp) for v in vals]
    it = iter(out_vals)
    new_block = re.sub(r'0x[0-9a-fA-F]+',
                       lambda m: '0x%02x' % next(it), block)
    assert len(out_vals) == len(vals), "byte count changed"
    open(path, 'w').write(src[:start] + new_block + src[end:])
    print(f"{path}: {len(vals)} bytes remapped, gamma {GAMMA}")


if __name__ == '__main__':
    main()
