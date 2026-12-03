"""Pecah logo ARTA-C (Connected Lung Shield Logo.png) jadi lapisan-lapisan untuk animasi splash LVGL.

  python buat_logo_lvgl.py   ->  firmware/ARTA-C_CYD_UI/logo_img.c / logo_img.h
Komponen terhubung diurutkan dari gambar sumber (1344x1170); tiap lapisan diberi warna terang untuk latar gelap.
"""
import pathlib

import numpy as np
from PIL import Image
from scipy import ndimage as ndi

from buat_aset_lvgl import emit

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
OUT = ROOT / "firmware" / "ARTA-C_CYD_UI"
SRC = ROOT / "Connected Lung Shield Logo.png"

S = 0.145            # skala sumber -> piksel layar (logo penuh ~150 px tinggi)
CX, TOP = 160, 8     # tengah horizontal logo di layar, dan y atas
SRC_CX, SRC_TOP = 669.5, 22

INK, BLUE, SKY = (243, 247, 255), (95, 162, 255), (143, 193, 255)
# nama: [(id komponen, warna)]  (id = urutan label scipy pada gambar sumber)
LAYERS = {
    "arc2": [(1, SKY)], "arc1": [(2, SKY)], "dot": [(3, INK)],
    "shield": [(4, INK)],
    "lungs": [(5, BLUE)] + [(i, INK) for i in (6, 7, 9, 10, 11, 12)],
    "pill_t": [(8, INK)], "pill_b": [(13, BLUE)],
    "ch_a1": [(14, INK)], "ch_r": [(15, INK)], "ch_t": [(16, INK)],
    "ch_a2": [(17, INK)], "ch_d": [(19, BLUE)], "ch_c": [(18, BLUE)],
}


def main():
    a = np.asarray(Image.open(SRC).convert("RGB")).astype(float)
    m = a.min(2)
    alpha = np.clip((250 - m) / (250 - 90), 0, 1)
    lab, _ = ndi.label(m < 150)
    c_lines, h_lines, total = ["/* Dibuat otomatis oleh ui3d/buat_logo_lvgl.py - jangan diedit manual */\n#include \"lvgl.h\"\n\n"], \
        ["#pragma once\n#include \"lvgl.h\"\n"], 0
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
        x, y = round(CX + (bb[0] - SRC_CX) * S), round(TOP + (bb[1] - SRC_TOP) * S)
        cname = "lg_" + name
        c, sz = emit(cname, im, True)
        c_lines.append(c); total += sz
        h_lines.append(f"extern const lv_img_dsc_t {cname};\n#define {cname.upper()}_X {x}\n#define {cname.upper()}_Y {y}\n")
        print(f"{cname:10s} {w:3d}x{h:3d} @({x},{y})")
    (OUT / "logo_img.c").write_text("".join(c_lines), encoding="utf-8")
    (OUT / "logo_img.h").write_text("".join(h_lines), encoding="utf-8")
    print(f"{total / 1024:.0f} KB data")


if __name__ == "__main__":
    main()
