// Arta-C - sensor biometrik hemat daya di bus I2C bersama (Wire + mutex).
//   MAX30102 (0x57): detak jantung + SpO2 -> algoritma dari Asawatch (ppg.cpp / ppg.h, disalin apa adanya):
//                    filter DC, deteksi detak dengan refraktori, SpO2 rasio AC/DC + koreksi pergelangan,
//                    gerbang "stabil" (3 detak konsisten) sebelum angka dipakai.
//   MLX90614 (0x5A): suhu kulit (IR, objek)
// HEMAT BATERAI: sensor TIDAK jalan terus. Task hanya mengukur sebentar tiap VITALS_INTERVAL_MIN menit
// (atau selama halaman "Kondisi" dibuka), lalu LED MAX30102 dimatikan (ppg_set_enabled(false), ~1 uA) dan task tidur.
// Bus berjalan 100 kHz karena MLX90614 hanya dijamin sampai 100 kHz (sama dengan Asawatch).
#pragma once
#include <Arduino.h>
#include <Wire.h>
#include <freertos/semphr.h>
#include "ppg.h"
extern float ppg_raw_r, ppg_raw_pi; extern bool ppg_raw_ok; extern uint32_t ppg_raw_n, ppg_ok_n, ppg_last_beat_ms;

#ifndef VITALS_INTERVAL_MIN
#define VITALS_INTERVAL_MIN   10      // jarak antar pengukuran otomatis
#endif
#define VIT_MEAS_MIN_MS    20000      // minimal durasi satu pengukuran (agar nilai stabil)
#define VIT_MEAS_MAX_MS    60000      // batas durasi pengukuran otomatis
#define VIT_STAY_MAX_MS   120000      // batas bila halaman Kondisi dibuka
#define VIT_NOCONTACT_MS   10000      // tidak menempel di kulit selama ini -> batal
#define VIT_RETRY_MIN          2      // ulang lebih cepat bila gagal menempel

namespace i2c {
static SemaphoreHandle_t mux = nullptr;
inline void begin(int sda, int scl, uint32_t hz) { if (!mux) mux = xSemaphoreCreateMutex(); Wire.begin(sda, scl, hz); Wire.setTimeOut(20); }
inline bool take(uint32_t ms = 50) { return !mux || xSemaphoreTake(mux, pdMS_TO_TICKS(ms)) == pdTRUE; }
inline void give() { if (mux) xSemaphoreGive(mux); }
}  // namespace i2c

