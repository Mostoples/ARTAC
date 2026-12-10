// Salin jadi arta_config.h, isi nilai asli, lalu jalankan ./sync_config.sh. arta_config.h TIDAK ikut git.
// ===== KONFIGURASI BERSAMA ARTA-C (Layar CYD, ESP32-CAM, Smartwatch) =====
// Edit HANYA file ini, lalu jalankan  ./sync_config.sh  (menyalin ke tiap folder sketch).
// Semua perangkat harus memakai WiFi yang sama.
#pragma once
#define ARTA_WIFI_SSID      "arta-c"
#define ARTA_WIFI_PASS      "<sandi WiFi>"
#define ARTA_OTA_HOST       "arta-layar"       // nama layar di jaringan (arta-layar.local) untuk upload via WiFi
#define ARTA_OTA_PASS       "<sandi upload via WiFi>"   // kata sandi upload via WiFi
#define ARTA_FIREBASE_URL   "https://<project>-default-rtdb.<region>.firebasedatabase.app"
#define ARTA_FIREBASE_AUTH  ""                 // kosong = tanpa token (rules membatasi hanya jalur pasien ini)
#define ARTA_PATIENT_ID     "<ID pasien>"
// Jalur data RTDB:  /arta/<PATIENT_ID>/
//   dispenser  <- Layar (mode, stok, state, jam, jadwal)    watch <- Smartwatch (bpm, spo2, suhu, baterai, langkah)
//   room       <- Layar (suhu & lembap dari DHT22 di ESP32-CAM)

// Jadwal minum obat {jam, menit} WIB, dipakai dispenser di Layar (Smartwatch belum membacanya).
#define ARTA_JADWAL             {7, 0}, {19, 0}
#define ARTA_JENDELA_MENIT      30     // dosis jadwal hanya keluar sekali dalam jendela ini
// Notifikasi HP (Web Push) lewat Supabase Edge Function "notify". Kosongkan URL untuk mematikan.
#define ARTA_SUPABASE_URL       "https://<project>.supabase.co"
#define ARTA_DEVICE_TOKEN       "<sama dengan secret DEVICE_TOKEN di Supabase>"
// Nama kotak obat yang dipindai Smartwatch lewat BLE (belum diiklankan firmware layar/CAM).
#define ARTA_BOX_BLE_NAME       "SmartMedBox"
// Sambungan antar perangkat:
//   Layar CYD  <-ESP-NOW->    ESP32-CAM  (tanpa kabel data, lihat arta_proto.h)
//   Semua      <-WiFi/RTDB->  Firebase   (jalur /arta/<ARTA_PATIENT_ID>/...)
