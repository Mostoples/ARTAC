#!/usr/bin/env bash
# Uji servo horizontal: ketik 2-4 = kolom fisik (kolom 1 tidak dipakai), 60-120 = sudut (derajat), 0 = sapu semua kolom, q = keluar.
# Pakai: bash uji_servo.sh            (atau: bash uji_servo.sh 10.147.136.83)
HOST="${1:-arta-layar.local}"

echo "Ketik 2/3/4 = kolom, 60-120 = sudut, 0 = sapu semua, q = keluar (lalu Enter)"
while read -r -p "kolom> " k; do
  case "$k" in
    [2-4]) url="http://$HOST/uji?kolom=$k" ;;
    0)     url="http://$HOST/uji" ;;
    q)     break ;;
    [6-9][0-9]|[6-9][0-9].[0-9]|1[01][0-9]|1[01][0-9].[0-9]|120)
           url="http://$HOST/uji?sudut=$k" ;;
    *)     echo "Isi 2-4, 60-120 (boleh desimal pakai titik), 0, atau q"; continue ;;
  esac
  curl -s -m 8 "$url" || echo "Layar tidak menjawab. Cek alat menyala dan WiFi arta-c, lalu coba lagi."
done
