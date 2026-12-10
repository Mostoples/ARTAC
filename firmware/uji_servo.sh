#!/usr/bin/env bash
# Kalibrasi servo CYD lewat WiFi (endpoint /uji dan /posisi di firmware layar).
# Pakai: bash uji_servo.sh            (atau: bash uji_servo.sh 10.147.136.83)
#
# Perintah (lalu Enter):
#   h / v / p     pilih servo: horizontal (kolom), vertical (baris), pelatuk
#   angka bulat   h: kolom 2-4 | v: baris 1-7 | p: (tidak dipakai, ketik sudut pakai s)
#   s <sudut>     ke sudut langsung (h 60-120, v 0-150, p 0-180), boleh desimal pakai titik
#   + / -         geser 0.5 derajat dari posisi sekarang (++ / -- = 2 derajat)
#   0             h: sapu kolom 2,3,4 lalu kembali | v: kembali ke baris kantong berikutnya
#   ?             tampilkan posisi ketiga servo
#   q             keluar
# Catat sudut yang pas, lalu salin ke KALIBRASI di ARTA-C_CYD_UI/dispenser.cpp.
HOST="${1:-arta-layar.local}"
servo=h

panggil() { curl -s -m 8 "http://$HOST/$1" || echo "Layar tidak menjawab. Cek alat menyala dan WiFi arta-c, lalu coba lagi."; }
posisi() {                                       # sudut servo terpilih sekarang
  panggil posisi | sed -n "s/.*\"$servo\":\([0-9.]*\).*/\1/p"
}
nama() { case "$servo" in h) echo horizontal;; v) echo vertical;; p) echo pelatuk;; esac; }

echo "Servo: $(nama). Ketik h/v/p, angka, s <sudut>, +/-, 0, ?, q"
panggil posisi
while read -r -p "$(nama)> " a b; do
  case "$a" in
    h|v|p) servo=$a; echo "Servo: $(nama), sekarang $(posisi) derajat"; continue ;;
    q)     break ;;
    \?)    panggil posisi; continue ;;
    s)     q="servo=$servo&sudut=$b" ;;
    +|-|++|--)
           now=$(posisi); [ -z "$now" ] && { echo "Posisi tidak terbaca"; continue; }
           step=0.5; [ ${#a} -eq 2 ] && step=2
           b=$(awk -v n="$now" -v s="$step" -v o="${a:0:1}" 'BEGIN{printf "%.1f", o=="+" ? n+s : n-s}')
           echo "-> $b derajat"; q="servo=$servo&sudut=$b" ;;
    0)     [ "$servo" = p ] && { echo "Pelatuk: pakai s <sudut>"; continue; }
           q="servo=$servo" ;;
    [1-7]) case "$servo" in
             h) [[ "$a" =~ ^[2-4]$ ]] || { echo "Kolom 2-4 saja"; continue; }; q="servo=h&kolom=$a" ;;
             v) q="servo=v&baris=$a" ;;
             p) echo "Pelatuk: pakai s <sudut>"; continue ;;
           esac ;;
    *)     echo "Perintah tidak dikenal"; continue ;;
  esac
  panggil "uji?$q"
done
