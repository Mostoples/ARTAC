#!/bin/sh
# Membuat simulasi.html dari ui.cpp yang sekarang. Pemakaian: sh buat.sh
# Perlu: gcc/g++, python3 + Pillow, library lvgl 8.3/8.4 di ~/Arduino/libraries.
HERE=$(cd "$(dirname "$0")" && pwd)
UI="$HERE/../ARTA-C_CYD_UI"
LVGL=${LVGL:-$HOME/Arduino/libraries/lvgl}
OUT=$(mktemp -d) || exit 1
trap 'rm -rf "$OUT"' EXIT
# memori LVGL diperbesar: pointer 64-bit di laptop lebih boros daripada ESP32
sed 's/\(#define LV_MEM_SIZE\).*/\1 (1024U * 1024U)/' "$UI/conf/lv_conf.h" > "$OUT/lv_conf.h"
FLAGS="-O1 -w -DLV_CONF_INCLUDE_SIMPLE -I$OUT -I$HERE/stub -I$LVGL -I$UI"
cd "$OUT" || exit 1
for f in $(find "$LVGL/src" -name '*.c') "$UI"/*.c; do
  gcc $FLAGS -c "$f" -o "$(echo "$f" | md5sum | cut -c1-16).o" || exit 1
done
g++ $FLAGS "$UI/ui.cpp" "$HERE/sim.cpp" ./*.o -o sim || exit 1
./sim || exit 1
python3 "$HERE/buat.py" "$OUT" "$HERE" || exit 1
cp "$OUT"/*.ppm "${SIM_PPM:-$OUT}" 2>/dev/null
echo "Selesai: $HERE/simulasi.html"
