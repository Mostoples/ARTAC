// Pengolah sinyal MAX30102 (HR + SpO2) untuk EspCam. Diadaptasi dari Scentra1 (testing/v2).
//   - Sampel 25 Hz (MAX30102: 100 sps, rata-rata 4). Waktu dihitung dari JUMLAH SAMPEL, bukan millis(),
//     jadi loop yang sesekali tersendat (WiFi/kamera) tidak merusak interval denyut.
//   - IR -> bandpass 0,5-4 Hz -> deteksi puncak dengan refraktori adaptif.
//   - HR  = jumlah denyut dalam 15 dtk x 4. Jendela baru mulai setelah sinyal periodik (autokorelasi).
//   - HRV = RMSSD, SDNN, pNN50 dari selang antar denyut (IBI) dalam jendela yang sama.
//   - SpO2 = algoritma Maxim (rasio-rasio) + gerbang perfusi + EMA + hook kalibrasi linear.
// Tidak bergantung pada Arduino.h kecuali lewat spo2_algorithm.h.
#pragma once
#include <stdint.h>
#include <math.h>
#include "spo2_algorithm.h"

#ifndef PPG_AMBANG_JARI
#define PPG_AMBANG_JARI 30000
#endif

// Kalibrasi SpO2 per alat: SpO2 = A * mentah + B (1,0 / 0,0 = tanpa koreksi). Isi dari pembanding oksimeter.
#define PPG_SPO2_CAL_A 1.0f
#define PPG_SPO2_CAL_B 0.0f

// Penentu kecepatan muncul HR/HRV (satuan sampel 25 Hz / jumlah denyut)
#ifndef PPG_AC_MIN
#define PPG_AC_MIN 60         // sampel minimal sebelum periodisitas dinilai (60 = 2,4 dtk; penuh 100 = 4 dtk)
#endif
#ifndef PPG_LOCK_SAMP
#define PPG_LOCK_SAMP 12      // sinyal harus periodik selama ini sebelum HR dipercaya (12 = 0,5 dtk)
#endif
#ifndef PPG_HRV_BEATS
#define PPG_HRV_BEATS 6       // denyut minimal untuk HRV (lebih sedikit = lebih cepat tapi lebih kasar)
#endif
#ifndef PPG_HRV_NG
#define PPG_HRV_NG 5          // selang (IBI) valid minimal
#endif
#ifndef PPG_HRV_PAIRS
#define PPG_HRV_PAIRS 3       // pasangan IBI berurutan minimal (RMSSD)
#endif

class PpgProc {
 public:
  void reset() {
    jari_ = false; lowStreak = 0; filled = 0; sampN = 0;
    for (int i = 0; i < N; i++) irBuf[i] = redBuf[i] = 0;
    hpPrev = irPrev = lp = 0; acIdx = acFilled = 0; corr = 0; pi100 = 0;
    bP1 = bP2 = bEnv = 0; beatN = 0; beatLock = false; goodSince = 0; lastBeat = 0; beatStart = 0;
    hrOk = false; hrVal = 0; hrvOk = false; spo2EMA = 0; spo2Init = false; nextHrCalc = nextSpo2 = 0;
  }

