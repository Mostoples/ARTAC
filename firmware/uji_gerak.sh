#!/usr/bin/env bash
# Uji servo CYD lewat WiFi, satu tombol tanpa Enter.
# Pakai: bash uji_gerak.sh            (atau: bash uji_gerak.sh <IP layar>)
#   w / s   naik / turun (baris 1-7)
#   a / d   kiri / kanan (kolom 2-4)
#   p       pelatuk tembus lalu naik
#   q       keluar
HOST="${1:-arta-layar.local}"
baris=1 kolom=2

# kirim /uji; selama alat masih bergerak (409) diulang sampai 15 detik
uji() {
  local kode
  for _ in $(seq 1 30); do
    kode=$(curl -s -m 8 -o /dev/null -w "%{http_code}" "http://$HOST/uji?$1")
    [ "$kode" = 200 ] && return 0
    [ "$kode" = 000 ] && { echo "  Layar tidak menjawab."; return 1; }
    sleep 0.5
  done
  echo "  Ditolak: alat sibuk."; return 1
}

sed -n '4,7p' "$0" | sed 's/^# *//'
while true; do
  printf "[baris %d, kolom %d] > " "$baris" "$kolom"
  IFS= read -rsn1 k || break
  echo "$k"
  case "$k" in
    w) if [ "$baris" -gt 1 ]; then baris=$((baris - 1)); uji "servo=v&baris=$baris"; else echo "  Sudah paling atas"; fi ;;
    s) if [ "$baris" -lt 7 ]; then baris=$((baris + 1)); uji "servo=v&baris=$baris"; else echo "  Sudah paling bawah"; fi ;;
    a) if [ "$kolom" -gt 2 ]; then kolom=$((kolom - 1)); uji "servo=h&kolom=$kolom"; else echo "  Sudah paling kiri"; fi ;;
    d) if [ "$kolom" -lt 4 ]; then kolom=$((kolom + 1)); uji "servo=h&kolom=$kolom"; else echo "  Sudah paling kanan"; fi ;;
    p) uji "servo=p&sudut=180" && uji "servo=p&sudut=0" ;;   # yang kedua menunggu tembus selesai
    q) break ;;
  esac
done