namespace vit {

struct Data {
  volatile float hr = 0, spo2 = 0, temp = 0;
  volatile uint32_t hrAt = 0, spo2At = 0, tempAt = 0;     // millis() nilai terakhir, 0 = belum pernah
  volatile uint32_t stableAt = 0;                          // millis() terakhir HR+SpO2 lolos gerbang stabil
  volatile uint32_t startAt = 0;                           // millis() pengukuran terakhir dimulai
  volatile bool done = false;                              // pengukuran terakhir sudah mendapat hasil STABIL
  volatile bool hasMax = false, hasMlx = false, measuring = false, finger = false;
  volatile uint32_t ir = 0;                                // tingkat IR terakhir (diagnosis penempelan)
  volatile bool stay = false;                              // diisi loop(): halaman Kondisi sedang dibuka
  volatile bool reqNow = false;                            // minta ukur sekarang
};
inline Data d;

namespace {
const uint8_t ADDR_MLX = 0x5A;

// Ambil hasil ppg.cpp ke struct vit::d. Hanya bacaan langsung yang sudah lolos gerbang stabil;
// salinan hasil lama (held) tidak dihitung sebagai bacaan baru.
uint32_t okAtStart = 0;          // ppg_ok_n saat pengukuran dimulai: angka sementara harus lebih baru dari ini
void ppgPull(uint32_t now) {
  ppg_data_t p; ppg_get(&p);
  long ir = 0; ppg_diag(&ir, nullptr, nullptr, nullptr, nullptr);
  d.ir = (uint32_t)(ir > 0 ? ir : 0);
  d.finger = p.state >= PPG_SETTLING;
  if (p.held) return;
  // angka sementara (awal) ikut ditampilkan supaya SpO2 muncul ~5 dtk setelah menempel;
  // nilainya terus diperbarui dan digantikan angka stabil selama pengukuran berjalan
  bool fresh = p.spo2_valid || (p.awal && ppg_ok_n > okAtStart);     // bukan sisa pengukuran sebelumnya
  bool beatNow = ppg_last_beat_ms && now - ppg_last_beat_ms < 3000;    // BPM basi bila tidak ada detak baru
  // BPM < 60 baru dipakai bila sudah stabil dan bertahan >= 10 dtk: penurunan sesaat hampir selalu
  // detak terlewat (bukan jantung melambat). Bradikardia sungguhan tetap tampil setelah terbukti.
  static uint32_t lowSince = 0;
  if ((p.bpm_valid || p.awal) && beatNow && p.bpm > 30 && p.bpm < 220) {
    bool low = p.bpm < 60;
    if (!low) lowSince = 0;
    else if (!lowSince) lowSince = now;
    if (!low || (p.bpm_valid && now - lowSince >= 10000)) { d.hr = p.bpm; d.hrAt = now; }
  }
  if (fresh && p.spo2 >= 70 && p.spo2 <= 100) { d.spo2 = p.spo2; d.spo2At = now; }
  if (p.spo2_valid && p.bpm_valid) { d.stableAt = now; if (d.measuring && now > d.startAt) d.done = true; }
}

bool mlxRead(float& c) {
  Wire.beginTransmission(ADDR_MLX); Wire.write(0x07);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((int)ADDR_MLX, 3) != 3) return false;
  uint8_t lo = Wire.read(), hi = Wire.read(); Wire.read();
  if (hi & 0x80) return false;
  c = ((hi << 8) | lo) * 0.02f - 273.15f;
  return c > -20 && c < 100;
}

void task(void*) {
  uint32_t lastEnd = 0, startMs = 0, mlxAt = 0, noContactAt = 0, firstDelay = millis() + 15000;
  bool active = false; uint32_t retryAt = 0;
  bool doneOnPage = false;      // sudah selesai di kunjungan halaman Kondisi ini -> jangan ulang otomatis
  uint32_t firstStable = 0;
  for (;;) {
    uint32_t now = millis();
    if (!active) {
      bool due = (now > firstDelay) && (retryAt ? now >= retryAt : (!lastEnd || now - lastEnd >= VITALS_INTERVAL_MIN * 60000UL));
      if (!d.stay) doneOnPage = false;
      if ((due || d.reqNow || (d.stay && !doneOnPage && now - lastEnd > 300)) && now > 3000 && (d.hasMax || d.hasMlx)) {
        d.reqNow = false; retryAt = 0;
        if (i2c::take(200)) { if (d.hasMax) ppg_set_enabled(true); i2c::give(); }
        startMs = now; okAtStart = ppg_ok_n; d.startAt = now; d.done = false; firstStable = 0; noContactAt = now; mlxAt = 0; active = true; d.measuring = true;
      } else { vTaskDelay(pdMS_TO_TICKS(200)); continue; }
    }
    // ---- sedang mengukur
    // kunci I2C dipegang sesingkat mungkin & tidak memaksa (layar sentuh CST816 di bus yang sama)
    if (i2c::take(5)) {
      if (d.hasMax) ppg_update();
      if (d.hasMlx && now - mlxAt >= 500) {                               // sama dengan novasports: 2 Hz, tanpa syarat jari
        mlxAt = now; float c;
        if (mlxRead(c)) { d.temp = (d.tempAt && now - d.tempAt < 4000) ? d.temp * .6f + c * .4f : c; d.tempAt = now; }
      }
      i2c::give();
    }
    if (d.hasMax) ppgPull(millis());                                    // olah hasil di luar kunci I2C
    if (d.hasMax) {                                                     // log diagnosis tiap 2 dtk (di luar kunci I2C)
      static uint32_t logAt = 0;
      if (now - logAt >= 2000) {
        logAt = now; ppg_data_t p; ppg_get(&p); long red = 0; ppg_diag(nullptr, &red, nullptr, nullptr, nullptr);
        Serial.printf("[PPG] st=%s red=%ld ir=%u bpm=%.0f%s spo2=%.1f%s R=%.3f PI=%.2f %s n=%u\n", ppg_state_text(), red, (unsigned)d.ir,
                      p.bpm, p.bpm_valid ? "" : "?", p.spo2, p.spo2_valid ? "" : "?", ppg_raw_r, ppg_raw_pi,
                      ppg_raw_ok ? "ok" : "TOLAK", (unsigned)ppg_raw_n);
      }
    }
    if (d.finger || !d.hasMax) noContactAt = now;
    uint32_t el = now - startMs;
    // selesai hanya bila angka sudah STABIL (bukan angka sementara). Tidak bergantung pada layar:
    // layar boleh mati (CPU 80 MHz, tanpa tidur), task ini dan MAX30102 tetap jalan sampai hasil didapat.
    bool gotAll = (!d.hasMax || d.stableAt > startMs) && (!d.hasMlx || d.tempAt > startMs);
    bool stop = false, failed = false;
    // halaman Kondisi terbuka: sensor tetap menyala menunggu kulit (tanpa jeda 10+8 dtk)
    if (!d.stay && now - noContactAt > VIT_NOCONTACT_MS) { stop = true; failed = true; }
    else if (d.stay) {                                 // halaman dibuka: ukur sampai stabil, tahan 3 dtk lagi, lalu SELESAI
      if (d.done && !firstStable) firstStable = now;
      stop = (firstStable && now - firstStable >= 3000) || el > VIT_STAY_MAX_MS;
      if (stop) doneOnPage = true;                     // ukur ulang: ketuk layar atau buka lagi halamannya
    }
    else stop = el > VIT_MEAS_MAX_MS || (gotAll && el > VIT_MEAS_MIN_MS);
    if (stop) {
      if (i2c::take(200)) { if (d.hasMax) ppg_set_enabled(false); i2c::give(); }   // LED mati, sensor tidur
      active = false; d.measuring = false; d.finger = false; lastEnd = now;
      if (failed) retryAt = now + VIT_RETRY_MIN * 60000UL;
    }
    vTaskDelay(pdMS_TO_TICKS(15));
  }
}
}  // namespace

inline void begin() {
  Serial.print("# i2c scan:");
  if (i2c::take(100)) {
    for (uint8_t a = 1; a < 127; a++) { Wire.beginTransmission(a); if (Wire.endTransmission() == 0) Serial.printf(" 0x%02X", a); }
    Serial.println();
    d.hasMax = ppg_begin();                            // konfigurasi Asawatch, lalu langsung tidur (MATI)
    Wire.beginTransmission(ADDR_MLX); d.hasMlx = Wire.endTransmission() == 0;
    i2c::give();
  }
  Serial.printf("# sensor: MAX30102 %s, MLX90614 %s\n", d.hasMax ? "ok" : "--", d.hasMlx ? "ok" : "--");
  if (d.hasMax || d.hasMlx) xTaskCreate(task, "vitals", 4096, nullptr, 2, nullptr);
}
}  // namespace vit