  // Satu sampel (25 Hz). Panggil berurutan untuk semua sampel FIFO.
  void push(uint32_t red, uint32_t ir) {
    bool fs = ir >= (uint32_t)PPG_AMBANG_JARI;
    if (!jari_) { if (!fs) return; jari_ = true; lowStreak = 0; }    // jari baru: mulai dari keadaan bersih
    for (int i = 1; i < N; i++) { irBuf[i - 1] = irBuf[i]; redBuf[i - 1] = redBuf[i]; }
    redBuf[N - 1] = red; irBuf[N - 1] = ir;
    if (fs) { lowStreak = 0; if (filled < N) filled++; }
    else if (++lowStreak >= LOW_LIMIT) { reset(); return; }          // jari lepas (debounce 0,6 dtk)

    // bandpass: high-pass 0,5 Hz (selisih) lalu low-pass 4 Hz (EMA)
    float hp = HP_A * (hpPrev + (float)ir - irPrev);
    hpPrev = hp; irPrev = (float)ir;
    lp += LP_A * (hp - lp);
    sampN++;
    if (fs) { detectBeat(lp); acBuf[acIdx] = lp; acIdx = (acIdx + 1) % N; if (acFilled < N) acFilled++; }
    else { bP1 = bP2 = 0; acFilled = 0; }

    pi100 = calcPI();
    if (fs && acFilled >= PPG_AC_MIN && sampN >= nextHrCalc) { nextHrCalc = sampN + 17; corr = autoCorr(); }   // ~700 ms
    updateHR();
    if (filled >= N && sampN >= nextSpo2) { nextSpo2 = sampN + 12; updateSpO2(); }                    // ~500 ms
  }

  bool jari() const { return jari_; }
  int  hr()   const { return hrOk ? hrVal : -1; }                    // -1 = belum ada
  int  spo2() const { return (spo2Init && pi100 >= PI_MIN_SPO2) ? (int)(spo2EMA + 0.5f) : -1; }
  // HRV (ms / %); -1 = belum ada (butuh >= 6 denyut valid dalam jendela)
  int  rmssd() const { return hrvOk ? (int)(hrvRMSSD + 0.5f) : -1; }
  int  sdnn()  const { return hrvOk ? (int)(hrvSDNN + 0.5f) : -1; }
  int  pnn50() const { return hrvOk ? (int)(hrvPNN50 + 0.5f) : -1; }
  int  pi()   const { return pi100; }                                // perfusi x100 (diagnosis)
  int  korelasi() const { return (int)(corr * 100); }                // periodisitas 0..100 (diagnosis)

 private:
  static const int N = 100;                  // 4 dtk @ 25 Hz
  static const int LOW_LIMIT = 15;
  static const int BEAT_WIN = 375;           // 15 dtk
  static const int BEAT_SETTLE = 38;         // 1,5 dtk pertama diabaikan (filter menyetel)
  static const int HR_MIN = 40, HR_MAX = 180, PI_MIN_SPO2 = 35;
  static constexpr float HP_A = 0.88f, LP_A = 0.63f, SPO2_ALPHA = 0.20f;

  bool jari_ = false;
  uint16_t lowStreak = 0, filled = 0;
  uint32_t sampN = 0, nextHrCalc = 0, nextSpo2 = 0;
  uint32_t irBuf[N], redBuf[N];
  float hpPrev = 0, irPrev = 0, lp = 0;
  float acBuf[N]; int acIdx = 0, acFilled = 0; float corr = 0; int pi100 = 0;
  // deteksi denyut (satuan = sampel)
  float bP1 = 0, bP2 = 0, bEnv = 0, beatP[64]; uint8_t beatN = 0;
  bool beatLock = false; uint32_t goodSince = 0, lastBeat = 0, beatStart = 0;
  bool hrOk = false; int hrVal = 0;
  float hrvRMSSD = 0, hrvSDNN = 0, hrvPNN50 = 0; bool hrvOk = false; uint32_t nextHrv = 0;
  float spo2EMA = 0; bool spo2Init = false;

  // Perfusi x100 = (maks-min)/rata-rata IR. Kekuatan denyut; 0 bila belum ada jari.
  int calcPI() const {
    uint32_t mn = 0xFFFFFFFF, mx = 0; uint64_t sum = 0;
    for (int i = 0; i < N; i++) { uint32_t v = irBuf[i]; if (v < mn) mn = v; if (v > mx) mx = v; sum += v; }
    uint32_t dc = (uint32_t)(sum / N);
    if (dc < (uint32_t)PPG_AMBANG_JARI) return 0;
    uint64_t p = (uint64_t)(mx - mn) * 10000ULL / dc;
    return p > 2000 ? 2000 : (int)p;
  }

