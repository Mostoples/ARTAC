"""Aset splash Smartwatch (ST7789 240x280), meniru splash Layar CYD (ui.cpp build_boot):
logo ARTA-C dirakit per lapisan di atas latar gradien biru, lalu subjudul, bilah progres, dan teks koneksi.

  python buat_splash_watch.py   ->  firmware/Smartwatch/splash_logo.h   (+ pratinjau _splash_watch.png)

Lapisan logo diambil dengan cara yang sama seperti buat_logo_lvgl.py (komponen terhubung dari
'Connected Lung Shield Logo.png'); tata letak = tata letak CYD (320x240) diskalakan K lalu digeser.
Format: RGB565 native (uint16) + alpha 8-bit terpisah, siap dicampur ke framebuffer Arduino_Canvas.
"""
import pathlib

import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy import ndimage as ndi

from buat_aset_lvgl import BGS, radial
from buat_logo_lvgl import LAYERS, SRC, SRC_CX, SRC_TOP

HERE = pathlib.Path(__file__).resolve().parent
OUT = HERE.parent / "firmware" / "Smartwatch" / "splash_logo.h"
W, H = 240, 280
K = 1.1                       # skala tata letak CYD -> jam
S = 0.145 * K                 # skala gambar sumber -> piksel jam
CX = 120                      # tengah horizontal logo
OFF_Y = 22                    # y_jam = OFF_Y + y_cyd * K
TOP = OFF_Y + 8 * K
INK2, MUT = (191, 211, 255), (134, 162, 214)
FONT = HERE / "font" / "pj600.ttf"
TEXTS = {  # nama: (teks, ukuran px, warna, y_atas versi CYD)
    "sub": ("Pendamping minum obat TB", 13, INK2, 168),
    "conn": ("Menghubungkan ke cloud ARTA-C...", 11, MUT, 206),
}
BAR = (round(CX - 70 * K), round(OFF_Y + 194 * K), round(140 * K), 6)   # x, y, w, h


def c565(r, g, b):
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def arr16(name, im):
    a = np.asarray(im.convert("RGB")).astype(np.uint32)
    v = ((a[..., 0] >> 3) << 11) | ((a[..., 1] >> 2) << 5) | (a[..., 2] >> 3)
    vals = v.flatten()
    rows = ",\n".join("  " + ",".join(f"0x{x:04X}" for x in vals[i:i + 16]) for i in range(0, len(vals), 16))
    return f"static const uint16_t {name}[] = {{\n{rows}\n}};\n"


def arr8(name, a):
    vals = a.flatten()
    rows = ",\n".join("  " + ",".join(f"{x}" for x in vals[i:i + 24]) for i in range(0, len(vals), 24))
    return f"static const uint8_t {name}[] = {{\n{rows}\n}};\n"


def logo_layers():
    a = np.asarray(Image.open(SRC).convert("RGB")).astype(float)
    m = a.min(2)
    alpha = np.clip((250 - m) / (250 - 90), 0, 1)
    lab, _ = ndi.label(m < 150)
    out = {}
    for name, parts in LAYERS.items():
        rgba = np.zeros(a.shape[:2] + (4,), np.uint8)
        for cid, col in parts:
            reg = ndi.binary_dilation(lab == cid, iterations=3)
            rgba[reg, :3] = col
            rgba[reg, 3] = (alpha[reg] * 255).astype(np.uint8)
        im = Image.fromarray(rgba, "RGBA")
        bb = im.getchannel("A").point(lambda v: 255 if v > 20 else 0).getbbox()
        im = im.crop(bb)
        w, h = max(1, round(im.width * S)), max(1, round(im.height * S))
        im = im.resize((w, h), Image.LANCZOS)
        out[name] = (im, round(CX + (bb[0] - SRC_CX) * S), round(TOP + (bb[1] - SRC_TOP) * S))
    return out


def text_layer(txt, size, col, y_cyd):
    f = ImageFont.truetype(str(FONT), size)
    l, t, r, b = f.getbbox(txt)
    im = Image.new("RGBA", (r - l + 2, b - t + 2), col + (0,))
    d = ImageDraw.Draw(im)
    d.text((1 - l, 1 - t), txt, font=f, fill=col + (255,))
    return im, round(CX - im.width / 2), round(OFF_Y + y_cyd * K)


def main():
    bg = radial(W, H, BGS["bg_blue"])
    layers = logo_layers()
    for k, (txt, sz, col, y) in TEXTS.items():
        layers[k] = text_layer(txt, sz, col, y)
    order = ["shield", "lungs", "pill_t", "pill_b", "dot", "arc1", "arc2",
             "ch_a1", "ch_r", "ch_t", "ch_a2", "ch_d", "ch_c", "sub", "conn"]

    src = ["/* Dibuat otomatis oleh ui3d/buat_splash_watch.py - jangan diedit manual */\n#pragma once\n#include <stdint.h>\n\n",
           f"#define SPL_W {W}\n#define SPL_H {H}\n",
           f"#define SPL_BAR_X {BAR[0]}\n#define SPL_BAR_Y {BAR[1]}\n#define SPL_BAR_W {BAR[2]}\n#define SPL_BAR_H {BAR[3]}\n\n",
           arr16("spl_bg", bg)]
    entries, total = [], W * H * 2
    prev = bg.convert("RGBA")
    for i, name in enumerate(order):
        im, x, y = layers[name]
        rgba = np.asarray(im.convert("RGBA"))
        src.append(arr16(f"spl_{name}_c", im))
        src.append(arr8(f"spl_{name}_a", rgba[..., 3]))
        entries.append(f"  {{{im.width}, {im.height}, {x}, {y}, spl_{name}_c, spl_{name}_a}},   // {i} {name}")
        total += im.width * im.height * 3
        prev.alpha_composite(im, (x, y))
        print(f"{name:7s} {im.width:3d}x{im.height:3d} @({x},{y})")
    src.append("struct SplLayer { uint16_t w, h; int16_t x, y; const uint16_t* c; const uint8_t* a; };\n")
    src.append("enum { " + ", ".join(f"SPL_{n.upper()}" for n in order) + ", SPL_N };\n")
    src.append("static const SplLayer SPL[SPL_N] = {\n" + "\n".join(entries) + "\n};\n")
    OUT.write_text("".join(src), encoding="utf-8")
    d = ImageDraw.Draw(prev)
    d.rounded_rectangle((BAR[0], BAR[1], BAR[0] + BAR[2], BAR[1] + BAR[3]), 3, fill=(60, 90, 160))
    d.rounded_rectangle((BAR[0], BAR[1], BAR[0] + BAR[2] * 2 // 3, BAR[1] + BAR[3]), 3, fill=(95, 162, 255))
    prev.save(HERE / "_splash_watch.png")
    print(f"{total / 1024:.0f} KB -> {OUT}")


if __name__ == "__main__":
    main()
