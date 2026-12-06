// Arta-C - EDA (Electrodermal Activity / GSR) untuk indikasi stres.
// Sensor : modul Grove GSR (elektroda 2 jari / punggung pergelangan), keluaran analog.
// ADC    : ESP32-C6 hanya punya ADC di GPIO0-6 dan semuanya terpakai (GPIO0 baterai, GPIO1-6 LCD),
//          jadi keluaran GSR dibaca lewat ADS1115 (0x48) di bus I2C bersama (Wire + i2c::take).
//          Bila memakai papan lain dengan pin ADC bebas, isi EDA_ADC_PIN (>= 0) -> ADS1115 dilewati.
// Sambungan: GSR VCC->3V3, GND->GND, SIG->ADS1115 A0 ; ADS1115 VDD->3V3, ADDR->GND, SDA/SCL -> bus I2C jam.
// Olah sinyal:
//   konduktansi kulit (uS) dari rumus Grove GSR  R = (1024 + 2*adc) * 10k / (512 - adc)  (adc 10-bit, Vcc 3,3 V)
//   SCL  = tingkat tonik (rata-rata lambat, ~10 dtk)
//   SCR  = puncak fasik (naik > EDA_SCR_US di atas tonik) -> dihitung per menit
//   stres: 0 tenang (< 2 SCR/mnt), 1 sedang (2-5), 2 tinggi (> 5)   <- indikatif, BELUM dikalibrasi klinis
// HEMAT DAYA: ukur EDA_WINDOW_S detik tiap EDA_INTERVAL_MIN menit, atau terus selama halaman "Perasaan" dibuka.
#pragma once
#include <Arduino.h>
#include <Wire.h>

#ifndef EDA_ADC_PIN
#define EDA_ADC_PIN        -1        // -1 = pakai ADS1115 I2C
#endif
#define EDA_ADS_ADDR      0x48
#define EDA_INTERVAL_MIN    10       // jarak antar pengukuran otomatis
#define EDA_WINDOW_S        60       // lama satu pengukuran
#define EDA_STAY_MAX_S     180       // batas bila halaman Perasaan dibuka
#define EDA_HZ              10       // laju sampel
#define EDA_CONTACT_US     0.4f      // konduktansi di bawah ini = elektroda tidak menempel
#define EDA_SCR_US         0.05f     // amplitudo minimum satu respons (SCR)
#define EDA_VCC_MV        3300.0f

