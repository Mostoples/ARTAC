// Arta-C EspCam - konfigurasi. ISI bagian "TODO" sebelum dipakai.
#pragma once
#include "arta_config.h"   // WiFi bersama (jalankan ../sync_config.sh)
#include "secrets.h"       // kunci Supabase (tidak di-git)

// ---- WiFi ----
// Harus jaringan yang sama dengan layar CYD (kanal ESP-NOW mengikuti WiFi)
#define WIFI_SSID        ARTA_WIFI_SSID   // dari arta_config.h (sama dengan layar & jam)
#define WIFI_PASS        ARTA_WIFI_PASS

// ---- Upload via WiFi (OTA) ----
// Kata sandi memakai ARTA_OTA_PASS dari arta_config.h; nama dibedakan dari layar.
#define OTA_HOST         "arta-cam"       // arta-cam.local

// ---- Supabase ----
// Contoh: "https://abcdxyz.supabase.co"  (tanpa garis miring di akhir)
// anon key, ATAU service_role key bila bucket private (jangan di-commit ke repo publik)
// Edge Function verifikasi (lihat supabase/functions/verify-dose). Token harus sama dengan secret DEVICE_TOKEN di Supabase.
#define FUNCTION_URL     SUPABASE_URL "/functions/v1/verify-dose"
// Bucket Storage (private). Mode SNAP langsung memerlukan policy INSERT anon; mode WATCH tidak (fungsi yang menyimpan).
#define SUPABASE_BUCKET  "arta-photos"

#define DEVICE_ID        "arta-cam-01"

// ---- Pin sensor & buzzer (lihat ../WIRING.md). Slot microSD tidak boleh dipakai. ----
#define PIN_DHT           13         // DHT22 DATA + pull-up 10k ke 3V3
#define PIN_I2C_SDA       15         // MAX30102
#define PIN_I2C_SCL       14         // MAX30102
#define PIN_BUZZER        2          // buzzer AKTIF
#define PPG_AMBANG_JARI   50000      // nilai IR di atas ini = jari menempel

// ---- Alarm lingkungan (DHT22) ----
// Buzzer berbunyi bila suhu ATAU lembap di bawah batas normal. Alarm baru padam setelah nilai
// naik melewati batas + histeresis, agar tidak berkedip saat nilai berada tepat di batas.
#define SUHU_MIN          15.0       // degC
#define LEMBAP_MIN        30.0       // %RH
#define SUHU_HIST         1.0        // degC
#define LEMBAP_HIST       3.0        // %RH
#define ALARM_BIP         3          // jumlah bip per peringatan
#define ALARM_ULANG_MS    30000      // jeda antar peringatan selama kondisi belum normal

// ---- Mode WATCH (deteksi wajah + minum via cloud) ----
// Layar meminta WATCH lewat ESP-NOW saat obat keluar. CAM memantau dan mengirim frame tiap CHECK_INTERVAL_MS
// ke Edge Function; foto disimpan HANYA bila wajah terlihat DAN sedang minum.
#define WATCH_WINDOW_MS   120000     // batas waktu memantau
#define CHECK_INTERVAL_MS 2500       // jeda antar pemeriksaan frame

// ---- Pemotretan ----
#define SHOTS_PER_EVENT  3           // jumlah foto per perintah SNAP
#define SHOT_INTERVAL_MS 1500        // jeda antar foto
#define USE_FLASH_LED    0           // 1 = nyalakan LED flash (GPIO4) saat memotret
#define FRAME_SIZE       FRAMESIZE_VGA   // 640x480, cukup untuk verifikasi & hemat upload
#define JPEG_QUALITY     12          // 10 (bagus) - 63 (kecil)
#define UPLOAD_RETRIES   3

// Zona waktu untuk nama file (WIB = UTC+7)
#define GMT_OFFSET_SEC   (7 * 3600)
