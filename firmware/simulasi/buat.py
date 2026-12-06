# Menyusun simulasi.html dari gambar layar + nav.json hasil sim.cpp
import base64, io, json, sys
from pathlib import Path
from PIL import Image

out, here = Path(sys.argv[1]), Path(sys.argv[2])
nav = json.loads((out / 'nav.json').read_text())
img = {}
for n in ['splash', *nav]:
    b = io.BytesIO()
    Image.open(out / f'{n}.ppm').save(b, 'PNG')
    img[n] = 'data:image/png;base64,' + base64.b64encode(b.getvalue()).decode()
judul = {'beranda': 'Beranda', 'menu': 'Menu', 'kesehatan': 'Kesehatan', 'isi_tensi': 'Isi tensi', 'isi_gula': 'Isi gula darah', 'pengaturan': 'Pengaturan', 'isi_ulang': 'Isi ulang',
         'alarm': 'Alarm', 'wajah': 'Cek wajah', 'ppg_alur': 'Cek PPG (dalam alur)', 'dispensing': 'Mengeluarkan obat',
         'selesai': 'Selesai', 'terlewat': 'Dosis terlewat'}
page = (here / 'templat.html').read_text()
page = page.replace('__DATA__', json.dumps({'img': img, 'nav': nav, 'judul': judul}))
(here / 'simulasi.html').write_text(page)
for n, v in nav.items():
    print(f'{n:11}', '  '.join(f'{a}={t}' for a, t in v.items()))
