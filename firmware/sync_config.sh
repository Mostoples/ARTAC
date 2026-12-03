#!/bin/sh
# Salin arta_config.h ke semua folder sketch (arduino-cli/IDE tidak bisa include dari folder induk)
cd "$(dirname "$0")"
for d in ARTA-C_CYD_UI EspCam Smartwatch; do cp arta_config.h "$d/arta_config.h"; done
for d in ARTA-C_CYD_UI EspCam; do cp arta_proto.h "$d/arta_proto.h"; done
echo "arta_config.h dan arta_proto.h disalin ke folder sketch"
