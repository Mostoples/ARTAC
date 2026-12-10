// ===== Protokol ESP-NOW layar CYD <-> ESP32-CAM =====
// Edit file di folder firmware, lalu jalankan ./sync_config.sh
//
// Kedua pesan berisi KEADAAN LENGKAP dan dikirim berulang (broadcast), jadi paket yang hilang
// tertutup oleh paket berikutnya. Paket dari perangkat lain disaring lewat magic + ID pasien.
// ESP-NOW hanya sampai bila kedua perangkat di kanal WiFi yang sama: tersambung ke router yang sama,
// atau (router mati) sama-sama kembali ke kanal cadangan.
#pragma once
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include "arta_config.h"

#define ARTA_MAGIC        0xA7C2
#define ARTA_MSG_KONTROL  1          // layar -> CAM
#define ARTA_MSG_SENSOR   2          // CAM -> layar
#define ARTA_KIRIM_MS     300
#define ARTA_KANAL_CADANGAN 1

enum { WATCH_KOSONG = 0, WATCH_JALAN, WATCH_TERSIMPAN, WATCH_TIMEOUT, WATCH_GAGAL };

struct __attribute__((packed)) ArtaHeader { uint16_t magic; uint8_t tipe; uint32_t id; };

struct __attribute__((packed)) ArtaKontrol {
  ArtaHeader h;
  uint8_t  bipSeq;       // berubah = bunyikan buzzer
  uint8_t  bipJumlah;
  uint32_t watchId;      // != 0 : verifikasi minum obat sesi ini ; 0 : tidak ada / batal
  uint8_t  kantong;
  uint8_t  ppgAktif;     // 1 = halaman Kesehatan terbuka: nyalakan MAX30102 ; 0 = matikan (LED padam)
};

struct __attribute__((packed)) ArtaSensor {
  ArtaHeader h;
  float    suhu, lembap; // NAN = DHT22 belum terbaca
  int16_t  hr, spo2;     // -1 = belum ada nilai
  int16_t  rmssd, sdnn, pnn50;   // HRV: ms, ms, % ; -1 = belum ada nilai
  uint8_t  jari;         // 1 = jari menempel di MAX30102
  uint8_t  kameraOk, maxOk;
  uint32_t watchId;      // sesi yang dilaporkan
  uint8_t  watchStatus;  // WATCH_*
};

static inline uint32_t artaIdHash() {          // FNV-1a dari ID pasien
  uint32_t h = 2166136261u;
  for (const char* p = ARTA_PATIENT_ID; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
  return h;
}

static const uint8_t ARTA_BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// Panggil sesudah WiFi.mode(WIFI_STA).
static inline bool artaNowBegin(esp_now_recv_cb_t terima) {
  if (esp_now_init() != ESP_OK) return false;
  esp_now_peer_info_t p = {};
  memcpy(p.peer_addr, ARTA_BROADCAST, 6);
  p.channel = 0;                                // ikut kanal WiFi saat ini
  p.ifidx = WIFI_IF_STA;
  if (esp_now_add_peer(&p) != ESP_OK) return false;
  return esp_now_register_recv_cb(terima) == ESP_OK;
}

template <typename T> static inline void artaKirim(T& m, uint8_t tipe) {
  m.h.magic = ARTA_MAGIC; m.h.tipe = tipe; m.h.id = artaIdHash();
  esp_now_send(ARTA_BROADCAST, (const uint8_t*)&m, sizeof m);
}

template <typename T> static inline bool artaCocok(const uint8_t* data, int len, uint8_t tipe, T& keluar) {
  if (len != (int)sizeof(T)) return false;
  memcpy(&keluar, data, sizeof(T));
  return keluar.h.magic == ARTA_MAGIC && keluar.h.tipe == tipe && keluar.h.id == artaIdHash();
}

// Panggil berkala. Sambung ulang otomatis aktif selama jendela percobaan 20 dtk; bila tetap gagal,
// diam 30 dtk di kanal cadangan (supaya ESP-NOW tetap sampai), lalu mencoba lagi.
static inline void artaWifiJaga() {
  static uint32_t t = 0; static bool mencoba = true;   // WiFi.begin awal dilakukan pemanggil
  if (WiFi.status() == WL_CONNECTED) { t = millis(); mencoba = true; return; }
  if (mencoba && millis() - t > 20000) {
    WiFi.setAutoReconnect(false); WiFi.disconnect(); delay(100);
    esp_wifi_set_channel(ARTA_KANAL_CADANGAN, WIFI_SECOND_CHAN_NONE);
    mencoba = false; t = millis();
  } else if (!mencoba && millis() - t > 30000) {
    WiFi.setAutoReconnect(true); WiFi.begin(ARTA_WIFI_SSID, ARTA_WIFI_PASS);
    mencoba = true; t = millis();
  }
}
