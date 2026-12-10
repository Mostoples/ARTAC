"""Logo ARTA-C jadi lapisan-lapisan untuk animasi splash LVGL.

  python buat_logo_lvgl.py   ->  firmware/ARTA-C_CYD_UI/logo_img.c / logo_img.h
Lapisan logo: 'arch' (kaki huruf A) dan 'inner' (bentuk di dalamnya), dari 'ARTA-C Logo.png'
(dibuat buat_logo_web.py). Huruf ARTA-C (ch_*) diambil dari 'Connected Lung Shield Logo.png'.
Tiap lapisan diberi warna terang untuk latar gelap.
"""
import pathlib

import numpy as np
from PIL import Image
from scipy import ndimage as ndi

from buat_aset_lvgl import emit

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
OUT = ROOT / "firmware" / "ARTA-C_CYD_UI"
MARK = ROOT / "ARTA-C Logo.png"
WORD = ROOT / "Connected Lung Shield Logo.png"

INK, BLUE = (243, 247, 255), (95, 162, 255)
MARK_LAYERS = {"arch": INK, "inner": INK}                 # komponen terbesar = arch, kedua = inner
# huruf: nama -> (id komponen scipy di gambar WORD, warna)
CH_LAYERS = {"ch_a1": (14, INK), "ch_r": (15, INK), "ch_t": (16, INK),
             "ch_a2": (17, INK), "ch_d": (19, BLUE), "ch_c": (18, BLUE)}
WORD_S, WORD_CX, WORD_TOP = 0.145, 669.5, 22               # skala/posisi huruf = splash lama (y huruf 134)

# tata letak CYD 320x240
CX = 160
MARK_TOP, MARK_H = 12, 112                                  # logo: y atas, tinggi px


def _crop_scale(rgba, s):
    im = Image.fromarray(rgba, "RGBA")
    bb = im.getchannel("A").point(lambda v: 255 if v > 20 else 0).getbbox()
    im = im.crop(bb)
    im = im.resize((max(1, round(im.width * s)), max(1, round(im.height * s))), Image.LANCZOS)
    return im, bb


def layers(k=1.0, cx=CX, off_y=0):
    """{nama: (RGBA, x, y)} ; k = skala tata letak (1 = CYD), y_layar = off_y + y_cyd * k"""
    out = {}
    # logo
    a = np.asarray(Image.open(MARK).convert("RGBA"))
    al = a[..., 3].astype(float) / 255
    lab, n = ndi.label(al > 0.5)
    ids = sorted(range(1, n + 1), key=lambda i: -(lab == i).sum())[:len(MARK_LAYERS)]
    full = Image.fromarray(a, "RGBA").getchannel("A").point(lambda v: 255 if v > 20 else 0).getbbox()
    s = MARK_H * k / (full[3] - full[1])
    mcx = (full[0] + full[2]) / 2
    for (name, col), cid in zip(MARK_LAYERS.items(), ids):
        reg = ndi.binary_dilation(lab == cid, iterations=3)
        rgba = np.zeros(a.shape[:2] + (4,), np.uint8)
        rgba[reg, :3] = col
        rgba[reg, 3] = (al[reg] * 255).astype(np.uint8)
        im, bb = _crop_scale(rgba, s)
        out[name] = (im, round(cx + (bb[0] - mcx) * s), round(off_y + MARK_TOP * k + (bb[1] - full[1]) * s))
    # huruf
    w = np.asarray(Image.open(WORD).convert("RGB")).astype(float)
    m = w.min(2)
    al = np.clip((250 - m) / (250 - 90), 0, 1)
    lab, _ = ndi.label(m < 150)
    s = WORD_S * k
    for name, (cid, col) in CH_LAYERS.items():
        reg = ndi.binary_dilation(lab == cid, iterations=3)
        rgba = np.zeros(w.shape[:2] + (4,), np.uint8)
        rgba[reg, :3] = col
        rgba[reg, 3] = (al[reg] * 255).astype(np.uint8)
        im, bb = _crop_scale(rgba, s)
        out[name] = (im, round(cx + (bb[0] - WORD_CX) * s), round(off_y + 8 * k + (bb[1] - WORD_TOP) * s))
    return out


def main():
    c_lines = ["/* Dibuat otomatis oleh ui3d/buat_logo_lvgl.py - jangan diedit manual */\n#include \"lvgl.h\"\n\n"]
    h_lines, total = ["#pragma once\n#include \"lvgl.h\"\n"], 0
    for name, (im, x, y) in layers().items():
        cname = "lg_" + name
        c, sz = emit(cname, im, True)
        c_lines.append(c); total += sz
        h_lines.append(f"extern const lv_img_dsc_t {cname};\n#define {cname.upper()}_X {x}\n#define {cname.upper()}_Y {y}\n")
        print(f"{cname:10s} {im.width:3d}x{im.height:3d} @({x},{y})")
    (OUT / "logo_img.c").write_text("".join(c_lines), encoding="utf-8")
    (OUT / "logo_img.h").write_text("".join(h_lines), encoding="utf-8")
    print(f"{total / 1024:.0f} KB data")


if __name__ == "__main__":
    main()
