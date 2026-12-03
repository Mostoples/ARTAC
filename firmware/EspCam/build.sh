#!/bin/sh
# Pemakaian: ./build.sh                  hanya compile
#            ./build.sh /dev/ttyUSB0     upload lewat kabel USB (wajib untuk pertama kali)
#            ./build.sh arta-cam.local   upload lewat WiFi (bisa juga alamat IP)
# Upload WiFi: kamera menyambung balik ke laptop di port TCP OTA_HOST_PORT (bawaan 8899); port itu harus diizinkan firewall.
cd "$(dirname "$0")"
FQBN=esp32:esp32:esp32cam:PartitionScheme=min_spiffs
arduino-cli compile --fqbn $FQBN . || exit 1
[ -z "$1" ] && exit 0
case "$1" in
  /dev/*|COM*) arduino-cli upload -p "$1" --fqbn $FQBN . ;;
  *) # espota.py dipanggil langsung: arduino-cli menolak alamat yang tidak ditemukan oleh pencarian jaringannya
     PASS=$(sed -n 's/^#define ARTA_OTA_PASS *"\([^"]*\)".*/\1/p' arta_config.h)
     ESP=$(arduino-cli compile --fqbn $FQBN --show-properties . | sed -n 's/^runtime\.platform\.path=//p')
     OUT=$(mktemp -d) || exit 1
     trap 'rm -rf "$OUT"' EXIT
     arduino-cli compile --fqbn $FQBN --output-dir "$OUT" . >/dev/null || exit 1
     python3 "$ESP/tools/espota.py" -r -i "$1" -p 3232 -P "${OTA_HOST_PORT:-8899}" --auth="$PASS" -f "$OUT/EspCam.ino.bin" ;;
esac
