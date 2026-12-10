# Wiring tes 1 servo MG90S (ESP32-C3)

| Kabel servo | Sambung ke |
|---|---|
| Oranye/kuning (sinyal) | **GPIO4** |
| Merah (V+) | (+) catu 5–6 V |
| Coklat (GND) | (−) catu 5–6 V **dan** GND ESP32-C3 |

Tombol memakai **BOOT** bawaan board (GPIO9), tanpa kabel tambahan.

Jangan ambil daya servo dari pin 5V/3V3 C3. Pastikan horn atau rack bebas bergerak
penuh 20–160 derajat.

## Di layar CYD

Sinyal ke **IO27** (atau ubah `PIN_SERVO` ke 22), tombol BOOT = GPIO0, FQBN `esp32:esp32:esp32`.
Servo pelatuk (IO1) tidak diuji dengan sketch ini karena IO1 dipakai Serial.

## Cara pakai

1. Saat menyala, servo langsung ke 20 derajat.
2. Tekan BOOT: servo berputar terus 20 → 160 → 20.
3. Tekan BOOT lagi: berhenti dan kembali ke 20 derajat.

Tekan BOOT setelah board menyala. Menahannya saat reset membuat C3 masuk mode upload.

## Upload dan lihat hasil

```sh
# jalankan dari folder firmware
arduino-cli compile -u -p /dev/ttyACM0 --fqbn esp32:esp32:esp32c3:CDCOnBoot=cdc test
arduino-cli monitor -p /dev/ttyACM0 -c baudrate=115200
```

## Bila servo bermasalah

1. Berdengung atau panas di ujung: ubah `SERVO_MIN_US` ke `600` dan `SERVO_MAX_US` ke `2300`.
2. Tidak bergerak: cek catu 5–6 V, GND bersama, dan pin sinyal.
3. C3 restart sendiri: catu daya servo kurang arus.