  // Refraktori adaptif: min 10 sampel (400 ms); setelah >=4 denyut, 65% median selang -> puncak ganda tak terhitung.
  uint32_t refractory() const {
    if (beatN < 4) return 10;
    float d[8]; uint8_t m = 0;
    for (uint8_t i = beatN - 1; i > 0 && m < 8; i--) d[m++] = beatP[i] - beatP[i - 1];
    for (uint8_t i = 1; i < m; i++) { float k = d[i]; int j = i - 1; while (j >= 0 && d[j] > k) { d[j + 1] = d[j]; j--; } d[j + 1] = k; }
    uint32_t r = (uint32_t)(0.65f * d[m / 2]);
    return r < 10 ? 10 : r;
  }

  // Puncak lokal pada bP1 (bP2 < bP1 >= x), cukup tinggi dibanding envelope, lewat masa refraktori.
  void detectBeat(float x) {
    float ax = fabsf(x);
    bEnv = ax > bEnv ? ax : bEnv * 0.96f;
    if (bP1 > bP2 && bP1 >= x && bP1 > 0.30f * bEnv && bP1 > 10.0f &&
        (lastBeat == 0 || sampN - lastBeat > refractory()) && sampN > beatStart + BEAT_SETTLE && beatN < 64) {
      float den = bP2 - 2.0f * bP1 + x, fr = 0;                       // interpolasi parabola -> posisi sub-sampel
      if (fabsf(den) > 1e-6f) fr = 0.5f * (bP2 - x) / den;
      fr = fr > 0.5f ? 0.5f : (fr < -0.5f ? -0.5f : fr);
      beatP[beatN++] = (float)(sampN - 1) + fr;
      lastBeat = sampN;
    }
    bP2 = bP1; bP1 = x;
  }

  // Korelasi-silang ternormalisasi tertinggi pada lag 8..38 sampel (39-187 bpm): kekuatan periodisitas 0..1.
  float autoCorr() const {
    float b[N], mean = 0, energy = 0;
    const int M = acFilled;                                            // jendela = sampel yang sudah terkumpul (maks 100)
    for (int i = 0; i < M; i++) { b[i] = acBuf[(acIdx - M + i + N) % N]; mean += b[i]; }
    mean /= M;
    for (int i = 0; i < M; i++) { b[i] -= mean; energy += b[i] * b[i]; }
    if (energy < 1e-3f) return 0;
    float best = 0;
    for (int L = 8; L <= 38; L++) {
      float s = 0, e1 = 0, e2 = 0;
      for (int n = L; n < M; n++) { s += b[n] * b[n - L]; e1 += b[n] * b[n]; e2 += b[n - L] * b[n - L]; }
      float c = s / (sqrtf(e1 * e2) + 1e-6f);
      if (c > best) best = c;
    }
    return best;
  }

