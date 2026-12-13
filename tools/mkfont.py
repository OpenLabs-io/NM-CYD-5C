#!/usr/bin/env python3
"""Generate TFT_eSPI smooth-font (VLW) C arrays from a TTF.

usage: mkfont.py <ttf> <px> <c_name> > out.h
Glyphs: printable ASCII + a few symbols (degree, arrows, bullet, triangles).
"""
import struct, sys
from PIL import Image, ImageDraw, ImageFont

ttf, px, name = sys.argv[1], int(sys.argv[2]), sys.argv[3]
font = ImageFont.truetype(ttf, px)
chars = [chr(c) for c in range(0x20, 0x7F)] + ["°", "↑", "↓", "•", "▲", "▼", "·"]

glyphs = []
for ch in chars:
    try:
        x0, y0, x1, y1 = font.getbbox(ch, anchor="ls")
    except Exception:
        continue
    adv = int(round(font.getlength(ch)))
    w, h = max(0, x1 - x0), max(0, y1 - y0)
    if ch == " " or w == 0 or h == 0:
        glyphs.append((ord(ch), 0, 0, adv, 0, 0, b""))
        continue
    if w > 255 or h > 255:
        continue
    im = Image.new("L", (w, h), 0)
    ImageDraw.Draw(im).text((-x0, -y0), ch, font=font, fill=255, anchor="ls")
    glyphs.append((ord(ch), h, w, adv, -y0, x0, im.tobytes()))

asc = -font.getbbox("d", anchor="ls")[1]
desc = font.getbbox("p", anchor="ls")[3]
out = bytearray(struct.pack(">6i", len(glyphs), 11, px, 0, asc, desc))
for u, h, w, adv, dy, dx, _ in glyphs:
    out += struct.pack(">7i", u, h, w, adv, dy, dx, 0)
for g in glyphs:
    out += g[6]

print(f"// Generated from {ttf.split('/')[-1]} @ {px}px (SIL Open Font License)")
print(f"const uint8_t {name}[] PROGMEM = {{")
for i in range(0, len(out), 24):
    print("  " + ",".join(f"0x{b:02X}" for b in out[i:i + 24]) + ",")
print("};")
print(f"// {len(out)} bytes, {len(glyphs)} glyphs", file=sys.stderr)
