#!/usr/bin/env python3
# mkfont.py <DejaVuSans.ttf> > font.h : glyphs of two sizes, 4 bits per pixel
import sys
from PIL import Image, ImageDraw, ImageFont
CH = [chr(c) for c in range(32, 127)] + list("\u2190\u2191\u2192\u2193")   # 127..130: arrows
data = []
print("/* made by mkfont.py from DejaVu Sans (free licence, see fonts-dejavu-core) */")
print("struct glyph { unsigned short off; unsigned char w, adv; };")
for k, px in enumerate((28, 17)):
    f = ImageFont.truetype(sys.argv[1], px); h = px + px // 4; g = []
    for c in CH:
        b = f.getbbox(c, anchor="ls"); adv = round(f.getlength(c)); w = max(adv, b[2]) + 1
        im = Image.new("L", (w, h)); ImageDraw.Draw(im).text((0, px), c, 255, font=f, anchor="ls")
        p = [v >> 4 for v in im.tobytes()]; p += [0] * (len(p) % 2)
        g.append((len(data), w, adv)); data += [p[i] << 4 | p[i + 1] for i in range(0, len(p), 2)]
    print("static const struct glyph font%d[] = {%s};" % (k, ",".join("{%d,%d,%d}" % x for x in g)))
    print("#define FONT%d_H %d" % (k, h))
assert len(data) < 65536
print("static const unsigned char font_px[] = {%s};" % ",".join(map(str, data)))
