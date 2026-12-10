// DFPlayer Mini tanpa library: bingkai serial 10 byte, 9600 8N1, hanya dikirim (tidak membaca balasan).
// Kabel: CYD "RX" (GPIO3) -> resistor 1 kOhm -> DFPlayer RX. BUSY (opsional) -> IO35 + pull-up 10 kOhm ke 3V3.
// GPIO3 juga jalur RX USB-serial (CH340): saat upload USB, data upload ikut sampai ke DFPlayer (aman, abaikan).
#include "audio.h"
#include <Arduino.h>
#include <Preferences.h>
#include "ui.h"

#define AUDIO_TX_PIN    3
#define AUDIO_BUSY_PIN  35      // -1 bila BUSY tidak disambung
#define AUDIO_VOL_AWAL  22      // 0..30; di atas ±25 suara mulai pecah
#define SIAP_MS         1500    // DFPlayer butuh ±1,5 dtk setelah daya masuk sebelum menerima perintah
#define JEDA_CMD_MS     60      // jarak antarperintah
#define ANTRE           6

static HardwareSerial &df = Serial2;
static Preferences pref;
static uint8_t vol = AUDIO_VOL_AWAL;
static uint32_t tMulai = 0, tKirim = 0, jeda = JEDA_CMD_MS;
static bool siap = false;
static audio_klip_t nanti = (audio_klip_t)0;   // klip tertunda (audio_play_nanti)
static uint32_t tNanti = 0;

struct Cmd { uint8_t c, p1, p2; };
static Cmd antre[ANTRE];
static uint8_t qh = 0, qn = 0;

static void tambah(uint8_t c, uint8_t p1, uint8_t p2) {
  if (qn == ANTRE) { qh = (qh + 1) % ANTRE; qn--; }   // penuh: buang yang paling lama
  antre[(qh + qn) % ANTRE] = {c, p1, p2};
  qn++;
}

static void kirim(const Cmd &m) {
  uint8_t b[10] = {0x7E, 0xFF, 0x06, m.c, 0x00, m.p1, m.p2, 0, 0, 0xEF};
  uint16_t sum = 0;
  for (int i = 1; i < 7; i++) sum += b[i];
  sum = (uint16_t)(0 - sum);
  b[7] = sum >> 8; b[8] = sum & 0xFF;
  df.write(b, sizeof b);
}

void audio_init(void) {
  pref.begin("audio", false);
  vol = min<uint8_t>(30, pref.getUChar("vol", AUDIO_VOL_AWAL));
  df.begin(9600, SERIAL_8N1, -1, AUDIO_TX_PIN);       // hanya TX; UART0 (Serial) tetap tidak dipakai
  if (AUDIO_BUSY_PIN >= 0) pinMode(AUDIO_BUSY_PIN, INPUT);
  tMulai = millis();
}

void audio_tick(void) {
  uint32_t now = millis();
  if (nanti && (int32_t)(now - tNanti) >= 0) { audio_klip_t k = nanti; nanti = (audio_klip_t)0; audio_play(k); }
  if (!siap) {
    if (now - tMulai < SIAP_MS) return;
    siap = true;
    // urutan awal di depan antrean: sumber microSD, EQ normal, volume
    Cmd awal[3] = {{0x09, 0, 2}, {0x07, 0, 0}, {0x06, 0, vol}};
    Cmd lama[ANTRE]; uint8_t n = qn;
    for (uint8_t i = 0; i < n; i++) lama[i] = antre[(qh + i) % ANTRE];
    qh = 0; qn = 0;
    for (auto &a : awal) tambah(a.c, a.p1, a.p2);
    for (uint8_t i = n > ANTRE - 3 ? n - (ANTRE - 3) : 0; i < n; i++) tambah(lama[i].c, lama[i].p1, lama[i].p2);
    tKirim = now;
    return;
  }
  if (!qn || now - tKirim < jeda) return;
  kirim(antre[qh]);
  tKirim = now;
  jeda = antre[qh].c == 0x09 ? 250 : JEDA_CMD_MS;     // setelah pilih sumber, DFPlayer perlu waktu lebih lama
  qh = (qh + 1) % ANTRE; qn--;
}

void audio_play(audio_klip_t k) {
  if (k < 1 || k > AU_JUMLAH) return;
  uint8_t folder = ui_state()->lang_id ? 2 : 1;
  tambah(0x0F, folder, (uint8_t)k);                   // putar /<folder>/<k>.mp3 (memotong klip yang sedang main)
}

void audio_play_nanti(audio_klip_t k, uint32_t ms) { nanti = k; tNanti = millis() + ms; }

void audio_stop(void) { nanti = (audio_klip_t)0; tambah(0x16, 0, 0); }

void audio_volume(uint8_t v) {
  vol = min<uint8_t>(30, v);
  pref.putUChar("vol", vol);
  tambah(0x06, 0, vol);
}

uint8_t audio_get_volume(void) { return vol; }

bool audio_busy(void) { return AUDIO_BUSY_PIN >= 0 && digitalRead(AUDIO_BUSY_PIN) == LOW; }
