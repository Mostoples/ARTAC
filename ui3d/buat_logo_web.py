"""Logo ARTA-C baru (huruf "A" biru) -> PNG transparan bersih + aset web.

  python buat_logo_web.py <gambar logo asli: biru di atas latar hitam>
    -> ARTA-C Logo.png                         (master transparan, dipakai buat_logo_lvgl.py / buat_splash_watch.py)
    -> public/img/logo-mark.png                (512x512 transparan)
    -> public/img/icon-192.png, icon-512.png, apple-touch-icon.png   (latar putih)
    -> public/img/logo.png                     (logo + tulisan ARTA-C)
Tanpa argumen: pakai ulang 'ARTA-C Logo.png' yang sudah ada.
"""
import pathlib
import sys

import numpy as np
from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
IMG = ROOT / "public" / "img"
MASTER = ROOT / "ARTA-C Logo.png"
OLD = ROOT / "Connected Lung Shield Logo.png"   # sumber huruf "ARTA-C"
BRAND = (0, 102, 255)


def master_from(src):
    a = np.asarray(Image.open(src).convert("RGB")).astype(float)
    alpha = np.clip((a[..., 2] - 25) / (225 - 25), 0, 1)       # kanal biru = tinta logo
    rgba = np.zeros(a.shape[:2] + (4,), np.uint8)
    rgba[..., :3] = BRAND
    rgba[..., 3] = (alpha * 255).astype(np.uint8)
    im = Image.fromarray(rgba, "RGBA")
    bb = im.getchannel("A").point(lambda v: 255 if v > 8 else 0).getbbox()
    pad = 16
    return im.crop((bb[0] - pad, bb[1] - pad, bb[2] + pad, bb[3] + pad))


def fit(im, side, frac, bg=None):
    """logo di tengah kanvas persegi, sisi terpanjang = frac * side"""
    k = side * frac / max(im.size)
    m = im.resize((round(im.width * k), round(im.height * k)), Image.LANCZOS)
    c = Image.new("RGBA", (side, side), bg + (255,) if bg else (0, 0, 0, 0))
    c.alpha_composite(m, ((side - m.width) // 2, (side - m.height) // 2))
    return c


def wordmark():
    """huruf ARTA-C dari logo lama, diwarnai biru merek"""
    a = np.asarray(Image.open(OLD).convert("RGB")).astype(float)
    m = a.min(2)
    alpha = np.clip((250 - m) / (250 - 90), 0, 1)
    alpha[:880] = 0                                              # hanya baris huruf
    rgba = np.zeros(a.shape[:2] + (4,), np.uint8)
    rgba[..., :3] = BRAND
    rgba[..., 3] = (alpha * 255).astype(np.uint8)
    im = Image.fromarray(rgba, "RGBA")
    return im.crop(im.getchannel("A").point(lambda v: 255 if v > 20 else 0).getbbox())


def main():
    if len(sys.argv) > 1:
        master_from(sys.argv[1]).save(MASTER)
    mk = Image.open(MASTER).convert("RGBA")
    fit(mk, 512, 0.94).save(IMG / "logo-mark.png")
    fit(mk, 512, 0.78, (255, 255, 255)).convert("RGB").save(IMG / "icon-512.png")
    fit(mk, 192, 0.80, (255, 255, 255)).convert("RGB").save(IMG / "icon-192.png")
    fit(mk, 180, 0.72, (255, 255, 255)).convert("RGB").save(IMG / "apple-touch-icon.png")
    wm = wordmark()
    W = wm.width
    k = W * 0.62 / mk.width
    m2 = mk.resize((round(mk.width * k), round(mk.height * k)), Image.LANCZOS)
    gap = round(wm.height * 0.9)
    out = Image.new("RGBA", (W + 40, m2.height + gap + wm.height + 40), (0, 0, 0, 0))
    out.alpha_composite(m2, ((out.width - m2.width) // 2, 20))
    out.alpha_composite(wm, (20, 20 + m2.height + gap))
    out.save(IMG / "logo.png")
    print("master", mk.size, "-> logo.png", out.size)


if __name__ == "__main__":
    main()
