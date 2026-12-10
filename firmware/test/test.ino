/*
 *  ARTA-C - TES 1 SERVO (MG90S) DENGAN TOMBOL BOOT
 *  -----------------------------------------------------------------------
 *  - Saat menyala  : servo langsung ke 20 derajat.
 *  - Tekan BOOT    : servo berputar terus 20 -> 160 -> 20 derajat.
 *  - Tekan BOOT lagi : putaran berhenti, servo kembali ke 20 derajat.
 *
 *  Library : "ESP32Servo"
 *  Board   : ESP32C3 Dev Module (USB CDC On Boot: Enabled)
 *  Pin     : C3  -> servo GPIO4,  BOOT = GPIO9
 *            CYD -> servo GPIO27, BOOT = GPIO0 (board "ESP32 Dev Module")
 *  Daya    : servo pakai catu terpisah 5-6 V, GND disatukan dengan C3.
 */
#include <ESP32Servo.h>

#if CONFIG_IDF_TARGET_ESP32C3
const int PIN_SERVO = 4;
const int PIN_BOOT  = 9;                    // aktif LOW (ditekan = LOW)
#else
const int PIN_SERVO = 27;                   // CYD: 27 vertical, 22 horizontal
const int PIN_BOOT  = 0;
#endif

// 500 us = 0 derajat, 2400 us = 180 derajat.
// Kalau servo berdengung/panas di ujung, persempit ke 600 dan 2300.
const int SERVO_MIN_US = 500;
const int SERVO_MAX_US = 2400;

const int SUDUT_MIN = 20;                  // batas bawah putaran (derajat)
const int SUDUT_MAX = 160;                 // batas atas putaran (derajat)

const uint32_t JEDA_LANGKAH_MS = 12;        // jeda per derajat, besar = pelan
const uint32_t DEBOUNCE_MS     = 30;

Servo servo;

bool berputar = false;
int  sudut    = SUDUT_MIN;
int  arah     = 1;                          // +1 menuju SUDUT_MAX, -1 menuju SUDUT_MIN

void tulisSudut(int deg) {
  servo.writeMicroseconds(map(deg, 0, 180, SERVO_MIN_US, SERVO_MAX_US));
}

// true satu kali setiap tombol BOOT ditekan.
bool bootDitekan() {
  static bool bacaanLalu = HIGH, stabil = HIGH;
  static uint32_t waktuUbah = 0;

  bool bacaan = digitalRead(PIN_BOOT);
  if (bacaan != bacaanLalu) {
    bacaanLalu = bacaan;
    waktuUbah = millis();
  }
  if (millis() - waktuUbah >= DEBOUNCE_MS && bacaan != stabil) {
    stabil = bacaan;
    return stabil == LOW;
  }
  return false;
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_BOOT, INPUT_PULLUP);

  ESP32PWM::allocateTimer(0);
  servo.setPeriodHertz(50);
  servo.attach(PIN_SERVO, SERVO_MIN_US, SERVO_MAX_US);
  tulisSudut(SUDUT_MIN);                    // langsung ke 20 derajat

  delay(1500);                              // beri waktu Serial USB tersambung
  Serial.println("\n=== TES SERVO ===");
  Serial.println("Servo di 20 derajat. Tekan BOOT untuk mulai/berhenti.");
}

void loop() {
  static uint32_t langkahTerakhir = 0;

  if (bootDitekan()) {
    berputar = !berputar;
    if (berputar) {
      arah = 1;
      Serial.println("Mulai berputar 20 <-> 160");
    } else {
      sudut = SUDUT_MIN;
      tulisSudut(sudut);
      Serial.println("Berhenti, kembali ke 20 derajat");
    }
  }

  if (berputar && millis() - langkahTerakhir >= JEDA_LANGKAH_MS) {
    langkahTerakhir = millis();
    sudut += arah;
    tulisSudut(sudut);
    if (sudut >= SUDUT_MAX) arah = -1;
    if (sudut <= SUDUT_MIN) arah = 1;
  }
}
