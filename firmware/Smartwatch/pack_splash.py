"""
Pak frame splash (PNG hasil splash_render.py) -> splash.bin  (RGB565, 240x280)
    python3 pack_splash.py <folder_frame> [splash.bin]
Flash ke partisi 'assets':  esptool write_flash 0x310000 splash.bin
Format: "ASPL"(u32) w(u32) h(u32) frames(u32) | frame0 | frame1 | ...  (uint16 little-endian, RGB565)
"""
import sys, glob, os, struct
import numpy as np
from PIL import Image

src = sys.argv[1]; out = sys.argv[2] if len(sys.argv) > 2 else "splash.bin"
W, H = 240, 280
BAYER = (np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]) + 0.5) / 16.0
def to565(rgb):
    a = rgb.astype(np.float32); h, w = a.shape[:2]
    d = np.tile(BAYER, (h // 4 + 1, w // 4 + 1))[:h, :w]
    r = np.clip(np.floor(a[..., 0] / 255 * 31 + d), 0, 31).astype(np.uint16)
    g = np.clip(np.floor(a[..., 1] / 255 * 63 + d), 0, 63).astype(np.uint16)
    b = np.clip(np.floor(a[..., 2] / 255 * 31 + d), 0, 31).astype(np.uint16)
    return (r << 11) | (g << 5) | b

files = sorted(glob.glob(os.path.join(src, "f_*.png")))
assert files, "frame tidak ditemukan"
yy = np.arange(H)[:, None].astype(np.float32)
mask = np.clip((196 - yy) / 52.0, 0, 1) ** 1.2          # bawah dibuat gelap untuk tulisan
blob = bytearray()
for i, f in enumerate(files):
    im = Image.open(f).convert("RGB").resize((W, H), Image.LANCZOS)
    a = np.asarray(im).astype(np.float32) * mask[..., None]
    fade = min(1.0, (i + 1) / 5.0) ** 1.6                # fade-in dari hitam
    blob += to565(a * fade).astype("<u2").tobytes()
open(out, "wb").write(struct.pack("<4I", 0x4C505341, W, H, len(files)) + bytes(blob))
print(out, len(files), "frame,", (len(blob) + 16) // 1024, "KB")
