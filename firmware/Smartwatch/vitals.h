// Arta-C - sensor biometrik hemat daya di bus I2C bersama (Wire + mutex).
//   MAX30102 (0x57): detak jantung (deteksi puncak IR) + SpO2 (rasio AC/DC merah vs IR)
//   MLX90614 (0x5A): suhu kulit (IR, objek)
// HEMAT BATERAI: sensor TIDAK jalan terus. Task hanya mengukur sebentar tiap VITALS_INTERVAL_MIN menit
// (atau selama halaman "Kondisi" dibuka), lalu LED MAX30102 dimatikan (shutDown, ~1 uA) dan task tidur.
// Bus berjalan 100 kHz karena MLX90614 hanya dijamin sampai 100 kHz.
#pragma once
#include <Arduino.h>
#include <Wire.h>
#include <MAX30105.h>
#include <heartRate.h>
#include <freertos/semphr.h>

#ifndef VITALS_INTERVAL_MIN
#define VITALS_INTERVAL_MIN   10      // jarak antar pengukuran otomatis
#endif
#define VIT_MEAS_MIN_MS    20000      // minimal durasi satu pengukuran (agar nilai stabil)
#define VIT_MEAS_MAX_MS    45000      // batas durasi pengukuran otomatis
#define VIT_STAY_MAX_MS    90000      // batas bila halaman Kondisi dibuka
#define VIT_NOCONTACT_MS   10000      // tidak menempel di kulit selama ini -> batal
#define VIT_RETRY_MIN          2      // ulang lebih cepat bila gagal menempel
#define VIT_FINGER_IR      20000      // IR di bawah ini = sensor tidak menempel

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
  volatile bool hasMax = false, hasMlx = false, measuring = false, finger = false;
  volatile uint32_t ir = 0;                                // tingkat IR terakhir (diagnosis penempelan)
  volatile bool stay = false;                              // diisi loop(): halaman Kondisi sedang dibuka
  volatile bool reqNow = false;                            // minta ukur sekarang
};
inline Data d;

namespace {
const uint8_t ADDR_MLX = 0x5A;
MAX30105 ppg;

struct Ppg {
  float rates[4] = {0}; int rateN = 0, rateI = 0; uint32_t lastBeat = 0, beats = 0;
  float dcR = 0, dcI = 0, acR = 0, acI = 0, spo2 = 0; uint32_t nextSpo2 = 0;
  void reset() { rateN = rateI = 0; lastBeat = 0; beats = 0; dcR = dcI = acR = acI = 0; spo2 = 0; nextSpo2 = 0; }
  void sample(uint32_t red, uint32_t ir, uint32_t now, uint32_t startMs) {
    d.ir = ir;
    bool on = ir > VIT_FINGER_IR; d.finger = on;
    if (!on) { reset(); return; }
    if (checkForBeat((long)ir)) {
      beats++;
      if (lastBeat) {
        float bpm = 60000.f / (now - lastBeat);
        if (bpm > 40 && bpm < 190) {
          rates[rateI] = bpm; rateI = (rateI + 1) % 4; if (rateN < 4) rateN++;
          { float s = 0; for (int i = 0; i < rateN; i++) s += rates[i]; d.hr = s / rateN; d.hrAt = now; }
        }
      }
      lastBeat = now;
    }
    if (!dcR) { dcR = red; dcI = ir; }
    dcR += (red - dcR) * .02f; dcI += (ir - dcI) * .02f;
    float dr = red - dcR, di = ir - dcI;
    acR += (dr * dr - acR) * .01f; acI += (di * di - acI) * .01f;
    if (now >= nextSpo2) {
      nextSpo2 = now + 1000;
      if (acR > 1 && acI > 1 && dcR > 0 && dcI > 0) {
        float r = (sqrtf(acR) / dcR) / (sqrtf(acI) / dcI);
        float s = constrain(110.f - 25.f * r, 80.f, 100.f);           // empiris, belum dikalibrasi klinis
        spo2 = spo2 ? spo2 * .8f + s * .2f : s;
        d.spo2 = spo2; d.spo2At = now;
      }
    }
  }
};
Ppg P;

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
  for (;;) {
    uint32_t now = millis();
    if (!active) {
      bool due = (now > firstDelay) && (retryAt ? now >= retryAt : (!lastEnd || now - lastEnd >= VITALS_INTERVAL_MIN * 60000UL));
      if ((due || d.reqNow || (d.stay && now - lastEnd > 8000)) && now > 3000 && (d.hasMax || d.hasMlx)) {
        d.reqNow = false; retryAt = 0;
        if (i2c::take(200)) { if (d.hasMax) { ppg.wakeUp(); ppg.clearFIFO(); } i2c::give(); }
        P.reset(); startMs = now; noContactAt = now; mlxAt = 0; active = true; d.measuring = true;
      } else { vTaskDelay(pdMS_TO_TICKS(200)); continue; }
    }
    // ---- sedang mengukur
    if (i2c::take(30)) {
      if (d.hasMax) {
        ppg.check();
        while (ppg.available()) { uint32_t rr = ppg.getFIFORed(), ii = ppg.getFIFOIR(); P.sample(rr, ii, millis(), startMs); ppg.nextSample(); }
      }
      if (d.hasMlx && now - mlxAt >= 500) {                               // sama dengan novasports: 2 Hz, tanpa syarat jari
        mlxAt = now; float c;
        if (mlxRead(c)) { d.temp = (d.tempAt && now - d.tempAt < 4000) ? d.temp * .6f + c * .4f : c; d.tempAt = now; }
      }
      i2c::give();
    }
    if (d.finger || !d.hasMax) noContactAt = now;
    uint32_t el = now - startMs;
    bool gotAll = (!d.hasMax || (d.hrAt > startMs && d.spo2At > startMs)) && (!d.hasMlx || d.tempAt > startMs);
    bool stop = false, failed = false;
    if (now - noContactAt > VIT_NOCONTACT_MS) { stop = true; failed = true; }
    else if (d.stay) stop = el > VIT_STAY_MAX_MS;
    else stop = el > VIT_MEAS_MAX_MS || (gotAll && el > VIT_MEAS_MIN_MS);
    if (stop) {
      if (i2c::take(200)) { if (d.hasMax) ppg.shutDown(); i2c::give(); }   // LED mati, sensor tidur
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
    d.hasMax = ppg.begin(Wire, I2C_SPEED_STANDARD);
    if (d.hasMax) { ppg.setup(0x3C, 4, 2, 400, 411, 4096); ppg.shutDown(); }
    Wire.beginTransmission(ADDR_MLX); d.hasMlx = Wire.endTransmission() == 0;
    i2c::give();
  }
  Serial.printf("# sensor: MAX30102 %s, MLX90614 %s\n", d.hasMax ? "ok" : "--", d.hasMlx ? "ok" : "--");
  if (d.hasMax || d.hasMlx) xTaskCreate(task, "vitals", 4096, nullptr, 2, nullptr);
}
}  // namespace vit