  void updateHR() {
    uint8_t k = 0;                                                    // buang denyut lebih tua dari 15 dtk
    for (uint8_t i = 0; i < beatN; i++) if (sampN - (uint32_t)beatP[i] <= (uint32_t)BEAT_WIN) beatP[k++] = beatP[i];
    beatN = k;
    if (!beatLock) {                                                  // kunci: periodik & bukan artefak tekan
      bool good = corr >= 0.25f && pi100 >= 15 && pi100 < 1500;
      if (!good) goodSince = 0;
      else {
        if (!goodSince) goodSince = sampN;
        if (sampN - goodSince >= PPG_LOCK_SAMP) {
          // Periodisitas sudah terbukti untuk seluruh jendela autokorelasi: denyut di dalamnya langsung dipakai
          // (tidak dihitung ulang dari nol), yang lebih lama (artefak tekan jari) dibuang.
          beatLock = true;
          uint32_t dari = sampN > (uint32_t)acFilled ? sampN - acFilled : 0;
          beatStart = dari > (uint32_t)BEAT_SETTLE ? dari - BEAT_SETTLE : 0;
          k = 0;
          for (uint8_t i = 0; i < beatN; i++) if (beatP[i] >= (float)(beatStart + BEAT_SETTLE)) beatP[k++] = beatP[i];
          beatN = k;
        }
      }
      hrOk = false; hrvOk = false; return;
    }
    uint32_t el = sampN > beatStart + BEAT_SETTLE ? sampN - (beatStart + BEAT_SETTLE) : 0;
    bool full = el >= (uint32_t)BEAT_WIN;
    uint32_t win = full ? BEAT_WIN : el;
    hrOk = false;
    if (win >= 125 && k >= 5) {                                       // minimal 5 dtk & 5 denyut
      int bpm = full ? (int)k * 4 : (int)((uint32_t)k * 1500 / win);
      if (bpm >= HR_MIN && bpm <= HR_MAX) { hrVal = bpm; hrOk = true; }
    }
    if (sampN >= nextHrv) { nextHrv = sampN + 25; computeHRV(); }     // tiap ~1 dtk
  }

  // IBI = selisih posisi puncak berurutan x 40 ms. Selang di luar 300-1500 ms atau menyimpang >35% dari median
  // dibuang (artefak / denyut terlewat). RMSSD hanya memakai pasangan IBI yang BERURUTAN dan sama-sama valid.
  void computeHRV() {
    hrvOk = false;
    if (beatN < PPG_HRV_BEATS) return;
    float ibi[63], tmp[63]; int m = 0;
    for (uint8_t i = 1; i < beatN && m < 63; i++) ibi[m++] = (beatP[i] - beatP[i - 1]) * 40.0f;
    for (int i = 0; i < m; i++) tmp[i] = ibi[i];
    for (int i = 1; i < m; i++) { float k = tmp[i]; int j = i - 1; while (j >= 0 && tmp[j] > k) { tmp[j + 1] = tmp[j]; j--; } tmp[j + 1] = k; }
    float med = tmp[m / 2];
    bool good[63]; int ng = 0; double sum = 0;
    for (int i = 0; i < m; i++) {
      good[i] = ibi[i] >= 300.0f && ibi[i] <= 1500.0f && fabsf(ibi[i] - med) <= 0.35f * med;
      if (good[i]) { ng++; sum += ibi[i]; }
    }
    if (ng < PPG_HRV_NG) return;
    double mean = sum / ng, var = 0;
    for (int i = 0; i < m; i++) if (good[i]) var += (ibi[i] - mean) * (ibi[i] - mean);
    double sq = 0; int pairs = 0, over50 = 0;
    for (int i = 1; i < m; i++) if (good[i] && good[i - 1]) {
      double d = ibi[i] - ibi[i - 1]; sq += d * d; pairs++; if (fabs(d) > 50.0) over50++;
    }
    if (pairs < PPG_HRV_PAIRS) return;
    hrvRMSSD = (float)sqrt(sq / pairs); hrvSDNN = (float)sqrt(var / (ng - 1)); hrvPNN50 = 100.0f * over50 / pairs; hrvOk = true;
  }

  void updateSpO2() {
    int32_t spo2, hrM; int8_t vS, vH;
    maxim_heart_rate_and_oxygen_saturation(irBuf, N, redBuf, &spo2, &vS, &hrM, &vH);   // HR Maxim tidak dipakai
    if (vS && spo2 >= 80 && spo2 <= 100 && pi100 >= PI_MIN_SPO2) {
      float cal = PPG_SPO2_CAL_A * (float)spo2 + PPG_SPO2_CAL_B;
      if (cal > 100.0f) cal = 100.0f;
      if (!spo2Init) { spo2EMA = cal; spo2Init = true; } else spo2EMA += SPO2_ALPHA * (cal - spo2EMA);
    }
  }
};
