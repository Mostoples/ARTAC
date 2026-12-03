"""Buat font anti-alias (Nunito, bulat & lembut) -> AAFonts.h   :  python3 gen_fonts.py"""
from PIL import Image, ImageDraw, ImageFont
FONTS = [  # nama, berat, ukuran px, karakter
    ("AA_T76", 800, 76, "0123456789:"),
    ("AA_N36", 800, 36, "0123456789:-"),
    ("AA_16",  700, 16, None),
    ("AA_20",  800, 20, None),
    ("AA_26",  800, 26, None),
    ("AA_32",  900, 32, None),
]
ASCII = "".join(chr(c) for c in range(32, 127))
out = ["#pragma once", "// font anti-alias Nunito, dihasilkan gen_fonts.py",
       "struct AAGlyph { uint32_t off; uint8_t w, h; int8_t xo, yo, adv; };",
       "struct AAFont { uint8_t first, last, asc, desc; const AAGlyph* g; const uint8_t* bm; };"]
for name, wt, px, chars in FONTS:
    chars = chars or ASCII
    f = ImageFont.truetype("Nunito.ttf", px); f.set_variation_by_axes([wt])
    first, last = ord(min(chars)), ord(max(chars))
    data = bytearray(); gl = []; asc = desc = 0
    for c in range(first, last + 1):
        ch = chr(c)
        if ch not in chars:
            gl.append((0, 0, 0, 0, 0, int(round(f.getlength(" "))))); continue
        adv = int(round(f.getlength(ch)))
        L, T, R, B = f.getbbox(ch, anchor="ls")
        w, h = R - L, B - T
        if w <= 0 or h <= 0: gl.append((0, 0, 0, 0, 0, adv)); continue
        im = Image.new("L", (w, h), 0); ImageDraw.Draw(im).text((-L, -T), ch, font=f, fill=255, anchor="ls")
        gl.append((len(data), w, h, L, T, adv)); data += im.tobytes()
        asc = max(asc, -T); desc = max(desc, B)
    out.append("const uint8_t %s_bm[] PROGMEM = {" % name)
    for i in range(0, len(data), 24): out.append(" " + ",".join("%d" % b for b in data[i:i + 24]) + ",")
    out.append("};")
    out.append("const AAGlyph %s_g[] PROGMEM = {" % name)
    for g in gl: out.append(" {%d,%d,%d,%d,%d,%d}," % g)
    out.append("};")
    out.append("const AAFont %s = {%d, %d, %d, %d, %s_g, %s_bm};" % (name, first, last, asc, max(desc, 1), name, name))
    print(name, len(data), "bytes asc", asc, "desc", desc)
open("AAFonts.h", "w").write("\n".join(out) + "\n")