namespace eda {

struct Data {
  volatile float us = 0;                 // konduktansi kulit terakhir (uS, sudah dihaluskan)
  volatile float scl = 0;                // tingkat tonik
  volatile float scrPerMin = 0;          // laju respons pengukuran terakhir
  volatile int   stress = -1;            // -1 belum ada, 0 tenang, 1 sedang, 2 tinggi
  volatile uint32_t at = 0;              // millis() hasil terakhir, 0 = belum pernah
  volatile bool has = false, measuring = false, contact = false;
  volatile uint16_t adc = 0;             // nilai mentah setara 10-bit (diagnosis)
  volatile bool stay = false;            // diisi loop(): halaman Perasaan dibuka
  volatile bool reqNow = false;
};
inline Data d;

inline const char* label(int s) { return s == 0 ? "Tenang" : s == 1 ? "Sedang" : s == 2 ? "Tinggi" : "--"; }
inline const char* code(int s)  { return s == 0 ? "calm" : s == 1 ? "moderate" : s == 2 ? "high" : "unknown"; }

namespace {

// Baca tegangan SIG dalam mV. false = gagal / sensor tidak ada.
bool readMv(float& mv) {
#if EDA_ADC_PIN >= 0
  uint32_t s = 0; for (int i = 0; i < 4; i++) s += analogReadMilliVolts(EDA_ADC_PIN);
  mv = s / 4.0f; return true;
#else
  if (!i2c::take(30)) return false;
  // single-shot, AIN0 vs GND, PGA +-4,096 V, 128 SPS, komparator mati
  Wire.beginTransmission(EDA_ADS_ADDR); Wire.write(0x01); Wire.write(0xC3); Wire.write(0x83);
  bool ok = Wire.endTransmission() == 0;
  i2c::give();
  if (!ok) return false;
  vTaskDelay(pdMS_TO_TICKS(9));
  if (!i2c::take(30)) return false;
  Wire.beginTransmission(EDA_ADS_ADDR); Wire.write(0x00);
  ok = Wire.endTransmission(false) == 0 && Wire.requestFrom((int)EDA_ADS_ADDR, 2) == 2;
  int16_t raw = 0; if (ok) { raw = (int16_t)((Wire.read() << 8) | Wire.read()); }
  i2c::give();
  if (!ok) return false;
  mv = raw * 0.125f;                       // 125 uV / LSB pada +-4,096 V
  return mv > -50;
#endif
}

// Rumus Grove GSR -> konduktansi (uS). 0 = tidak menempel / di luar rentang.
float toMicroSiemens(float mv, uint16_t& adc10) {
  float a = mv / EDA_VCC_MV * 1023.0f; if (a < 0) a = 0;
  adc10 = (uint16_t)a;
  if (a >= 511.0f) return 0;
  float ohm = (1024.0f + 2.0f * a) * 10000.0f / (512.0f - a);
  return ohm > 0 ? 1e6f / ohm : 0;
}

void task(void*) {
  uint32_t lastEnd = 0, startMs = 0, contactMs = 0, firstAt = millis() + 20000;
  float fast = 0, tonic = 0; bool inPeak = false; uint32_t scr = 0;
  bool active = false;
  for (;;) {
    uint32_t now = millis();
    if (!active) {
      bool due = now > firstAt && (!lastEnd || now - lastEnd >= EDA_INTERVAL_MIN * 60000UL);
      if (due || d.reqNow || (d.stay && now - lastEnd > 5000)) {
        d.reqNow = false; active = true; d.measuring = true;
        startMs = now; contactMs = 0; fast = tonic = 0; inPeak = false; scr = 0;
      } else { vTaskDelay(pdMS_TO_TICKS(250)); continue; }
    }
    float mv; uint16_t a10 = 0;
    if (readMv(mv)) {
      float us = toMicroSiemens(mv, a10);
      d.adc = a10;
      bool on = us > EDA_CONTACT_US; d.contact = on;
      if (on) {
        if (!fast) fast = tonic = us;
        fast  += (us - fast)  * 0.35f;               // ~1 Hz low-pass
        tonic += (us - tonic) * 0.01f;               // ~10 dtk : tonik
        float ph = fast - tonic;
        if (!inPeak && ph > EDA_SCR_US) { inPeak = true; scr++; }
        else if (inPeak && ph < EDA_SCR_US * 0.4f) inPeak = false;
        contactMs += 1000 / EDA_HZ;
        d.us = fast; d.scl = tonic;
      }
    }
    uint32_t el = now - startMs;
    bool stop = d.stay ? el > EDA_STAY_MAX_S * 1000UL : el > EDA_WINDOW_S * 1000UL;
    if (!d.stay && el > 15000 && contactMs == 0) stop = true;          // tidak menempel sama sekali -> batal
    if (stop) {
      if (contactMs >= 20000) {                                          // butuh >= 20 dtk kontak agar berarti
        float rate = scr * 60000.0f / contactMs;
        d.scrPerMin = rate;
        d.stress = rate < 2 ? 0 : (rate <= 5 ? 1 : 2);
        d.at = millis();
      }
      active = false; d.measuring = false; d.contact = false; lastEnd = millis();
    }
    vTaskDelay(pdMS_TO_TICKS(1000 / EDA_HZ));
  }
}
}  // namespace

inline void begin() {
#if EDA_ADC_PIN >= 0
  pinMode(EDA_ADC_PIN, INPUT);
  d.has = true;
#else
  if (i2c::take(100)) { Wire.beginTransmission(EDA_ADS_ADDR); d.has = Wire.endTransmission() == 0; i2c::give(); }
#endif
  Serial.printf("# sensor: EDA/GSR %s\n", d.has ? "ok" : "-- (ADS1115 0x48 tidak ada)");
  if (d.has) xTaskCreate(task, "eda", 3072, nullptr, 2, nullptr);
}
}  // namespace eda
