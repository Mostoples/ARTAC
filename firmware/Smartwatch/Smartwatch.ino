/*
 * ============================================================================
 *  ARTA-C  -  SMARTWATCH PENDAMPING SMART MEDICINE BOX (TBC)
 *  Board  : ESP32-C6 + layar sentuh 1.69" (ST7789 240x280, touch CST816)
 *  Tema   : "Black & Gold" - mewah, elegan, kontras tinggi, ramah lansia
 * ----------------------------------------------------------------------------
 *  Library (Library Manager):
 *    - GFX Library for Arduino (moononournation)  v1.6.x
 *    (font Free* sudah disertakan di folder sketch)
 *  Core    : esp32 by Espressif v3.x  -> Board: "ESP32C6 Dev Module"
 *            Partition: Default (LittleFS dipakai untuk antrean offline)
 *
 *  FITUR (sesuai spesifikasi_fitur_smartwatch_tbc.md)
 *   A. Alarm haptik bertingkat  : T-0 lembut, T+10 urgent, T+20 eskalasi PMO
 *   B. Proximity alert          : kotak obat tertinggal (BLE RSSI), tombol
 *                                 "Obat Dibawa Manual"
 *   C. Anti dosis ganda         : kotak terbuka <12 jam dari dosis terakhir
 *                                 -> layar merah "BAHAYA"
 *   D. Biometrik + Quick Symptom Logger 1-tap
 *   E. SOS (konfirmasi + hitung mundur otomatis) & pengingat
 *   F. Kesehatan mental : EDA/GSR (indikasi stres, eda.h) + skala kesepian
 *                         UCLA-3 (3 butir, skor 3-9, >=6 kesepian) tiap 7 hari
 *   UI : 4 layar geser (Utama / Keluhan 2x2 / Biometrik & SOS / Perasaan)
 *   Offline-first : jadwal & status di NVS (Preferences), log keluhan/event
 *                   di LittleFS lalu di-sync otomatis saat WiFi tersedia.
 *
 *  PROTOKOL BLE KOTAK OBAT (advertising, tanpa pairing):
 *    Nama perangkat   : "SmartMedBox"
 *    Manufacturer data: [0xFF,0xFF, counter]  -> counter naik 1 tiap kotak
 *                       dibuka/obat diambil (jam mendeteksi perubahan counter)
 *
 *  UJI TANPA HARDWARE LAIN - perintah Serial Monitor (115200):
 *    taken | open | near | far | auto | sos | sched HH:MM | day N
 *    time YYYY-MM-DD HH:MM:SS | untake | status | eda | sepi | sepi log
 * ============================================================================
 */

#include <Arduino_GFX_Library.h>
#include "FreeSerifBold24pt7b.h"
#include "FreeSerifBold18pt7b.h"
#include "FreeSansBold12pt7b.h"
#include "FreeSansBold9pt7b.h"
#include "AAFonts.h"
#include "splash_logo.h"
#include <Wire.h>
#include "battery.h"
#include "vitals.h"
#include "eda.h"
#include <Preferences.h>
#include <LittleFS.h>
#include <WiFi.h>
#include "arta_config.h"
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <BLEDevice.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>
#include <time.h>
#include <esp_partition.h>
#include <sys/time.h>

// ---- tipe (di atas agar prototipe otomatis Arduino valid) ----
enum HapticMode : uint8_t { H_NONE, H_GENTLE, H_URGENT, H_DANGER, H_ONESHOT_PROX, H_ONESHOT_OK, H_ONESHOT_TAP };
enum Gesture : uint8_t { G_NONE, G_TAP, G_LEFT, G_RIGHT };
struct TouchEv { Gesture g; int x, y; };
struct Rc { int x, y, w, h; };

// ============================================================================
//  KONFIGURASI  (sesuaikan dengan board/jaringan Anda)
// ============================================================================

// ---- Pin (!!! PERIKSA terhadap skematik board Waveshare ESP32-C6 1.69" Anda) ----
#define PIN_LCD_MOSI   2
#define PIN_LCD_SCLK   1
#define PIN_LCD_CS     5
#define PIN_LCD_DC     3
#define PIN_LCD_RST    4
#define PIN_LCD_BL     6
#define PIN_TP_SDA     8
#define PIN_TP_SCL     7
#define PIN_TP_RST    -1      // -1 = tidak dipakai
#define PIN_BAT_EN    15      // tahan daya baterai (HIGH di awal setup)
#define PIN_BTN_BOOT   9      // tombol BOOT = ganti halaman
#define PIN_BTN_PWR   18      // tombol PWR (aktif LOW): klik = layar mati/nyala, tahan = matikan ESP
#define PWR_HOLD_MS  3000     // lama tahan untuk mematikan
#define PIN_HAPTIC    -1      // pin driver motor getar / buzzer (-1 = tidak ada)
#define HAPTIC_ACTIVE_HIGH 1

// ---- Identitas & server ----
static const char* PATIENT_ID = ARTA_PATIENT_ID;
static const char* WIFI_SSID  = strcmp(ARTA_WIFI_SSID, "GANTI_SSID") ? ARTA_WIFI_SSID : "";   // dari arta_config.h (WiFi sama dgn Layar & C3); kosong = offline
static const char* WIFI_PASS  = ARTA_WIFI_PASS;
static const char* API_URL    = "";            // contoh: "https://api.example.com/watch"
// Firebase Realtime Database (REST). Kosong = tidak dikirim. Samakan dengan Layar.ino.
static const char* FIREBASE_URL  = ARTA_FIREBASE_URL;
static const char* FIREBASE_AUTH = ARTA_FIREBASE_AUTH;
static const char* BOX_NAME   = "SmartMedBox"; // nama BLE kotak obat

// ---- Aturan klinis (sesuai spesifikasi) ----
#define ALARM_URGENT_MIN       10   // T+10 : getar urgent
#define ALARM_ESCALATE_MIN     20   // T+20 : eskalasi ke PMO
#define ALARM_WINDOW_MIN       60   // setelah ini dosis dianggap terlewat
#define PROX_LEAD_MIN          60   // peringatan kotak tertinggal: 1 jam sebelum jadwal
#define RSSI_FAR_DBM          -80   // lebih lemah dari ini ~ > 15 m
#define BOX_LOST_MS         15000   // tidak terdengar > 15 dtk = putus
#define DOUBLE_DOSE_HOURS      12
#define SOS_COUNTDOWN_S         5
#define DEMO_EDA                1   // 1 = EDA dummy bergerak (rentang normal) selama sensor GSR belum terpasang
#define DEMO_VITALS             0   // 1 = nilai biometrik & langkah simulasi (untuk uji tanpa sensor)
#define TEMP_OFFSET_C         0.0f  // koreksi suhu kulit -> perkiraan suhu tubuh (kalibrasi dengan termometer)
// ---- Profil pasien untuk hitung aktivitas (ubah lewat serial: "profile BB TB") ----
#define USER_WEIGHT_KG       60.0f  // berat badan default
#define USER_HEIGHT_CM      165.0f  // tinggi badan default
#define STEP_GOAL             6000  // target langkah harian (ringan, aman untuk pasien TBC)

// ---- Tampilan ----
#define BRIGHT_NORM       204   // 80% dari 255
#define BRIGHT_DIM         60
#define SCREEN_DIM_MS      12000
#define SCREEN_OFF_MS      25000

// ============================================================================
//  WARNA (RGB565) - palet Black & Gold
// ============================================================================
#define C565(r,g,b) ((uint16_t)((((r)&0xF8)<<8)|(((g)&0xFC)<<3)|((b)>>3)))
static const uint16_t COL_BG      = C565(0,0,0);
static const uint16_t COL_GOLD    = C565(60,150,255);
static const uint16_t COL_GOLD_D  = C565(20,70,140);
static const uint16_t COL_IVORY   = C565(250,246,232);
static const uint16_t COL_GREY    = C565(152,152,158);
static const uint16_t COL_GREEN   = C565(48,209,88);
static const uint16_t COL_GREEN_D = C565(10,60,35);
static const uint16_t COL_RED     = C565(255,69,58);
static const uint16_t COL_RED_D   = C565(70,0,6);
static const uint16_t COL_AMBER   = C565(255,159,10);
static const uint16_t COL_PANEL   = C565(28,28,30);
static const uint16_t COL_LINE    = C565(58,58,60);
static const uint16_t COL_CYAN    = C565(100,210,255);
static const uint16_t COL_CYAN_D  = C565(14,58,72);
static const uint16_t COL_CARD    = C565(28,28,30);
static const uint16_t COL_CARD2   = C565(58,58,60);
static const uint16_t COL_TXT     = C565(255,255,255);
static const uint16_t COL_SUB     = C565(152,152,158);
static const uint16_t COL_ORANGE  = C565(255,159,10);
static const uint16_t COL_BLUE    = C565(10,132,255);
static const uint16_t COL_AGREEN  = C565(48,209,88);
static const uint16_t COL_ARED    = C565(255,69,58);
static const uint16_t T_RED       = C565(64,16,18);
static const uint16_t T_GREEN     = C565(10,52,22);
static const uint16_t T_BLUE      = C565(8,34,66);

// ============================================================================
//  DISPLAY
// ============================================================================
static Arduino_DataBus* bus = new Arduino_ESP32SPI(PIN_LCD_DC, PIN_LCD_CS, PIN_LCD_SCLK, PIN_LCD_MOSI, GFX_NOT_DEFINED);
static Arduino_GFX* gfx = new Arduino_ST7789(bus, PIN_LCD_RST, 0 /*rot*/, true /*IPS*/, 240, 280, 0, 20, 0, 20);
#define SW 240
#define SH 280

// ============================================================================
//  STATE
// ============================================================================
Preferences prefs;

// jadwal & terapi
static float    userKg = USER_WEIGHT_KG, userCm = USER_HEIGHT_CM;
static uint16_t sched[3] = {7 * 60, 0, 0};    // menit sejak 00:00
static uint8_t  schedN   = 1;
static time_t   lastTaken = 0, installT = 0, startDay = 0, carryFor = 0, escFor = 0, missedFor = 0;
static uint16_t totalDays = 180;

// waktu dosis
static time_t activeDose = 0, nextDose = 0;

// kotak obat (BLE)
static volatile uint32_t boxLastSeen = 0;
static volatile int      boxRssi = -127;
static volatile int      boxCounter = -1;
static volatile bool     boxEvent = false;
static int  simProx = -1;                      // -1 auto, 0 dekat, 1 jauh (uji serial)
static uint32_t bootMs = 0;
static time_t lastProxAlert = 0;

// biometrik
static int   hr = -1, spo2 = -1;
static float tempC = -1;
static float edaUs = -1; static int stressLvl = -1;   // EDA: konduktansi kulit & tingkat stres (-1 = belum ada)
// Skala kesepian UCLA-3 (Hughes dkk. 2004): 3 butir, jawaban 1-3, skor 3-9, >= 6 = kesepian (Steptoe dkk. 2013)
#define LONELY_EVERY_DAYS   7
#define LONELY_CUTOFF       6
static int8_t lonScore = -1; static time_t lonAt = 0, lonSnooze = 0;
static uint8_t qIdx = 0, qAns[3] = {0};

// UI
enum Overlay : uint8_t { OV_NONE, OV_TOAST, OV_QUIZ, OV_TAKEN, OV_PROX, OV_ALARM, OV_SOS, OV_DANGER };
static Overlay ov = OV_NONE;
#define NPAGE 4
static uint8_t page = 0;                       // 0 utama, 1 keluhan, 2 vital+SOS, 3 perasaan (EDA + kesepian)
static bool    fullRedraw = true;
static uint32_t ovSince = 0, ovAux = 0;
static char    toastMsg[32] = "";
static uint16_t toastCol = 0;
static int     toastSym = -1;
static char    toastSub[28] = "";
static uint32_t alarmHiddenUntil = 0, hapticMuteUntil = 0;
static uint32_t lastTouchMs = 0;
static bool    screenOn = true, screenDim = false;
static time_t  dangerTakenAt = 0;

// ============================================================================
//  UTIL WAKTU
// ============================================================================
static bool timeValid() { return time(nullptr) > 1700000000; }

static void setClock(time_t t) {
  struct timeval tv = {t, 0};
  settimeofday(&tv, nullptr);
}

static time_t compileTime() {
  static const char* mon = "JanFebMarAprMayJunJulAugSepOctNovDec";
  char m[4] = {0}; int d, y, H, M, S;
  sscanf(__DATE__, "%3s %d %d", m, &d, &y);
  sscanf(__TIME__, "%d:%d:%d", &H, &M, &S);
  struct tm t = {};
  t.tm_year = y - 1900; t.tm_mon = (strstr(mon, m) - mon) / 3; t.tm_mday = d;
  t.tm_hour = H; t.tm_min = M; t.tm_sec = S; t.tm_isdst = 0;
  return mktime(&t);
}

static void isoNow(char* out, size_t n, time_t t = 0) {
  if (!t) t = time(nullptr);
  struct tm lt; localtime_r(&t, &lt);
  strftime(out, n, "%Y-%m-%dT%H:%M:%S+07:00", &lt);
}

static const char* HARI[]  = {"Minggu","Senin","Selasa","Rabu","Kamis","Jumat","Sabtu"};
static const char* BULAN[] = {"Jan","Feb","Mar","Apr","Mei","Jun","Jul","Agu","Sep","Okt","Nov","Des"};

// ============================================================================
//  PENYIMPANAN (Offline-first)
// ============================================================================
static void loadState() {
  prefs.begin("tbcwatch", false);
  schedN    = prefs.getUChar("n", 1);
  if (schedN < 1 || schedN > 3) schedN = 1;
  for (int i = 0; i < 3; i++) { char k[4]; snprintf(k, 4, "s%d", i); sched[i] = prefs.getUShort(k, i == 0 ? 420 : 0); }
  totalDays = prefs.getUShort("tot", 180);
  lastTaken = (time_t)prefs.getLong64("lt", 0);
  installT  = (time_t)prefs.getLong64("inst", 0);
  startDay  = (time_t)prefs.getLong64("start", 0);
  carryFor  = (time_t)prefs.getLong64("carry", 0);
  escFor    = (time_t)prefs.getLong64("esc", 0);
  missedFor = (time_t)prefs.getLong64("miss", 0);
  userKg = prefs.getFloat("kg", USER_WEIGHT_KG); userCm = prefs.getFloat("cm", USER_HEIGHT_CM);
  lonScore = prefs.getChar("lon", -1); lonAt = (time_t)prefs.getLong64("lonT", 0);
}
static void saveSched() {
  prefs.putUChar("n", schedN);
  for (int i = 0; i < 3; i++) { char k[4]; snprintf(k, 4, "s%d", i); prefs.putUShort(k, sched[i]); }
}

// Antrean event offline (JSON lines) -------------------------------------------------
static void keluhanSave(const char* type, const char* v);
static void queueEvent(const char* type, const char* value) {
  // keluhan & SOS juga dikirim ke RTDB agar muncul di web (API_URL boleh kosong)
  if ((!strcmp(type, "symptom") && strcmp(value, "none")) || !strcmp(type, "sos")) keluhanSave(type, value);
  char ts[32]; isoNow(ts, sizeof ts);
  char line[200];
  snprintf(line, sizeof line, "{\"patient_id\":\"%s\",\"type\":\"%s\",\"value\":\"%s\",\"timestamp\":\"%s\"}",
           PATIENT_ID, type, value, ts);
  Serial.printf("[EVENT] %s\n", line);
  File f = LittleFS.open("/events.jsonl", FILE_APPEND);
  if (f) {
    if (f.size() > 6000) { f.close(); LittleFS.remove("/events.jsonl"); f = LittleFS.open("/events.jsonl", FILE_APPEND); }
    if (f) { f.println(line); f.close(); }
  }
}

static bool httpPost(const char* path, const String& body) {
  if (!API_URL[0] || WiFi.status() != WL_CONNECTED) return false;
  WiFiClientSecure cli; cli.setInsecure();     // TODO produksi: pasang sertifikat CA server
  HTTPClient http;
  String url = String(API_URL) + path;
  if (!http.begin(cli, url)) return false;
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(6000);
  int code = http.POST(body);
  http.end();
  return code >= 200 && code < 300;
}

// Kirim tanda vital ke Firebase RTDB -> /arta/<PATIENT_ID>/watch  (dibaca layar Arta-C Layar)
static bool fbPutWatch(const String& body) {
  if (!FIREBASE_URL[0] || WiFi.status() != WL_CONNECTED) return false;
  WiFiClientSecure cli; cli.setInsecure();
  HTTPClient http;
  String url = String(FIREBASE_URL) + "/arta/" + PATIENT_ID + "/watch.json";
  if (FIREBASE_AUTH[0]) url += String("?auth=") + FIREBASE_AUTH;
  if (!http.begin(cli, url)) return false;
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(5000);
  int code = http.PUT(body);
  http.end();
  return code >= 200 && code < 300;
}

// ---- Hasil kuesioner kesepian: disimpan permanen + dikirim ke RTDB /arta/<id>/lonely/<ts> ----
//   /lonely_hist.jsonl : riwayat lokal (tidak dihapus saat terkirim, dipangkas bila > 6 KB)
//   /lonely_out.jsonl  : antrean yang belum terkirim. Kunci = ts, jadi kirim ulang tidak menggandakan data.
static volatile bool lonFlushNow = false;
static void trimFile(const char* path, size_t maxBytes) {
  File f = LittleFS.open(path, FILE_READ);
  if (!f || f.size() <= maxBytes) { if (f) f.close(); return; }
  f.seek(f.size() - maxBytes / 2); f.readStringUntil('\n');            // buang baris terpotong
  String rest = f.readString(); f.close();
  File w = LittleFS.open(path, FILE_WRITE); if (w) { w.print(rest); w.close(); }
}
static bool lonelySave(time_t ts, int score, const uint8_t* q) {
  char line[96];
  snprintf(line, sizeof line, "{\"ts\":%ld,\"score\":%d,\"q1\":%d,\"q2\":%d,\"q3\":%d,\"lonely\":%s}",
           (long)ts, score, q[0], q[1], q[2], score >= LONELY_CUTOFF ? "true" : "false");
  bool ok = true;
  for (const char* path : {"/lonely_hist.jsonl", "/lonely_out.jsonl"}) {
    File f = LittleFS.open(path, FILE_APPEND);
    if (!f || f.println(line) == 0) ok = false;
    if (f) f.close();
  }
  trimFile("/lonely_hist.jsonl", 6000);
  Serial.printf("[SEPI] %s %s\n", ok ? "tersimpan" : "GAGAL simpan", line);
  return ok;
}
static bool fbPutPath(const String& path, const String& body) {
  if (!FIREBASE_URL[0] || WiFi.status() != WL_CONNECTED) return false;
  WiFiClientSecure cli; cli.setInsecure();
  HTTPClient http;
  String url = String(FIREBASE_URL) + "/arta/" + PATIENT_ID + path + ".json";
  if (FIREBASE_AUTH[0]) url += String("?auth=") + FIREBASE_AUTH;
  if (!http.begin(cli, url)) return false;
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(5000);
  int code = http.PUT(body);
  http.end();
  if (code < 200 || code >= 300) Serial.printf("[FB] PUT %s -> %d\n", path.c_str(), code);
  return code >= 200 && code < 300;
}
static int lonelyPending() {
  File f = LittleFS.open("/lonely_out.jsonl", FILE_READ); if (!f) return 0;
  int n = 0; while (f.available()) { String l = f.readStringUntil('\n'); if (l.length() > 5) n++; } f.close(); return n;
}
static void lonelyFlush() {
  if (!LittleFS.exists("/lonely_out.jsonl") || WiFi.status() != WL_CONNECTED) return;
  File f = LittleFS.open("/lonely_out.jsonl", FILE_READ); if (!f) return;
  String keep; int sent = 0, failed = 0;
  while (f.available()) {
    String l = f.readStringUntil('\n'); l.trim();
    if (l.length() < 5) continue;
    long ts = 0; int i = l.indexOf("\"ts\":"); if (i >= 0) ts = atol(l.c_str() + i + 5);
    if (ts > 0 && !failed && fbPutPath(String("/lonely/") + ts, l)) sent++;
    else { keep += l; keep += '\n'; failed++; }
  }
  f.close();
  if (!keep.length()) LittleFS.remove("/lonely_out.jsonl");
  else if (sent) { File w = LittleFS.open("/lonely_out.jsonl", FILE_WRITE); if (w) { w.print(keep); w.close(); } }
  if (sent || failed) Serial.printf("[SEPI] terkirim %d, tertunda %d\n", sent, failed);
}

// ---- Keluhan & SOS: antrean /keluhan_out.jsonl -> RTDB /arta/<id>/keluhan/<ts>_<n> ----
//   Dibaca web (halaman Keluhan). Kunci unik per kiriman, jadi kirim ulang tidak menggandakan.
//   Bila jam belum valid saat disimpan, ts=0 lalu diisi waktu kirim begitu jam sudah benar.
static volatile bool kelFlushNow = false;
static void keluhanSave(const char* type, const char* v) {
  static uint8_t seq = 0;
  char line[128];
  snprintf(line, sizeof line, "{\"ts\":%ld,\"n\":%u,\"type\":\"%s\",\"v\":\"%s\"}",
           timeValid() ? (long)time(nullptr) : 0L, (unsigned)(seq++ % 100), type, v);
  File f = LittleFS.open("/keluhan_out.jsonl", FILE_APPEND);
  if (f) { f.println(line); f.close(); }
  trimFile("/keluhan_out.jsonl", 4000);
  Serial.printf("[KELUHAN] antre %s\n", line);
  kelFlushNow = true;
}
static void keluhanFlush() {
  if (!LittleFS.exists("/keluhan_out.jsonl") || WiFi.status() != WL_CONNECTED) return;
  File f = LittleFS.open("/keluhan_out.jsonl", FILE_READ); if (!f) return;
  String keep; int sent = 0, failed = 0;
  while (f.available()) {
    String l = f.readStringUntil('\n'); l.trim();
    if (l.length() < 5) continue;
    long ts = 0; int i = l.indexOf("\"ts\":"); if (i >= 0) ts = atol(l.c_str() + i + 5);
    if (ts < 1600000000 && timeValid()) {                                    // isi waktu yang tertunda
      ts = (long)time(nullptr);
      l.replace("\"ts\":0,", String("\"ts\":") + ts + ",");
    }
    long n = 0; int j = l.indexOf("\"n\":"); if (j >= 0) n = atol(l.c_str() + j + 4);
    if (ts >= 1600000000 && !failed && fbPutPath(String("/keluhan/") + ts + "_" + n, l)) sent++;
    else { keep += l; keep += '\n'; failed++; }
  }
  f.close();
  if (!keep.length()) LittleFS.remove("/keluhan_out.jsonl");
  else { File w = LittleFS.open("/keluhan_out.jsonl", FILE_WRITE); if (w) { w.print(keep); w.close(); } }
  if (sent || failed) Serial.printf("[KELUHAN] terkirim %d, tertunda %d\n", sent, failed);
}

static void syncQueue() {
  if (!LittleFS.exists("/events.jsonl")) return;
  File f = LittleFS.open("/events.jsonl", FILE_READ);
  if (!f) return;
  String arr; bool first = true;
  while (f.available()) {
    String l = f.readStringUntil('\n'); l.trim();
    if (l.length() < 5) continue;
    if (!first) arr += ","; arr += l; first = false;
  }
  f.close();
  if (first) { LittleFS.remove("/events.jsonl"); return; }
  if (httpPost("/events", "{\"events\":[" + arr + "]}")) { LittleFS.remove("/events.jsonl"); Serial.println("[SYNC] events terkirim"); }
}

// ============================================================================
//  HAPTIC (non-blocking)
// ============================================================================
static const uint16_t P_GENTLE[]  = {180, 820};
static const uint16_t P_URGENT[]  = {700, 120};
static const uint16_t P_DANGER[]  = {120, 80, 120, 80, 120, 500};
static const uint16_t P_PROX[]    = {250, 150, 250, 150, 250};
static const uint16_t P_OK[]      = {80, 70, 80};
static const uint16_t P_TAP[]     = {30};
static HapticMode hMode = H_NONE;
static const uint16_t* hPat = nullptr; static uint8_t hLen = 0; static bool hLoop = false;
static uint8_t hIdx = 0; static uint32_t hNext = 0;

static void hapticWrite(bool on) {
#if PIN_HAPTIC >= 0
  digitalWrite(PIN_HAPTIC, (on == (bool)HAPTIC_ACTIVE_HIGH) ? HIGH : LOW);
#else
  (void)on;
#endif
}
static void hapticSet(HapticMode m) {
  if (m == hMode && hLoop) return;
  hMode = m; hIdx = 0; hNext = 0; hLoop = true;
  switch (m) {
    case H_GENTLE: hPat = P_GENTLE; hLen = 2; break;
    case H_URGENT: hPat = P_URGENT; hLen = 2; break;
    case H_DANGER: hPat = P_DANGER; hLen = 6; break;
    case H_ONESHOT_PROX: hPat = P_PROX; hLen = 5; hLoop = false; break;
    case H_ONESHOT_OK:   hPat = P_OK;   hLen = 3; hLoop = false; break;
    case H_ONESHOT_TAP:  hPat = P_TAP;  hLen = 1; hLoop = false; break;
    default: hPat = nullptr; hLen = 0; hapticWrite(false); break;
  }
}
static void hapticTick() {
  if (!hPat) return;
  uint32_t ms = millis();
  if (hNext && (int32_t)(ms - hNext) < 0) return;
  if (hIdx >= hLen) {
    if (hLoop) hIdx = 0; else { hapticWrite(false); hPat = nullptr; hMode = H_NONE; return; }
  }
  bool on = (hIdx % 2 == 0);
  hapticWrite(on);
  hNext = ms + hPat[hIdx];
  hIdx++;
}

// ============================================================================
//  BLE - memindai kotak obat
// ============================================================================
class BoxScanCB : public BLEAdvertisedDeviceCallbacks {
  void onResult(BLEAdvertisedDevice d) override {
    if (!d.haveName() || d.getName() != BOX_NAME) return;
    boxLastSeen = millis();
    boxRssi = d.getRSSI();
    if (d.haveManufacturerData()) {
      auto md = d.getManufacturerData();
      if (md.length() >= 3) {
        int c = (uint8_t)md[2];
        if (boxCounter >= 0 && c != boxCounter) boxEvent = true;
        boxCounter = c;
      }
    }
  }
};
static BLEScan* bleScan = nullptr;
static void bleInit() {
  BLEDevice::init("Arta-C");
  bleScan = BLEDevice::getScan();
  bleScan->setAdvertisedDeviceCallbacks(new BoxScanCB(), true);
  bleScan->setActiveScan(false);
  bleScan->setInterval(800);
  bleScan->setWindow(120);
}
static void bleKeepScanning() {
  static uint32_t last = 0;
  // hemat daya: jauh dari jadwal -> pindai 2 dtk tiap 7 dtk; dalam 70 menit sebelum jadwal / saat alarm -> 3 dtk tiap 4 dtk
  time_t tn = time(nullptr);
  bool near = activeDose || simProx >= 0 || (nextDose && nextDose - tn < 70 * 60);
  if (!bleScan || millis() - last < (near ? 4000u : 7000u)) return;
  last = millis();
  bleScan->start(near ? 3 : 2, nullptr, false);
  bleScan->clearResults();
}
static bool boxInRange() {
  if (simProx == 0) return true;
  if (simProx == 1) return false;
  return boxLastSeen && (millis() - boxLastSeen < BOX_LOST_MS) && boxRssi > RSSI_FAR_DBM;
}

// ============================================================================
//  TOUCH CST816
// ============================================================================
#define TP_ADDR 0x15
static bool tpReadRaw(int& x, int& y) {
  Wire.beginTransmission(TP_ADDR); Wire.write(0x02);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((int)TP_ADDR, 5) < 5) return false;
  uint8_t n = Wire.read(), xh = Wire.read(), xl = Wire.read(), yh = Wire.read(), yl = Wire.read();
  if (n == 0) return false;
  x = ((xh & 0x0F) << 8) | xl; y = ((yh & 0x0F) << 8) | yl;
  return true;
}
static bool tpRead(int& x, int& y) {
  if (!i2c::take(20)) return false;
  bool r = tpReadRaw(x, y); i2c::give(); return r;
}
static void tpInit() {
  i2c::begin(PIN_TP_SDA, PIN_TP_SCL, 100000);                    // 100 kHz: batas MLX90614
#if PIN_TP_RST >= 0
  pinMode(PIN_TP_RST, OUTPUT); digitalWrite(PIN_TP_RST, LOW); delay(10); digitalWrite(PIN_TP_RST, HIGH); delay(60);
#endif
  Wire.beginTransmission(TP_ADDR); Wire.write(0xFE); Wire.write(0xFF); Wire.endTransmission();  // matikan auto-sleep
}

static bool    tDown = false; static int tx0, ty0, tx1, ty1; static uint32_t tT0 = 0;
static bool pollTouch(TouchEv& ev) {
  static uint32_t last = 0;
  uint32_t ms = millis();
  if (ms - last < 12) return false;
  last = ms;
  int x, y;
  static uint8_t miss = 0;
  bool t = tpRead(x, y);
  if (t) {
    miss = 0;
    if (!tDown) { tDown = true; tx0 = x; ty0 = y; tT0 = ms; }
    tx1 = x; ty1 = y;
    return false;
  }
  if (tDown && ++miss < 3) return false;                      // abaikan bacaan gagal sesaat (jari belum benar-benar lepas)
  miss = 0;
  if (tDown) {
    tDown = false;
    int dx = tx1 - tx0, dy = ty1 - ty0;
    ev.x = tx1; ev.y = ty1;
    if (abs(dx) > 45 && abs(dx) > abs(dy) * 1.3f) { ev.g = dx < 0 ? G_LEFT : G_RIGHT; return true; }
    if (abs(dx) < 45 && abs(dy) < 45) { ev.g = G_TAP; ev.x = tx0; ev.y = ty0; return true; }
  }
  return false;
}

// ============================================================================
//  PRIMITIF GAMBAR
// ============================================================================
static bool hit(const Rc& r, int x, int y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

static void txt(const char* s, int cx, int base, const GFXfont* f, uint16_t col, int align = 0, Arduino_GFX* g = nullptr) {
  // align: 0 tengah, -1 kiri (cx = x kiri), 1 kanan (cx = x kanan)
  if (!g) g = gfx;
  g->setFont(f); g->setTextSize(1);
  int16_t x1, y1; uint16_t w, h;
  g->getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  if (w > 226 && align == 0) {             // jangan sampai terpotong
    f = &FreeSansBold9pt7b; g->setFont(f);
    g->getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  }
  int x = (align == 0) ? cx - (int)w / 2 - x1 : (align < 0 ? cx - x1 : cx - (int)w - x1);
  g->setTextColor(col);
  g->setCursor(x, base);
  g->print(s);
}

static void arcBand(Arduino_GFX* g, int cx, int cy, int r1, int r2, float a0, float a1, uint16_t col);
static void drawRing(uint16_t c1, uint16_t c2) {
  gfx->drawRoundRect(1, 1, SW - 2, SH - 2, 42, c2);                       // garis tipis
  arcBand(gfx, 42, 42, 39, 42, 292, 338, c1);                              // sorotan sudut ala HUD
  arcBand(gfx, 198, 42, 39, 42, 22, 68, c1);
  arcBand(gfx, 198, 238, 39, 42, 112, 158, c1);
  arcBand(gfx, 42, 238, 39, 42, 202, 248, c1);
}
static void ornament(int y, uint16_t c) {
  gfx->drawFastHLine(44, y, 62, c); gfx->drawFastHLine(134, y, 62, c);
  gfx->fillTriangle(120, y - 4, 125, y, 120, y + 4, COL_CYAN);
  gfx->fillTriangle(120, y - 4, 115, y, 120, y + 4, COL_CYAN);
}
static void btn(const Rc& r, const char* label, uint16_t fill, uint16_t border, uint16_t tcol, const GFXfont* f) {
  gfx->fillRoundRect(r.x, r.y, r.w, r.h, 14, fill);
  gfx->drawRoundRect(r.x, r.y, r.w, r.h, 14, border);
  txt(label, r.x + r.w / 2, r.y + r.h / 2 + (f == &FreeSerifBold18pt7b ? 10 : 7), f, tcol);
}
static void pageDots() {
  for (int i = 0; i < 3; i++) {
    int x = 120 + (i - 1) * 18;
    gfx->fillRect(x - 6, 265, 12, 9, COL_BG);
    if (i == page) gfx->fillCircle(x, 270, 3, COL_GOLD); else gfx->fillCircle(x, 270, 2, COL_GOLD_D);
  }
}
static void drawCheck(int cx, int cy, int s, uint16_t c) {
  for (int o = -2; o <= 2; o++) {
    gfx->drawLine(cx - s, cy + o, cx - s / 3, cy + s * 2 / 3 + o, c);
    gfx->drawLine(cx - s / 3, cy + s * 2 / 3 + o, cx + s, cy - s * 2 / 3 + o, c);
  }
}
static void drawCapsule(int cx, int cy, int w, int h, uint16_t a, uint16_t b) {
  int x = cx - w / 2, y = cy - h / 2, r = h / 2;
  gfx->fillRoundRect(x, y, w / 2 + r, h, r, a);
  gfx->fillRoundRect(cx - r, y, w / 2 + r, h, r, b);
  gfx->fillRect(cx - r, y, 2 * r, h, a);   // sambungan
  gfx->fillRect(cx, y, r, h, b);
}

// ---- busur tebal, tangan jam, ikon ----
static void arcBand(Arduino_GFX* g, int cx, int cy, int r1, int r2, float a0, float a1, uint16_t col) {
  for (float a = a0; a < a1; a += 3) {
    float b = min(a + 3.6f, a1);
    float sa = sinf(a * DEG_TO_RAD), ca = cosf(a * DEG_TO_RAD), sb = sinf(b * DEG_TO_RAD), cb = cosf(b * DEG_TO_RAD);
    int x1 = cx + r1 * sa, y1 = cy - r1 * ca, x2 = cx + r2 * sa, y2 = cy - r2 * ca;
    int x3 = cx + r2 * sb, y3 = cy - r2 * cb, x4 = cx + r1 * sb, y4 = cy - r1 * cb;
    g->fillTriangle(x1, y1, x2, y2, x3, y3, col);
    g->fillTriangle(x1, y1, x3, y3, x4, y4, col);
  }
}
static void clockHand(Arduino_GFX* g, int c, float ang, float len, float tail, float w, uint16_t col) {
  float dx = sinf(ang * DEG_TO_RAD), dy = -cosf(ang * DEG_TO_RAD), px = -dy, py = dx, mid = len * 0.28f;
  int tx = c + dx * len, ty = c + dy * len, bx = c - dx * tail, by = c - dy * tail;
  int lx = c + dx * mid + px * w / 2, ly = c + dy * mid + py * w / 2, rx = c + dx * mid - px * w / 2, ry = c + dy * mid - py * w / 2;
  g->fillTriangle(bx, by, lx, ly, rx, ry, col);
  g->fillTriangle(lx, ly, rx, ry, tx, ty, col);
}
static void ornamentW(int y, int len, uint16_t c) {
  gfx->drawFastHLine(120 - len, y, len - 8, c); gfx->drawFastHLine(128, y, len - 8, c);
  gfx->fillTriangle(120, y - 5, 126, y, 120, y + 5, c);
  gfx->fillTriangle(120, y - 5, 114, y, 120, y + 5, c);
}
static uint16_t fadeC(uint8_t r, uint8_t g, uint8_t b, int t) { return C565(r * t / 255, g * t / 255, b * t / 255); }

// Ikon keluhan: wajah kecil dengan ciri berbeda
static void symIcon(int i, int cx, int cy, uint16_t c) {
  gfx->drawCircle(cx, cy, 12, c); gfx->drawCircle(cx, cy, 11, c);
  gfx->fillCircle(cx - 4, cy - 3, 1, c); gfx->fillCircle(cx + 4, cy - 3, 1, c);
  if (i == 0) {                                   // mual: mulut bergelombang
    for (int k = -6; k < 6; k += 3) { gfx->drawLine(cx + k, cy + 5, cx + k + 1, cy + 7, c); gfx->drawLine(cx + k + 1, cy + 7, cx + k + 3, cy + 5, c); }
  } else if (i == 1) {                            // pusing: spiral
    gfx->drawCircle(cx, cy + 5, 3, c); gfx->drawCircle(cx, cy + 5, 1, c);
  } else if (i == 2) {                            // gatal: bintik
    gfx->fillCircle(cx - 14, cy - 12, 2, c); gfx->fillCircle(cx + 15, cy - 9, 2, c); gfx->fillCircle(cx + 13, cy + 8, 2, c);
    gfx->drawFastHLine(cx - 4, cy + 6, 8, c);
  } else {                                        // sesak: mulut terbuka + udara
    gfx->drawCircle(cx, cy + 6, 3, c);
    gfx->drawFastHLine(cx + 15, cy - 4, 8, c); gfx->drawFastHLine(cx + 15, cy + 2, 8, c); gfx->drawFastHLine(cx + 15, cy + 8, 8, c);
  }
}

// ============================================================================
//  LOGIKA JADWAL / DOSIS
// ============================================================================
static void computeDoses(time_t now) {
  activeDose = 0; nextDose = 0;
  struct tm lt; localtime_r(&now, &lt);
  for (int d = -1; d <= 1; d++) {
    for (int i = 0; i < schedN; i++) {
      struct tm t = lt; t.tm_mday += d; t.tm_hour = sched[i] / 60; t.tm_min = sched[i] % 60; t.tm_sec = 0; t.tm_isdst = 0;
      time_t T = mktime(&t);
      if (T <= now) {
        bool untaken = lastTaken < T - 30 * 60 && T >= installT - 60;
        if (untaken) {
          if (now - T < ALARM_WINDOW_MIN * 60) { if (T > activeDose) activeDose = T; }
          else if (T > missedFor) { missedFor = T; prefs.putLong64("miss", (int64_t)T); queueEvent("dose_missed", "window_elapsed"); }
        }
      } else if (!nextDose || T < nextDose) nextDose = T;
    }
  }
}
static int currentDay(time_t now) {
  if (!startDay) return 1;
  int d = (int)((now - startDay) / 86400) + 1;
  if (d < 1) d = 1; if (d > totalDays) d = totalDays;
  return d;
}
static bool sameDay(time_t a, time_t b) {
  struct tm x, y; localtime_r(&a, &x); localtime_r(&b, &y);
  return x.tm_year == y.tm_year && x.tm_yday == y.tm_yday;
}

static void wakeScreen() {
  lastTouchMs = millis(); screenDim = false;
  if (!screenOn) { setCpuFrequencyMhz(160); screenOn = true; gfx->displayOn(); fullRedraw = true; }
  ledcWrite(PIN_LCD_BL, BRIGHT_NORM);
}
static void setOverlay(Overlay o) {
  if (o != ov) { ov = o; ovSince = millis(); fullRedraw = true; }
  wakeScreen();
}
static void clearOverlay() { ov = OV_NONE; fullRedraw = true; }
static void toast(const char* msg, uint16_t col, int sym = -1, const char* sub = nullptr) {
  strncpy(toastMsg, msg, sizeof toastMsg - 1); toastCol = col; toastSym = sym;
  strncpy(toastSub, sub ? sub : "", sizeof toastSub - 1);
  ov = OV_NONE; setOverlay(OV_TOAST); hapticSet(H_ONESHOT_OK);
}

static void markTaken() {
  time_t now = time(nullptr);
  lastTaken = now; prefs.putLong64("lt", (int64_t)now);
  carryFor = 0; prefs.putLong64("carry", 0);
  queueEvent("dose_taken", "box_sensor");
  ov = OV_NONE; setOverlay(OV_TAKEN); hapticSet(H_ONESHOT_OK);
  computeDoses(now);
}
static void onBoxOpened() {
  time_t now = time(nullptr);
  if (lastTaken && now - lastTaken < DOUBLE_DOSE_HOURS * 3600L) {
    dangerTakenAt = lastTaken;
    queueEvent("double_dose_attempt", "box_opened_within_12h");
    ov = OV_NONE; setOverlay(OV_DANGER);
  } else markTaken();
}

// ============================================================================
//  BIOMETRIK  (ganti dengan sensor asli: MAX30102 / MLX90614 dsb.)
// ============================================================================
static void readVitals() {
  uint32_t now = millis(); const uint32_t STALE = 30UL * 60000UL;          // nilai > 30 menit dianggap basi
  hr    = (vit::d.hrAt   && now - vit::d.hrAt   < STALE) ? (int)(vit::d.hr + .5f)   : -1;
  spo2  = (vit::d.spo2At && now - vit::d.spo2At < STALE) ? (int)(vit::d.spo2 + .5f) : -1;
  tempC = (vit::d.tempAt && now - vit::d.tempAt < STALE) ? vit::d.temp + TEMP_OFFSET_C : -1;
#if DEMO_VITALS
  if (!vit::d.hasMax) { hr = 78 + (int)(6 * sin(millis() / 9000.0)); spo2 = 97 + (int)(1.4 * sin(millis() / 15000.0)); }
  if (!vit::d.hasMlx) tempC = 36.7f + 0.2f * sin(millis() / 30000.0);
#endif
  const uint32_t EDA_STALE = 60UL * 60000UL;
  bool edaOk = eda::d.at && now - eda::d.at < EDA_STALE;
  edaUs = edaOk || eda::d.contact ? eda::d.us : -1;
  stressLvl = edaOk ? eda::d.stress : -1;
#if DEMO_EDA
  if (!eda::d.has && vit::d.finger && hr > 0) {   // dummy: hanya saat MAX30102 mendeteksi tangan & BPM terbaca; level stres mengikuti BPM
    float t = millis() / 1000.0f, w = 0.9f * sinf(t / 4.0f) + 0.4f * sinf(t / 1.7f);   // gerakan halus
    if (hr <= 100)      { stressLvl = 0; edaUs = 3.2f + 0.6f * w;  eda::d.scrPerMin = 1.4f + 0.5f * sinf(t / 6.0f); }   // BPM normal -> Tenang
    else if (hr <= 120) { stressLvl = 1; edaUs = 6.5f + 0.9f * w;  eda::d.scrPerMin = 3.5f + 0.8f * sinf(t / 6.0f); }   // BPM agak tinggi -> Sedang
    else                { stressLvl = 2; edaUs = 10.5f + 1.2f * w; eda::d.scrPerMin = 7.0f + 1.0f * sinf(t / 6.0f); }   // BPM tinggi -> Stres tinggi
  }
#endif
}

// ============================================================================
//  AKTIVITAS  (IMU QMI8658 di bus I2C yang sama dengan sentuhan)
//  Langkah dari akselerometer; kalori dari berat, tinggi & jarak.
// ============================================================================
static uint8_t  imuAddr = 0;                    // 0 = IMU tidak ditemukan
static uint32_t steps = 0;                      // langkah hari ini
static int      stepDayKey = -1;
static float    imuMag = 1.0f;                  // besar percepatan terakhir (g)
static float    imuGyro = 0.0f;                 // besar kecepatan sudut terakhir (dps)

static bool imuW(uint8_t r, uint8_t v) { Wire.beginTransmission(imuAddr); Wire.write(r); Wire.write(v); return Wire.endTransmission() == 0; }
static bool imuR(uint8_t r, uint8_t* b, int n) {
  Wire.beginTransmission(imuAddr); Wire.write(r);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((int)imuAddr, n) < n) return false;
  for (int i = 0; i < n; i++) b[i] = Wire.read();
  return true;
}
static void imuInit() {
  const uint8_t cand[2] = {0x6B, 0x6A};
  for (uint8_t a : cand) {
    imuAddr = a; uint8_t id = 0;
    if (imuR(0x00, &id, 1) && id == 0x05) {                // WHO_AM_I QMI8658
      imuW(0x02, 0x60);                                    // auto-increment, big-endian off
      imuW(0x03, 0x17);                                    // akselerometer +-4 g, 62,5 Hz (hemat daya)
      imuW(0x04, 0x57);                                    // giroskop +-512 dps, 62,5 Hz
      imuW(0x08, 0x03);                                    // aktifkan akselerometer + giroskop
      Serial.printf("IMU QMI8658 @0x%02X siap\n", a);
      return;
    }
  }
  imuAddr = 0;
  Serial.println("IMU tidak ditemukan (langkah simulasi bila DEMO_VITALS=1)");
}
static float strideM()  { return userCm * 0.415f / 100.0f; }
static float distM()    { return steps * strideM(); }
static float kcalNow()  { return 0.53f * userKg * distM() / 1000.0f; }   // ~0.53 kkal/kg/km jalan kaki

static void stepFeed(float mag, float gyro, uint32_t ms) {
  static float base = 1.0f, filt = 1.0f, last = 0; static bool armed = true;
  static uint32_t lastStep = 0; static uint8_t cand = 0;
  filt += 0.35f * (mag - filt);
  base += 0.02f * (filt - base);
  float d = filt - base;
  // giroskop: ayunan lengan saat jalan ~20-300 dps. Tenang total (<6) = bukan jalan, >450 = mengguncang/gerak bebas
  static float gAvg = 0; gAvg += 0.08f * (gyro - gAvg);
  bool walkLike = gAvg > 6.0f && gAvg < 450.0f;
  if (armed && d > 0.09f) {
    armed = false;
    if (!walkLike) { cand = 0; lastStep = ms; return; }
    uint32_t dt = ms - lastStep;
    if (dt >= 280 && dt <= 1200) { if (cand < 250) cand++; } else cand = 1;
    lastStep = ms;
    if (cand == 4) steps += 4;                              // ritme jalan terbukti -> hitung 4 langkah awal
    else if (cand > 4) steps++;
  } else if (d < 0.025f) armed = true;
  (void)last;
}
static void imuTick() {
  static uint32_t t = 0; uint32_t ms = millis();
  if (ms - t < 25) return; t = ms;                          // ~40 Hz
  if (imuAddr) {
    uint8_t b[12];
    if (!i2c::take(10)) return;
    bool okr = imuR(0x35, b, 12); i2c::give();
    if (!okr) return;
    int16_t x = (int16_t)(b[0] | b[1] << 8), y = (int16_t)(b[2] | b[3] << 8), z = (int16_t)(b[4] | b[5] << 8);
    imuMag = sqrtf((float)x * x + (float)y * y + (float)z * z) / 8192.0f;
    int16_t gx = (int16_t)(b[6] | b[7] << 8), gy = (int16_t)(b[8] | b[9] << 8), gz = (int16_t)(b[10] | b[11] << 8);
    imuGyro = sqrtf((float)gx * gx + (float)gy * gy + (float)gz * gz) / 64.0f;   // 64 LSB/dps pada +-512 dps
    stepFeed(imuMag, imuGyro, ms);
  }
#if DEMO_VITALS
  else { static uint32_t sim = 0; if (ms - sim > 700) { sim = ms; steps++; } }
#endif
}
static void activityDaily(time_t now) {
  struct tm lt; localtime_r(&now, &lt); int key = lt.tm_year * 400 + lt.tm_yday;
  if (stepDayKey < 0) { stepDayKey = prefs.getInt("sday", key); steps = prefs.getUInt("steps", 0); }
  if (key != stepDayKey) {
    if (timeValid() && steps > 0) { char v[48]; snprintf(v, sizeof v, "%u|%.0f|%.0f", (unsigned)steps, distM(), kcalNow()); queueEvent("activity_daily", v); }
    steps = 0; stepDayKey = key; prefs.putInt("sday", key); prefs.putUInt("steps", 0);
  }
}
static void activitySave() { prefs.putInt("sday", stepDayKey); prefs.putUInt("steps", steps); }

// ============================================================================
//  GAYA APPLE WATCH: font Nunito anti-alias, kartu lembut, cincin berujung bulat
// ============================================================================
static uint16_t gbuf[36000];                                   // buffer gambar bersama (72 KB)

static inline uint16_t mix565(uint16_t a, uint16_t b, uint8_t t) {
  uint32_t ra = (a >> 11) & 31, ga = (a >> 5) & 63, ba = a & 31, rb = (b >> 11) & 31, gb = (b >> 5) & 63, bb = b & 31;
  uint32_t k = t + 1, ik = 256 - k;
  return (uint16_t)((((ra * ik + rb * k) >> 8) << 11) | (((ga * ik + gb * k) >> 8) << 5) | ((ba * ik + bb * k) >> 8));
}
static inline uint8_t cov8(float c) { return c <= 0 ? 0 : (c >= 1 ? 255 : (uint8_t)(c * 255)); }
static float fastAtan2(float y, float x) {
  float ax = fabsf(x), ay = fabsf(y), mx = fmaxf(ax, ay), mn = fminf(ax, ay);
  if (mx < 1e-6f) return 0;
  float a = mn / mx, s2 = a * a;
  float r = ((-0.0464964749f * s2 + 0.15931422f) * s2 - 0.327622764f) * s2 * a + a;
  if (ay > ax) r = 1.57079637f - r;
  if (x < 0) r = 3.14159274f - r;
  if (y < 0) r = -r;
  return r;
}

static int aaWidth(const AAFont& f, const char* s) {
  int w = 0;
  for (; *s; s++) { uint8_t c = *s; if (c < f.first || c > f.last) c = ' '; w += f.g[c - f.first].adv; }
  return w;
}
// align: 0 tengah di x, -1 mulai dari x, 1 berakhir di x ; padW = lebar minimum (menimpa teks lama tanpa kedip)
static void aaText(const char* s, int x, int base, const AAFont& f, uint16_t fg, uint16_t bg, int align = 0, int padW = 0, uint16_t fgColon = 0) {
  int tw = aaWidth(f, s), w = max(tw, padW), h = f.asc + f.desc;
  if (w <= 0) return;
  if (w > SW) w = SW;
  if ((size_t)w * h > sizeof(gbuf) / 2) return;
  if (!fgColon) fgColon = fg;
  int x0 = align == 0 ? x - w / 2 : (align < 0 ? x : x - w);
  int pen = (align == 0) ? (w - tw) / 2 : (align < 0 ? 0 : w - tw);
  for (int i = 0; i < w * h; i++) gbuf[i] = bg;
  for (; *s; s++) {
    uint8_t c = *s; if (c < f.first || c > f.last) c = ' ';
    const AAGlyph& g = f.g[c - f.first];
    uint16_t col = (c == ':') ? fgColon : fg;
    for (int r = 0; r < g.h; r++) {
      int yy = f.asc + g.yo + r; if (yy < 0 || yy >= h) continue;
      for (int q = 0; q < g.w; q++) {
        int xx = pen + g.xo + q; if (xx < 0 || xx >= w) continue;
        uint8_t a = f.bm[g.off + r * g.w + q];
        if (a) gbuf[yy * w + xx] = mix565(gbuf[yy * w + xx], col, a);
      }
    }
    pen += g.adv;
  }
  gfx->draw16bitRGBBitmap(x0, base - f.asc, gbuf, w, h);
}

static void aaRRect(int x, int y, int w, int h, int r, uint16_t col, uint16_t bg) {
  if ((size_t)w * h > sizeof(gbuf) / 2) { gfx->fillRoundRect(x, y, w, h, r, col); return; }
  for (int i = 0; i < w * h; i++) gbuf[i] = col;
  for (int j = 0; j < r; j++) for (int i = 0; i < r; i++) {
    float dx = r - (i + 0.5f), dy = r - (j + 0.5f), c = r - sqrtf(dx * dx + dy * dy) + 0.5f;
    if (c >= 1) continue;
    uint16_t px = mix565(bg, col, cov8(c));
    gbuf[j * w + i] = px; gbuf[j * w + (w - 1 - i)] = px; gbuf[(h - 1 - j) * w + i] = px; gbuf[(h - 1 - j) * w + (w - 1 - i)] = px;
  }
  gfx->draw16bitRGBBitmap(x, y, gbuf, w, h);
}
static void aaDisc(int cx, int cy, int r, uint16_t col, uint16_t bg) {
  int d = 2 * r + 2;
  for (int j = 0; j < d; j++) for (int i = 0; i < d; i++) {
    float dx = i + 0.5f - (r + 1), dy = j + 0.5f - (r + 1);
    gbuf[j * d + i] = mix565(bg, col, cov8(r - sqrtf(dx * dx + dy * dy) + 0.5f));
  }
  gfx->draw16bitRGBBitmap(cx - r - 1, cy - r - 1, gbuf, d, d);
}
// cincin ala Apple Activity: ujung bulat, mulai dari jam 12 searah jarum jam
static void aaRing(int cx, int cy, int r, int th, float frac, uint16_t fil, uint16_t trk, uint16_t bg) {
  int d = 2 * r + 2;
  if ((size_t)d * d > sizeof(gbuf) / 2) return;
  if (frac < 0) frac = 0; if (frac > 1) frac = 1;
  float rm = r - th / 2.0f, hw = th / 2.0f, phi = frac * 6.2831853f;
  bool full = frac >= 0.999f, any = frac > 0.004f;
  float ex = rm * sinf(phi), ey = -rm * cosf(phi);
  float lo = rm - hw - 1, hi = rm + hw + 1, lo2 = lo * lo, hi2 = hi * hi, o = r + 1;
  for (int j = 0; j < d; j++) for (int i = 0; i < d; i++) {
    float px = i + 0.5f - o, py = j + 0.5f - o, d2 = px * px + py * py;
    uint16_t c = bg;
    if (d2 >= lo2 && d2 <= hi2) {
      float cv = hw + 0.5f - fabsf(sqrtf(d2) - rm);
      if (cv > 0) {
        c = mix565(bg, trk, cov8(cv));
        float fc = 0;
        if (any) {
          if (full) fc = cv;
          else {
            float t = fastAtan2(px, -py); if (t < 0) t += 6.2831853f;
            if (t < phi) fc = cv;
            float ds = sqrtf(px * px + (py + rm) * (py + rm)), de = sqrtf((px - ex) * (px - ex) + (py - ey) * (py - ey));
            fc = fmaxf(fc, fmaxf(hw + 0.5f - ds, hw + 0.5f - de));
          }
        }
        if (fc > 0) c = mix565(c, fil, cov8(fc));
      }
    }
    gbuf[j * d + i] = c;
  }
  gfx->draw16bitRGBBitmap(cx - r - 1, cy - r - 1, gbuf, d, d);
}

static const AAFont& aaFit(const char* s, int maxW, const AAFont& a, const AAFont& b) { return aaWidth(a, s) <= maxW ? a : b; }
static const char* HARI_U[] = {"MINGGU", "SENIN", "SELASA", "RABU", "KAMIS", "JUMAT", "SABTU"};
static const char* BULAN_U[] = {"JAN", "FEB", "MAR", "APR", "MEI", "JUN", "JUL", "AGU", "SEP", "OKT", "NOV", "DES"};

static void pageDotsA() {
  for (int i = 0; i < NPAGE; i++) {
    int x = 120 - (NPAGE - 1) * 7 + i * 14;
    gfx->fillRect(x - 5, 267, 10, 10, COL_BG);
    if (i == page) gfx->fillCircle(x, 272, 3, COL_TXT); else gfx->fillCircle(x, 272, 2, COL_CARD2);
  }
}

// ------------------------------------------------------------------ JAM
static bool changed(char* cache, size_t n, const char* s, bool full) {
  if (!full && strcmp(cache, s) == 0) return false;
  strncpy(cache, s, n - 1); cache[n - 1] = 0; return true;
}
// hati halus (union dua lingkaran + belah ketupat), tepi anti-alias
static void aaHeart(int cx, int cy, float D, float maxD, uint16_t col, uint16_t bg) {
  int half = (int)ceilf(1.3f * maxD) + 1, d = 2 * half;
  if ((size_t)d * d > sizeof(gbuf) / 2) return;
  float r = 0.7071f * D, oy = 0.1f * D;
  for (int j = 0; j < d; j++) for (int i = 0; i < d; i++) {
    float x = i + 0.5f - half, y = j + 0.5f - half - oy;
    float dl = sqrtf((x + D / 2) * (x + D / 2) + (y + D / 2) * (y + D / 2)) - r;
    float dr = sqrtf((x - D / 2) * (x - D / 2) + (y + D / 2) * (y + D / 2)) - r;
    float dd = (fabsf(x) + fabsf(y) - D) * 0.7071f;
    gbuf[j * d + i] = mix565(bg, col, cov8(0.5f - fminf(dl, fminf(dr, dd))));
  }
  gfx->draw16bitRGBBitmap(cx - half, cy - half, gbuf, d, d);
}
static float triSd(float px, float py, float ax, float ay, float bx, float by, float cx, float cy) {
  float area = (bx - ax) * (cy - ay) - (cx - ax) * (by - ay), sg = area > 0 ? 1.0f : -1.0f, m = -1e9f;
  const float X[4] = {ax, bx, cx, ax}, Y[4] = {ay, by, cy, ay};
  for (int i = 0; i < 3; i++) {
    float ex = X[i + 1] - X[i], ey = Y[i + 1] - Y[i], l = sqrtf(ex * ex + ey * ey);
    float d = ((px - X[i]) * ey - (py - Y[i]) * ex) / l * sg;                // >0 di luar
    if (d > m) m = d;
  }
  return m;
}
static void aaDrop(int cx, int cy, float D, float maxD, uint16_t col, uint16_t bg) {
  int half = (int)ceilf(1.3f * maxD) + 1, d = 2 * half;
  if ((size_t)d * d > sizeof(gbuf) / 2) return;
  float r = 0.55f * D, c = 0.30f * D, h = 0.85f * D, L = c + h, q = r / L, tx = r * sqrtf(1 - q * q), ty = c - r * q;
  for (int j = 0; j < d; j++) for (int i = 0; i < d; i++) {
    float x = i + 0.5f - half, y = j + 0.5f - half;
    float dc = sqrtf(x * x + (y - c) * (y - c)) - r;
    float dt = triSd(x, y, 0, -h, -tx, ty, tx, ty);
    gbuf[j * d + i] = mix565(bg, col, cov8(0.5f - fminf(dc, dt)));
  }
  gfx->draw16bitRGBBitmap(cx - half, cy - half, gbuf, d, d);
}
static void aaThermo(int cx, int cy, float lvl, uint16_t col, uint16_t bg) {
  const int W = 30, H = 48;
  for (int j = 0; j < H; j++) for (int i = 0; i < W; i++) {
    float x = i + 0.5f - W / 2, y = j + 0.5f - 22;                           // pusat bola di y=+10 dari titik (0,0)
    float ds = (y < -16 ? sqrtf(x * x + (y + 16) * (y + 16)) : (y > 10 ? sqrtf(x * x + (y - 10) * (y - 10)) : fabsf(x))) - 4.5f;
    float db = sqrtf(x * x + (y - 10) * (y - 10)) - 9.5f;
    float so = fminf(ds, db);
    uint16_t c = mix565(bg, C565(74, 74, 82), cov8(0.5f - so));
    float top = 10 - 28 * lvl;                                               // puncak merkuri
    float ms = (y < top ? sqrtf(x * x + (y - top) * (y - top)) : (y > 10 ? sqrtf(x * x + (y - 10) * (y - 10)) : fabsf(x))) - 2.4f;
    float mb = sqrtf(x * x + (y - 10) * (y - 10)) - 6.2f;
    c = mix565(c, col, cov8(0.5f - fminf(ms, mb)));
    gbuf[j * W + i] = c;
  }
  gfx->draw16bitRGBBitmap(cx - W / 2, cy - 22, gbuf, W, H);
}

// ECG bergerak (BPM)
static float ecgLut[256], plLut[256]; static bool lutOk = false;
static inline float gs(float p, float m, float w) { float z = (p - m) / w; return expf(-0.5f * z * z); }
static void buildLut() {
  for (int i = 0; i < 256; i++) {
    float p = i / 256.0f;
    ecgLut[i] = 0.10f * gs(p, 0.14f, 0.035f) - 0.10f * gs(p, 0.285f, 0.010f) + 1.0f * gs(p, 0.31f, 0.011f) - 0.28f * gs(p, 0.335f, 0.012f) + 0.22f * gs(p, 0.55f, 0.045f);
    plLut[i] = gs(p, 0.22f, 0.10f) + 0.45f * gs(p, 0.50f, 0.09f);
  }
  lutOk = true;
}
#define WV_W 100
#define WV_H 36
static void bufDisc(float cx, float cy, float r, uint16_t col, float a) {
  for (int j = (int)floorf(cy - r - 1); j <= (int)ceilf(cy + r + 1); j++) for (int i = (int)floorf(cx - r - 1); i <= (int)ceilf(cx + r + 1); i++) {
    if (i < 0 || i >= WV_W || j < 0 || j >= WV_H) continue;
    float dd = sqrtf((i + 0.5f - cx) * (i + 0.5f - cx) + (j + 0.5f - cy) * (j + 0.5f - cy));
    float cv = (r - dd + 0.5f) * a; if (cv <= 0) continue;
    gbuf[j * WV_W + i] = mix565(gbuf[j * WV_W + i], col, cov8(cv));
  }
}
static uint16_t tempGrad(float t) {                                          // biru -> hijau -> oranye -> merah
  static const float T[4] = {35.0f, 36.6f, 37.6f, 39.0f};
  static const uint8_t R[4] = {10, 48, 255, 255}, G[4] = {132, 209, 159, 69}, B[4] = {255, 88, 10, 58};
  if (t <= T[0]) return C565(R[0], G[0], B[0]);
  for (int i = 0; i < 3; i++) if (t <= T[i + 1]) { float k = (t - T[i]) / (T[i + 1] - T[i]); return C565((int)(R[i] + (R[i + 1] - R[i]) * k), (int)(G[i] + (G[i + 1] - G[i]) * k), (int)(B[i] + (B[i + 1] - B[i]) * k)); }
  return C565(R[3], G[3], B[3]);
}

// area di bawah ikon: ECG bergerak (BPM) | gelembung oksigen + bar (SpO2) | skala suhu berpenanda (Suhu)
static void waveStrip(int mode, float rate, bool valid, uint16_t col) {
  uint32_t t = millis();
  for (int i = 0; i < WV_W * WV_H; i++) gbuf[i] = COL_BG;
  if (mode == 0) {                                                           // ---- ECG bergulir
    if (!lutOk) buildLut();
    const float speed = 46.0f, cy = WV_H / 2.0f;
    float ppb = speed * 60.0f / (rate > 20 ? rate : 70), off = t * 0.001f * speed, ys[WV_W + 1];
    for (int x = 0; x <= WV_W; x++) {
      float ph = fmodf((x + off) / ppb, 1.0f);
      ys[x] = cy + (valid ? -ecgLut[(int)(ph * 256) & 255] * 14.0f : 0);
    }
    for (int x = 1; x < WV_W; x++) {
      float lo = fminf(ys[x - 1], ys[x]) - 1.2f, hi = fmaxf(ys[x - 1], ys[x]) + 1.2f, fa = x < 26 ? x / 26.0f : 1.0f;
      for (int j = (int)floorf(lo); j <= (int)ceilf(hi); j++) {
        if (j < 0 || j >= WV_H) continue;
        float cv = fminf(j + 1.0f, hi) - fmaxf((float)j, lo); if (cv <= 0) continue;
        gbuf[j * WV_W + x] = mix565(gbuf[j * WV_W + x], col, cov8(cv * fa));
      }
    }
    bufDisc(WV_W - 3, ys[WV_W - 3], 3.2f, COL_TXT, 1.0f); bufDisc(WV_W - 3, ys[WV_W - 3], 5.5f, col, 0.35f);
  } else if (mode == 1) {                                                    // ---- gelembung oksigen naik + bar saturasi
    static const float X0[8] = {10, 24, 38, 52, 64, 76, 88, 94}, SP[8] = {17, 12, 21, 14, 19, 11, 16, 13}, PH[8] = {0, 2.1f, 4.0f, 1.2f, 3.3f, 5.1f, 0.7f, 2.8f}, RD[8] = {3.0f, 2.2f, 3.6f, 2.0f, 3.2f, 2.4f, 3.4f, 2.0f};
    for (int k = 0; k < 8; k++) {
      float cyc = fmodf(t * 0.001f * SP[k] + PH[k] * 5.0f, 28.0f);              // 0..28 px naik
      float y = 25.0f - cyc, x = X0[k] + 3.0f * sinf(t * 0.0021f + PH[k]);
      float a = cyc < 4 ? cyc / 4.0f : (cyc > 20 ? (28.0f - cyc) / 8.0f : 1.0f);
      if (valid) { bufDisc(x, y, RD[k], col, 0.25f * a); bufDisc(x, y, RD[k] - 0.9f, col, 0.55f * a); bufDisc(x - RD[k] * 0.3f, y - RD[k] * 0.3f, 0.9f, COL_TXT, 0.7f * a); }
    }
    for (int x = 2; x < WV_W - 2; x++) for (int j = 30; j < 34; j++) gbuf[j * WV_W + x] = C565(40, 40, 46);
    if (valid) {
      int fw = (int)((spo2 - 80) / 20.0f * (WV_W - 4)); if (fw < 4) fw = 4; if (fw > WV_W - 4) fw = WV_W - 4;
      float sh = fmodf(t * 0.06f, WV_W + 30.0f) - 15.0f;
      for (int x = 2; x < 2 + fw; x++) { float g = fmaxf(0.0f, 1.0f - fabsf(x - sh) / 12.0f); for (int j = 30; j < 34; j++) gbuf[j * WV_W + x] = mix565(col, COL_TXT, cov8(g * 0.55f)); }
    }
  } else {                                                                   // ---- skala suhu: gradien + penanda berdenyut
    const int x0 = 6, x1 = WV_W - 6; const float cyb = 20.0f;
    for (int x = x0; x <= x1; x++) {
      float tt = 35.0f + (x - x0) * 5.0f / (x1 - x0);
      uint16_t c = tempGrad(tt);
      float sh = fmodf(t * 0.05f, (x1 - x0) + 40.0f) - 20.0f + x0, g = fmaxf(0.0f, 1.0f - fabsf(x - sh) / 14.0f);
      c = mix565(c, COL_TXT, cov8(g * 0.35f));
      if (!valid) c = mix565(COL_BG, c, 70);
      for (int j = 15; j <= 25; j++) {
        float e = (j == 15 || j == 25) ? 0.5f : 1.0f;                        // ujung bulat lembut
        if ((x == x0 || x == x1) && (j <= 16 || j >= 24)) e = 0.0f;
        if (e > 0) gbuf[j * WV_W + x] = mix565(COL_BG, c, cov8(e));
      }
    }
    for (int k = 0; k < 2; k++) { float tt = k ? 37.5f : 36.1f; int xx = x0 + (int)((tt - 35.0f) * (x1 - x0) / 5.0f); for (int j = 6; j < 13; j++) gbuf[j * WV_W + xx] = C565(120, 120, 128); }   // batas normal
    if (valid) {
      float tt = tempC < 35 ? 35 : (tempC > 40 ? 40 : tempC), mx = x0 + (tt - 35.0f) * (x1 - x0) / 5.0f;
      bufDisc(mx, cyb, 8.0f + 1.6f * sinf(t * 0.004f), col, 0.28f);
      bufDisc(mx, cyb, 6.0f, COL_TXT, 1.0f); bufDisc(mx, cyb, 3.4f, col, 1.0f);
    }
  }
  gfx->draw16bitRGBBitmap(12, 204, gbuf, WV_W, WV_H);
}

static bool vitalTap = false;

static char cBt[12], cHd[32], cJw[8], cL1[40], cL2[24], cL3[32], cHr[40];
static void drawClock(bool full) {
  time_t now = time(nullptr);
  struct tm lt; localtime_r(&now, &lt);
  bool in = boxInRange(), seenEver = boxLastSeen != 0 || simProx >= 0;
  uint16_t jewel = in ? COL_GREEN : (seenEver ? COL_RED : COL_ORANGE);
  static int lastSec = -1;
  if (full) {
    gfx->fillScreen(COL_BG); pageDotsA();
    gfx->drawFastHLine(24, 138, 192, C565(40, 40, 44));
    cBt[0] = cHd[0] = cJw[0] = cL1[0] = cL2[0] = cL3[0] = cHr[0] = 0; lastSec = -1;
  }
  char b[48];
  snprintf(b, sizeof b, "%s %d %s", HARI_U[lt.tm_wday], lt.tm_mday, BULAN_U[lt.tm_mon]);
  if (changed(cHd, sizeof cHd, b, full)) { gfx->fillRect(10, 12, 138, 34, COL_BG); aaText(b, 14, 36, aaFit(b, 134, AA_20, AA_16), COL_GOLD, COL_BG, -1); }
  snprintf(b, sizeof b, "%u", jewel);
  if (changed(cJw, sizeof cJw, b, full)) { aaDisc(229, 22, 8, C565(36, 36, 40), COL_BG); aaDisc(229, 22, 4, jewel, C565(36, 36, 40)); }
  {                                                                             // baterai (pojok kanan atas)
    int bp = battery::percent(); bool chg = battery::isCharging();
    snprintf(b, sizeof b, "%d%d", bp, chg);
    if (changed(cBt, sizeof cBt, b, full)) {
      uint16_t bc = chg ? COL_AGREEN : (bp < 20 ? COL_ARED : COL_TXT);
      char pc[8]; snprintf(pc, sizeof pc, "%d%%", bp);
      aaText(pc, 180, 28, AA_16, bc, COL_BG, 1, 40);        // baseline 28: tengah angka sejajar tengah ikon (y=22)
      aaRRect(186, 15, 28, 14, 4, COL_SUB, COL_BG);
      aaRRect(188, 17, 24, 10, 3, COL_BG, COL_SUB);
      int fw = max(4, 24 * bp / 100); aaRRect(188, 17, fw, 10, 3, bc, COL_BG);
      gfx->fillRect(214, 19, 2, 6, COL_SUB);
      if (chg) { gfx->fillTriangle(202, 17, 196, 23, 201, 23, COL_BG); gfx->fillTriangle(200, 27, 206, 21, 201, 21, COL_BG); }
    }
  }

  if (lt.tm_sec != lastSec) {                                                   // jam digambar sekali per detik
    lastSec = lt.tm_sec;
    snprintf(b, sizeof b, "%02d:%02d", lt.tm_hour, lt.tm_min);
    aaText(b, 120, 118, AA_T76, COL_TXT, COL_BG, 0, 216, (lt.tm_sec % 2) ? C565(88, 88, 92) : COL_TXT);
  }

  // ----- tanda vital berganti (kiri bawah): BPM -> SpO2 -> Suhu, ikon & gelombang bergerak
  static uint8_t vMode = 0; static uint32_t vModeT = 0, waveT = 0, iconT = 0; static bool beat = false; static uint32_t beatT = 0;
  uint32_t ms = millis();
  if (full) { vModeT = ms; waveT = iconT = 0; cHr[0] = 0; }
  if (vitalTap || ms - vModeT >= 4500) { vitalTap = false; vModeT = ms; vMode = (vMode + 1) % 3; gfx->fillRect(12, 150, 102, 112, COL_BG); cHr[0] = 0; waveT = iconT = 0; }
  bool valid; uint16_t vc; char val[20]; float rate = hr > 0 ? hr : 70;
  if (vMode == 0) { valid = hr > 0; bool ok = hr >= 50 && hr <= 100; vc = valid ? (ok ? C565(255, 55, 95) : COL_ARED) : C565(70, 70, 76); if (valid) snprintf(val, sizeof val, "%d bpm", hr); else strcpy(val, "-- bpm"); }
  else if (vMode == 1) { valid = spo2 > 0; vc = valid ? (spo2 >= 94 ? COL_CYAN : COL_ARED) : C565(70, 70, 76); if (valid) snprintf(val, sizeof val, "%d %%", spo2); else strcpy(val, "-- %"); }
  else { valid = tempC > 0; vc = valid ? (tempC < 37.5f ? COL_ORANGE : COL_ARED) : C565(70, 70, 76); if (valid) snprintf(val, sizeof val, "%.1f C", tempC); else strcpy(val, "-- C"); }
  snprintf(b, sizeof b, "%d|%u|%s", vMode, vc, val);
  if (changed(cHr, sizeof cHr, b, full)) { gfx->fillRect(12, 240, 102, 22, COL_BG); aaText(val, 62, 258, AA_20, valid ? COL_TXT : COL_SUB, COL_BG, 0, 96); iconT = 0; }
  if (vMode == 0) {
    uint32_t iv = hr > 0 ? 30000 / hr : 1000;
    if (iconT == 0 || ms - beatT >= iv) { beatT = ms; iconT = ms; beat = !beat; aaHeart(62, 180, beat ? 19.0f : 16.5f, 19.0f, vc, COL_BG); }
  } else if (ms - iconT >= 110 || iconT == 0) {
    iconT = ms;
    if (vMode == 1) aaDrop(62, 180, 17.0f + 1.6f * sinf(ms / 650.0f), 19.0f, vc, COL_BG);
    else aaThermo(62, 180, valid ? fminf(1.0f, fmaxf(0.05f, (tempC - 34.0f) / 7.0f)) + 0.025f * sinf(ms / 500.0f) : 0.1f, vc, COL_BG);
  }
  if (ms - waveT >= 70) { waveT = ms; waveStrip(vMode, rate, valid, vc); }

  // ----- jadwal berikutnya (kanan bawah)
  bool takenToday = lastTaken && sameDay(lastTaken, now);
  long sd = nextDose ? (long)(nextDose - now) : -1;
  char l1[32], l2[16], l3[32]; uint16_t c1 = COL_SUB, c3 = COL_AGREEN;
  struct tm nt = {}; if (nextDose) localtime_r(&nextDose, &nt);
  if (nextDose) snprintf(l2, sizeof l2, "%02d:%02d", nt.tm_hour, nt.tm_min); else strcpy(l2, "--:--");
  if (activeDose) { strcpy(l1, "WAKTUNYA"); c1 = COL_ARED; strcpy(l2, "Minum"); snprintf(l3, sizeof l3, "Telat %ld mnt", (long)((now - activeDose) / 60)); c3 = COL_ARED; }
  else {
    if (!in && seenEver && nextDose && sd <= PROX_LEAD_MIN * 60) { strcpy(l1, "Kotak jauh!"); c1 = COL_ARED; }
    else if (takenToday) { strcpy(l1, "Sudah minum"); c1 = COL_AGREEN; }
    else strcpy(l1, "Berikutnya");
    if (sd < 0) strcpy(l3, "--");
    else if (sd >= 3600) snprintf(l3, sizeof l3, "%ld jam %ld mnt", sd / 3600, (sd % 3600) / 60);
    else if (sd >= 60) snprintf(l3, sizeof l3, "%ld menit", sd / 60);
    else strcpy(l3, "Sebentar lagi");
    c3 = takenToday ? COL_SUB : COL_AGREEN;
  }
  snprintf(b, sizeof b, "%u|%s", c1, l1);
  if (changed(cL1, sizeof cL1, b, full)) aaText(l1, 124, 184, AA_16, c1, COL_BG, -1, 104);
  if (changed(cL2, sizeof cL2, l2, full)) aaText(l2, 124, 220, AA_32, COL_TXT, COL_BG, -1, 104);
  snprintf(b, sizeof b, "%u|%s", c3, l3);
  if (changed(cL3, sizeof cL3, b, full)) aaText(l3, 124, 248, aaFit(l3, 104, AA_20, AA_16), c3, COL_BG, -1, 104);
}

static void drawMain(bool full) {
  drawClock(full);
}

// ------------------------------------------------------------------ KELUHAN (tombol bulat)
static const Rc SYM_R[4] = {{14, 50, 104, 98}, {122, 50, 104, 98}, {14, 142, 104, 98}, {122, 142, 104, 98}};
static const Rc SYM_OK   = {34, 238, 172, 30};
static const char* SYM_L1[4] = {"Mual / Muntah", "Pusing / Lemas", "Gatal / Ruam", "Sesak Napas"};
static const char* SYM_VAL[4] = {"nausea_vomiting", "dizzy_weak", "itch_rash", "shortness_of_breath"};
static const uint16_t SYM_C[4] = {C565(255,214,10), C565(100,210,255), C565(255,100,140), C565(255,90,80)};

static void symFace(int i, int cx, int cy, int r, uint16_t ac) {
  aaDisc(cx, cy, r, ac, COL_BG);
  uint16_t d = C565(30, 22, 8); float k = r / 16.0f;
  int e = (int)(2 * k);
  gfx->fillCircle(cx - (int)(5 * k), cy - (int)(4 * k), e, d); gfx->fillCircle(cx + (int)(5 * k), cy - (int)(4 * k), e, d);
  if (i == 0) { for (int q = -7; q < 7; q += 4) { gfx->drawLine(cx + q * k, cy + 6 * k, cx + (q + 2) * k, cy + 9 * k, d); gfx->drawLine(cx + (q + 2) * k, cy + 9 * k, cx + (q + 4) * k, cy + 6 * k, d); gfx->drawLine(cx + q * k, cy + 6 * k + 1, cx + (q + 2) * k, cy + 9 * k + 1, d); gfx->drawLine(cx + (q + 2) * k, cy + 9 * k + 1, cx + (q + 4) * k, cy + 6 * k + 1, d); } }
  else if (i == 1) { gfx->drawCircle(cx, cy + 7 * k, 4 * k, d); gfx->drawCircle(cx, cy + 7 * k, 4 * k - 1, d); gfx->drawCircle(cx, cy + 7 * k, 2 * k, d); }
  else if (i == 2) { gfx->fillCircle(cx - 9 * k, cy + 3 * k, e / 2 + 1, d); gfx->fillCircle(cx + 9 * k, cy + 3 * k, e / 2 + 1, d); gfx->fillCircle(cx, cy + 11 * k, e / 2 + 1, d); gfx->fillRoundRect(cx - 5 * k, cy + 6 * k, 10 * k, 2, 1, d); }
  else { gfx->drawCircle(cx, cy + 8 * k, 3 * k, d); gfx->drawCircle(cx, cy + 8 * k, 3 * k - 1, d); gfx->fillRect(cx + 8 * k, cy + 1 * k, 5 * k, 2, d); gfx->fillRect(cx + 8 * k, cy + 6 * k, 5 * k, 2, d); }
}
static void drawSymptoms() {
  gfx->fillScreen(COL_BG);
  aaText("Ada keluhan?", 120, 36, AA_26, COL_TXT, COL_BG);
  for (int i = 0; i < 4; i++) {
    const Rc& r = SYM_R[i];
    int cx = r.x + r.w / 2, cy = r.y + 36;
    aaDisc(cx, cy, 36, C565(30, 30, 34), COL_BG);                              // lingkar halus di belakang
    symFace(i, cx, cy, 31, SYM_C[i]);
    aaText(SYM_L1[i], cx, r.y + 90, aaFit(SYM_L1[i], 108, AA_16, AA_16), COL_TXT, COL_BG);
  }
  aaRRect(SYM_OK.x, SYM_OK.y, SYM_OK.w, SYM_OK.h, 15, COL_AGREEN, COL_BG);
  aaText("Baik-baik saja", 120, SYM_OK.y + 21, AA_16, C565(0, 28, 8), COL_AGREEN);
  pageDotsA();
}

// ------------------------------------------------------------------ KONDISI + SOS
static const Rc SOS_R = {14, 228, 212, 32};          // dipendekkan: ruang untuk status pengukuran di atasnya
static void vGlyph(int i, int cx, int cy) {
  uint16_t w = COL_TXT;
  if (i == 0) { gfx->fillCircle(cx - 4, cy - 2, 4, w); gfx->fillCircle(cx + 4, cy - 2, 4, w); gfx->fillTriangle(cx - 8, cy, cx + 8, cy, cx, cy + 9, w); }
  else if (i == 1) { gfx->fillCircle(cx, cy + 3, 6, w); gfx->fillTriangle(cx - 5, cy, cx + 5, cy, cx, cy - 9, w); }
  else { gfx->fillRoundRect(cx - 3, cy - 10, 6, 14, 3, w); gfx->fillCircle(cx, cy + 6, 6, w); }
}
static void drawVitals(bool full) {
  static char cv[4][32];
  static const uint16_t VC[4] = {C565(255,55,95), C565(10,132,255), C565(255,159,10), C565(48,209,88)};
  const int RH = 50, Y0 = 6;
  if (full) {
    gfx->fillScreen(COL_BG);
    const char* lab[4] = {"Detak jantung", "Oksigen darah", "Suhu tubuh", "Langkah hari ini"};
    for (int i = 0; i < 4; i++) {
      int y = Y0 + i * RH;
      aaDisc(40, y + 26, 18, VC[i], COL_BG);
      if (i < 3) vGlyph(i, 40, y + 26);
      else { gfx->fillCircle(36, y + 16, 3, COL_TXT); gfx->fillRoundRect(33, y + 20, 7, 10, 3, COL_TXT); gfx->fillCircle(46, y + 22, 3, COL_TXT); gfx->fillRoundRect(43, y + 26, 7, 10, 3, COL_TXT); }
      aaText(lab[i], 70, y + 16, AA_16, COL_SUB, COL_BG, -1);
      if (i < 3) gfx->drawFastHLine(24, y + RH - 2, 192, C565(40, 40, 44));
    }
    aaRRect(SOS_R.x, SOS_R.y, SOS_R.w, SOS_R.h, 16, COL_ARED, COL_BG);
    aaText("SOS  Panggil PMO", 120, SOS_R.y + 23, AA_20, COL_TXT, COL_ARED);
    pageDotsA();
    memset(cv, 0, sizeof cv);
  }
  // ---- status pengukuran (kanan atas): Tempelkan / Mengukur / Selesai / Ketuk ukur
  {
    static char cs[32];
    if (full) cs[0] = 1;                                 // layar digambar ulang: paksa tulis status
    const char* st; uint16_t sc;
    if (!vit::d.hasMax)                         { st = ""; sc = COL_SUB; }
    else if (vit::d.measuring && !vit::d.finger) { st = "Tempelkan jam ke kulit"; sc = COL_ORANGE; }
    else if (vit::d.measuring && !vit::d.done)  { st = "Mengukur... tahan diam"; sc = C565(255, 214, 10); }
    else if (vit::d.done)                       { st = "Selesai - BOOT 2 dtk ulang"; sc = COL_AGREEN; }
    else                                        { st = "Tahan BOOT 2 dtk: ukur"; sc = COL_SUB; }
    if (strcmp(cs, st) != 0) { strcpy(cs, st); aaText(st, 120, 222, AA_16, sc, COL_BG, 0, 200); }
  }
  bool prov = vit::d.measuring && !vit::d.done;      // angka sementara: abu-abu sampai stabil
  char v[3][16];
  const char* none = vit::d.measuring ? "..." : "--";
  if (hr > 0) snprintf(v[0], 16, "%d bpm", hr); else strcpy(v[0], none);
  if (spo2 > 0) snprintf(v[1], 16, "%d %%", spo2); else strcpy(v[1], none);
  if (tempC > 0) snprintf(v[2], 16, "%.1f C", tempC); else strcpy(v[2], none);
  bool ok[3] = {hr <= 0 || (hr >= 50 && hr <= 100), spo2 <= 0 || spo2 >= 94, tempC <= 0 || tempC < 37.5f};
  for (int i = 0; i < 3; i++) {
    bool gray = prov && i < 2;
    char key[32]; snprintf(key, 32, "%d%d%s", ok[i], gray, v[i]);
    if (strcmp(cv[i], key) == 0) continue;
    strcpy(cv[i], key);
    aaText(v[i], 70, Y0 + i * RH + 44, AA_26, !ok[i] ? COL_ARED : gray ? COL_SUB : COL_TXT, COL_BG, -1, 150);
  }
  char ak[32]; snprintf(ak, 32, "%u|%.0f", (unsigned)steps, kcalNow());
  if (strcmp(cv[3], ak) != 0) {
    strcpy(cv[3], ak);
    char a1[16], a2[16]; snprintf(a1, 16, "%u", (unsigned)steps); snprintf(a2, 16, "%.0f kkal", kcalNow());
    int y = Y0 + 3 * RH;
    aaText(a1, 70, y + 44, AA_26, COL_TXT, COL_BG, -1, 80);
    aaText(a2, 226, y + 44, AA_16, COL_AGREEN, COL_BG, 1, 70);
    int pw = (int)(150.0f * min(1.0f, (float)steps / STEP_GOAL));                // bilah menuju target harian
    aaRRect(70, y + 48, 150, 4, 2, COL_CARD2, COL_BG);
    if (pw >= 4) aaRRect(70, y + 48, pw, 4, 2, COL_AGREEN, COL_CARD2);
  }
}

// ============================================================================
//  RENDER - OVERLAY (gaya Apple Watch)
// ============================================================================
static const Rc AL_MUTE = {14, 216, 104, 42}, AL_MENU = {122, 216, 104, 42};
static const Rc PX_CARRY = {14, 198, 212, 38}, PX_CLOSE = {14, 242, 212, 28};
static const Rc SOS_YES = {14, 188, 212, 44}, SOS_NO = {14, 238, 212, 34};
static const Rc DG_OK = {14, 214, 212, 44};
static const uint16_t RED_FLASH = C565(150, 18, 26), RED_FULL = C565(214, 38, 40);

static int alarmPhase(time_t now) {
  long el = (long)(now - activeDose);
  if (el >= ALARM_ESCALATE_MIN * 60) return 2;
  if (el >= ALARM_URGENT_MIN * 60) return 1;
  return 0;
}
static void pill(const Rc& r, const char* label, uint16_t fill, uint16_t tc, uint16_t bg, const AAFont& f = AA_20) {
  aaRRect(r.x, r.y, r.w, r.h, r.h / 2, fill, bg);
  aaText(label, r.x + r.w / 2, r.y + r.h / 2 + f.asc / 2, f, tc, fill);
}

// ------------------------------------------------------------------ PERASAAN (EDA + KESEPIAN)
static const Rc LON_BTN = {24, 220, 192, 34};
static const uint16_t STRESS_C[3] = {C565(48,209,88), C565(255,159,10), C565(255,69,58)};
static void drawFeel(bool full) {
  static char ce[48], cl[48];
  if (full) {
    gfx->fillScreen(COL_BG);
    aaText("Perasaan", 120, 32, AA_26, COL_TXT, COL_BG);
    aaRRect(14, 44, 212, 102, 16, COL_CARD, COL_BG);
    aaText("Tingkat stres (EDA)", 28, 66, AA_16, COL_SUB, COL_CARD, -1);
    aaRRect(14, 152, 212, 110, 16, COL_CARD, COL_BG);
    aaText("Rasa kesepian", 28, 174, AA_16, COL_SUB, COL_CARD, -1);
    pill(LON_BTN, "Isi kuesioner", COL_BLUE, COL_TXT, COL_CARD, AA_16);
    pageDotsA();
    ce[0] = cl[0] = 0;
  }
  // --- EDA
  const char* lv; uint16_t lc; char u[16], sub[32];
  if (stressLvl >= 0) { lv = eda::label(stressLvl); lc = STRESS_C[stressLvl]; }
  else { lv = eda::d.measuring ? "Mengukur..." : "--"; lc = COL_SUB; }
  if (edaUs > 0) snprintf(u, sizeof u, "%.1f uS", edaUs); else strcpy(u, "");
#if DEMO_EDA
  if (!eda::d.has && edaUs <= 0) strcpy(sub, "Tempelkan jari ke sensor");
  else
#endif
  if (!eda::d.has && edaUs <= 0) strcpy(sub, "Sensor GSR tidak ada");
  else if (eda::d.measuring && !eda::d.contact) strcpy(sub, "Tempelkan sensor ke kulit");
  else if (stressLvl >= 0) snprintf(sub, sizeof sub, "%.1f respons / menit", (float)eda::d.scrPerMin);
  else strcpy(sub, eda::d.measuring ? "Tetap tenang sebentar" : "Belum ada data");
  char k[48]; snprintf(k, sizeof k, "%s|%u|%s|%s", lv, lc, u, sub);
  if (strcmp(ce, k)) {
    strcpy(ce, k);
    aaText(lv, 28, 104, aaFit(lv, 120, AA_32, AA_26), lc, COL_CARD, -1, 124);
    aaText(u, 214, 104, AA_16, COL_TXT, COL_CARD, 1, 70);
    aaText(sub, 28, 132, AA_16, COL_SUB, COL_CARD, -1, 190);
  }
  // --- Kesepian (UCLA-3)
  char sc[16], dt[16] = "";
  uint16_t sCol = COL_SUB;
  if (lonScore >= 3) { snprintf(sc, sizeof sc, "%d/9 %s", lonScore, lonScore >= LONELY_CUTOFF ? "Tinggi" : "Rendah"); sCol = lonScore >= LONELY_CUTOFF ? COL_ORANGE : COL_AGREEN; }
  else strcpy(sc, "Belum diisi");
  if (lonAt) { struct tm t; localtime_r(&lonAt, &t); snprintf(dt, sizeof dt, "%d %s", t.tm_mday, BULAN[t.tm_mon]); }
  snprintf(k, sizeof k, "%s|%s", sc, dt);
  if (strcmp(cl, k)) {
    strcpy(cl, k);
    aaText(sc, 28, 208, AA_26, sCol, COL_CARD, -1, 186);
    aaText(dt, 214, 174, AA_16, COL_SUB, COL_CARD, 1, 80);
  }
}

// ------------------------------------------------------------------ KUESIONER UCLA-3 (overlay)
static const char* Q_TXT[3] = {
  "Seberapa sering Anda merasa kurang teman?",
  "Seberapa sering Anda merasa tersisih?",
  "Seberapa sering Anda merasa terasing dari orang lain?"};
static const char* Q_ANS[3] = {"Hampir tidak pernah", "Kadang-kadang", "Sering"};
static const Rc Q_R[3] = {{14, 146, 212, 38}, {14, 190, 212, 38}, {14, 234, 212, 38}};
static const Rc Q_LATER = {0, 0, 96, 40};
// Teks rata tengah dengan pindah baris per kata; kembalikan jumlah baris.
static int aaWrap(const char* s, int cx, int base, int lh, int maxW, const AAFont& f, uint16_t fg, uint16_t bg) {
  char line[64] = "", test[64]; int n = 0; const char* p = s;
  while (*p) {
    const char* e = p; while (*e && *e != ' ') e++;
    snprintf(test, sizeof test, "%s%s%.*s", line, line[0] ? " " : "", (int)(e - p), p);
    if (line[0] && aaWidth(f, test) > maxW) { aaText(line, cx, base + n++ * lh, f, fg, bg); snprintf(line, sizeof line, "%.*s", (int)(e - p), p); }
    else strcpy(line, test);
    p = *e ? e + 1 : e;
  }
  if (line[0]) aaText(line, cx, base + n++ * lh, f, fg, bg);
  return n;
}
static void startQuiz() { qIdx = 0; memset(qAns, 0, sizeof qAns); ov = OV_NONE; setOverlay(OV_QUIZ); hapticSet(H_ONESHOT_OK); }
static void drawQuiz() {
  gfx->fillScreen(COL_BG);
  aaText("Nanti", 18, 28, AA_16, COL_SUB, COL_BG, -1);
  char b[8]; snprintf(b, sizeof b, "%d/3", qIdx + 1);
  aaText(b, 222, 28, AA_16, COL_SUB, COL_BG, 1);
  aaText("Seminggu terakhir,", 120, 58, AA_16, COL_BLUE, COL_BG);
  aaWrap(Q_TXT[qIdx], 120, 86, 24, 220, AA_20, COL_TXT, COL_BG);
  for (int i = 0; i < 3; i++) pill(Q_R[i], Q_ANS[i], COL_CARD2, COL_TXT, COL_BG, aaFit(Q_ANS[i], 196, AA_20, AA_16));
}
static void quizAnswer(int v) {
  qAns[qIdx++] = v;
  if (qIdx < 3) { fullRedraw = true; return; }
  time_t now = time(nullptr);
  lonScore = qAns[0] + qAns[1] + qAns[2]; lonAt = now; lonSnooze = 0;
  bool nvsOk = prefs.putChar("lon", lonScore) && prefs.putLong64("lonT", (int64_t)now) &&
               prefs.putUChar("lq", qAns[0] | qAns[1] << 2 | qAns[2] << 4);
  bool fsOk = lonelySave(now, lonScore, qAns);
  if (!nvsOk) Serial.println("[SEPI] GAGAL simpan ke NVS");
  lonFlushNow = true;
  char v2[48]; snprintf(v2, sizeof v2, "%d/9 q=%d,%d,%d %s", lonScore, qAns[0], qAns[1], qAns[2], lonScore >= LONELY_CUTOFF ? "lonely" : "not_lonely");
  queueEvent("loneliness_ucla3", v2);
  char sub[20]; snprintf(sub, sizeof sub, "Skor %d/9", lonScore);
  if (nvsOk || fsOk) toast("Terima kasih", lonScore >= LONELY_CUTOFF ? COL_ORANGE : COL_AGREEN, -1, sub);
  else toast("Gagal simpan", COL_ARED, -1, sub);
}

static void drawAlarm(bool flash) {
  time_t now = time(nullptr); struct tm lt; localtime_r(&now, &lt);
  int ph = alarmPhase(now);
  uint16_t bg = ph > 0 ? C565(60, 8, 10) : COL_BG, ac = ph == 0 ? COL_ORANGE : COL_ARED;
  gfx->fillScreen(bg);
  aaDisc(120, 56, 40, ac, bg);
  drawCapsule(120, 56, 50, 24, C565(40, 30, 20), COL_TXT);
  const char *l1, *l2; char info[40];
  long el = (long)(now - activeDose) / 60;
  if (ph == 0)      { l1 = "Waktunya"; l2 = "Minum Obat TBC"; snprintf(info, 40, "Pukul %02d:%02d - ambil dari kotak", lt.tm_hour, lt.tm_min); }
  else if (ph == 1) { l1 = "Segera!"; l2 = "Minum obat Anda"; snprintf(info, 40, "Terlambat %ld menit", el); }
  else              { l1 = "Terlambat!"; l2 = "PMO diberi tahu"; snprintf(info, 40, "Terlambat %ld menit", el); }
  aaText(l1, 120, 128, AA_32, COL_TXT, bg);
  aaText(l2, 120, 162, AA_26, ph == 0 ? COL_SUB : C565(255, 150, 140), bg);
  aaText(info, 120, 192, aaFit(info, 220, AA_16, AA_16), COL_SUB, bg);
  pill(AL_MUTE, "Diam", COL_CARD2, COL_TXT, bg); pill(AL_MENU, "SOS", COL_ARED, COL_TXT, bg);
}

static void drawTaken() {
  time_t t = lastTaken ? lastTaken : time(nullptr); struct tm lt; localtime_r(&t, &lt);
  gfx->fillScreen(COL_BG);
  aaDisc(120, 80, 54, COL_AGREEN, COL_BG);
  drawCheck(120, 80, 28, COL_TXT);
  aaText("Obat Sudah", 120, 170, AA_32, COL_TXT, COL_BG);
  aaText("Diambil", 120, 206, AA_32, COL_TXT, COL_BG);
  char b[24]; snprintf(b, 24, "%02d:%02d WIB", lt.tm_hour, lt.tm_min);
  aaText(b, 120, 244, AA_20, COL_AGREEN, COL_BG);
}

static void drawDanger(bool flash) {
  struct tm lt; localtime_r(&dangerTakenAt, &lt);
  uint16_t bg = flash ? RED_FULL : RED_FLASH;
  gfx->fillScreen(bg);
  gfx->fillTriangle(120, 18, 78, 86, 162, 86, COL_TXT);
  gfx->fillRect(117, 38, 6, 26, bg); gfx->fillCircle(120, 74, 4, bg);
  aaText("BAHAYA!", 120, 138, AA_32, COL_TXT, bg);
  aaText("Anda sudah minum", 120, 170, AA_20, COL_TXT, bg);
  char b[32]; snprintf(b, 32, "obat pukul %02d:%02d", lt.tm_hour, lt.tm_min);
  aaText(b, 120, 196, AA_20, COL_TXT, bg);
  aaRRect(DG_OK.x, DG_OK.y, DG_OK.w, DG_OK.h, 22, COL_TXT, bg);
  aaText("Mengerti", 120, DG_OK.y + 29, AA_20, RED_FULL, COL_TXT);
}

static void drawProx() {
  gfx->fillScreen(COL_BG);
  aaDisc(120, 52, 34, COL_ORANGE, COL_BG);
  gfx->drawRoundRect(98, 38, 44, 28, 6, COL_TXT); gfx->drawRoundRect(99, 39, 42, 26, 5, COL_TXT);
  gfx->fillRect(118, 44, 4, 11, COL_TXT); gfx->fillCircle(120, 60, 2, COL_TXT);
  aaText("Kotak Obat", 120, 122, AA_32, COL_TXT, COL_BG);
  aaText("Tertinggal!", 120, 156, AA_32, COL_ORANGE, COL_BG);
  aaText("Jadwal obat sebentar lagi", 120, 184, AA_16, COL_SUB, COL_BG);
  pill(PX_CARRY, "Obat Dibawa Manual", COL_ORANGE, C565(30, 16, 0), COL_BG, AA_16);
  pill(PX_CLOSE, "Tutup", COL_CARD2, COL_TXT, COL_BG, AA_16);
}

static void drawSos(int left, bool full = true) {
  if (full) {
  gfx->fillScreen(COL_BG);
  aaText("Kirim SOS", 120, 38, AA_26, COL_TXT, COL_BG);
  aaText("ke PMO?", 120, 66, AA_26, COL_ARED, COL_BG);
  }
  aaRing(120, 126, 46, 12, (float)left / SOS_COUNTDOWN_S, COL_ARED, T_RED, COL_BG);
  char b[4]; snprintf(b, 4, "%d", left);
  aaText(b, 120, 140, AA_32, COL_TXT, COL_BG);
  if (full) { pill(SOS_YES, "Kirim Sekarang", COL_ARED, COL_TXT, COL_BG); pill(SOS_NO, "Batal", COL_CARD2, COL_TXT, COL_BG); }
}

static void drawToast() {
  gfx->fillScreen(COL_BG);
  if (toastSym >= 0 && toastSym < 4) symFace(toastSym, 120, 84, 46, toastCol);       // wajah keluhan yang baru dipilih
  else { aaDisc(120, 84, 46, toastCol, COL_BG); drawCheck(120, 84, 24, COL_TXT); }
  aaText(toastMsg, 120, 176, aaFit(toastMsg, 224, AA_26, AA_20), COL_TXT, COL_BG);
  if (toastSub[0]) {
    int w = aaWidth(AA_20, toastSub) + 26, x = 120 - w / 2;
    aaDisc(x + 9, 205, 9, COL_AGREEN, COL_BG);
    for (int o = 0; o < 2; o++) { gfx->drawLine(x + 4, 205 + o, x + 8, 209 + o, COL_BG); gfx->drawLine(x + 8, 209 + o, x + 14, 201 + o, COL_BG); }
    aaText(toastSub, x + 24, 212, AA_20, COL_AGREEN, COL_BG, -1);
  }
}

// ============================================================================
//  TIK 1 DETIK : logika utama
// ============================================================================
static void secondTick() {
  time_t now = time(nullptr);
  computeDoses(now);
  uint32_t ms = millis();

  // --- Alarm bertingkat ---
  if (activeDose) {
    int ph = alarmPhase(now);
    static int lastPh = -1; static time_t lastDose = 0;
    if (lastDose != activeDose) { lastDose = activeDose; lastPh = -1; alarmHiddenUntil = 0; hapticMuteUntil = 0; queueEvent("alarm_start", "T+0"); }
    if (ph != lastPh) {
      if (lastPh >= 0) { hapticMuteUntil = 0; alarmHiddenUntil = 0; }
      if (ph == 1) queueEvent("alarm_urgent", "T+10");
      lastPh = ph;
    }
    if (ph == 2 && escFor != activeDose) {            // T+20 -> eskalasi ke PMO
      escFor = activeDose; prefs.putLong64("esc", (int64_t)escFor);
      queueEvent("escalate_pmo", "T+20_no_response");
    }
    if (ov < OV_ALARM && !(ov == OV_TOAST && ms - ovSince < 3500) && (int32_t)(ms - alarmHiddenUntil) >= 0) setOverlay(OV_ALARM);   // notifikasi terus tampil sampai obat diambil
  } else if (ov == OV_ALARM) clearOverlay();

  // --- Peringatan kotak tertinggal ---
  bool inPreWindow = nextDose && (nextDose - now) <= PROX_LEAD_MIN * 60 && (nextDose - now) > 0;
  time_t target = activeDose ? activeDose : (inPreWindow ? nextDose : 0);
  if (target && carryFor != target && !boxInRange() && ms - bootMs > 20000 && now - lastProxAlert > 300) {
    lastProxAlert = now;
    queueEvent("box_left_behind", "out_of_range");
    if (ov < OV_PROX) { setOverlay(OV_PROX); hapticSet(H_ONESHOT_PROX); }
  }

  // --- Skala kesepian: tawarkan tiap LONELY_EVERY_DAYS hari, jam 09-20, saat tidak ada alarm ---
  if (timeValid() && ov == OV_NONE && !activeDose && ms - bootMs > 60000 && now >= lonSnooze &&
      (!lonAt || now - lonAt >= LONELY_EVERY_DAYS * 86400L)) {
    struct tm lt; localtime_r(&now, &lt);
    if (lt.tm_hour >= 9 && lt.tm_hour < 20) { lonSnooze = now + 3 * 3600; startQuiz(); }
  }

  // --- Overlay auto-dismiss ---
  if (ov == OV_TAKEN && ms - ovSince > 20000) clearOverlay();
  if (ov == OV_TOAST && ms - ovSince > 3500) clearOverlay();
  if (ov == OV_PROX && ms - ovSince > 40000) clearOverlay();
  if (ov == OV_DANGER && ms - ovSince > 60000) clearOverlay();
  if (ov == OV_SOS) {
    int left = SOS_COUNTDOWN_S - (int)((ms - ovSince) / 1000);
    if (left <= 0) { queueEvent("sos", "auto_confirmed"); toast("SOS Terkirim", COL_RED); }
    else drawSos(left, false);   // parsial: cincin+angka saja, supaya sentuhan tidak terblokir
  }

  // --- Haptic ---
  if (ov == OV_DANGER) hapticSet(H_DANGER);
  else if (activeDose && (int32_t)(ms - hapticMuteUntil) >= 0 && ov != OV_SOS) hapticSet(alarmPhase(now) == 0 ? H_GENTLE : H_URGENT);
  else if (hMode == H_GENTLE || hMode == H_URGENT || hMode == H_DANGER) hapticSet(H_NONE);

  // --- Vital ---
  static uint32_t lastV = 0;
  if (ms - lastV > 4000) { lastV = ms; readVitals(); }
  activityDaily(now);
  static uint32_t lastStepSave = 0;
  if (ms - lastStepSave > 60000) { lastStepSave = ms; activitySave(); }

  // --- Simpan jam, WiFi, sync ---
  static uint32_t lastSave = 0, lastNet = 0, lastStat = 0;
  if (ms - lastSave > 300000) { lastSave = ms; prefs.putLong64("clk", (int64_t)now); }
  if (WIFI_SSID[0]) {
    if (ms - lastNet > 30000) {
      lastNet = ms;
      if (WiFi.status() != WL_CONNECTED) WiFi.begin(WIFI_SSID, WIFI_PASS);
      else { syncQueue(); lonelyFlush(); keluhanFlush(); }
    }
    if (WiFi.status() == WL_CONNECTED && ms - lastStat > 300000) {
      lastStat = ms;
      char ts[32], tk[32] = "", nx[32] = "", lo[32] = ""; isoNow(ts, 32);
      if (lonAt) isoNow(lo, 32, lonAt);
      if (lastTaken) isoNow(tk, 32, lastTaken);
      if (nextDose) isoNow(nx, 32, nextDose);
      char js[1100];
      snprintf(js, sizeof js,
        "{\"patient_id\":\"%s\",\"device_type\":\"smartwatch\",\"timestamp\":\"%s\","
        "\"medication_status\":{\"current_day\":%d,\"total_days\":%u,\"next_schedule\":\"%s\",\"is_taken_today\":%s,\"taken_timestamp\":\"%s\"},"
        "\"proximity_alert\":{\"box_in_range\":%s,\"rssi_signal\":%d,\"manual_carry_override\":%s},"
        "\"biometrics\":{\"heart_rate_bpm\":%d,\"spo2_percentage\":%d,\"body_temp_celsius\":%.1f},"
        "\"battery\":{\"percent\":%d,\"charging\":%s},\"activity\":{\"steps\":%u,\"distance_m\":%.0f,\"calories_kcal\":%.0f},"
        "\"mental\":{\"eda_microsiemens\":%.2f,\"scr_per_min\":%.1f,\"stress_level\":\"%s\",\"loneliness_ucla3\":%d,\"loneliness_timestamp\":\"%s\"},"
        "\"quick_symptom_report\":\"none\"}",
        PATIENT_ID, ts, currentDay(now), totalDays, nx, (lastTaken && sameDay(lastTaken, now)) ? "true" : "false", tk,
        boxInRange() ? "true" : "false", boxRssi, carryFor ? "true" : "false", hr, spo2, tempC, battery::percent(), battery::isCharging() ? "true" : "false", (unsigned)steps, distM(), kcalNow(),
        edaUs, (float)eda::d.scrPerMin, eda::code(stressLvl), lonScore, lo);
      httpPost("/status", js);
    }
  }
  if (lonFlushNow && WiFi.status() == WL_CONNECTED) { lonFlushNow = false; lonelyFlush(); }
  if (kelFlushNow && WiFi.status() == WL_CONNECTED) { kelFlushNow = false; keluhanFlush(); }
  static uint32_t lastFb = 0;
  static time_t lonPushed = -1;
  if (FIREBASE_URL[0] && WiFi.status() == WL_CONNECTED && (ms - lastFb > 20000 || lonPushed != lonAt)) {
    lonPushed = lonAt;
    lastFb = ms;
    char js[280];
    snprintf(js, sizeof js, "{\"hr\":%d,\"spo2\":%d,\"temp\":%.1f,\"bat\":%d,\"steps\":%u,\"eda\":%.2f,\"stress\":%d,\"lonely\":%d,\"lonely_ts\":%ld,\"ts\":%ld}",
             hr, spo2, tempC, battery::percent(), (unsigned)steps, edaUs, stressLvl, lonScore, (long)lonAt, (long)now);
    fbPutWatch(js);
  }
  static bool ntpSet = false;
  if (WiFi.status() == WL_CONNECTED && !ntpSet) { configTime(7 * 3600, 0, "pool.ntp.org", "time.google.com"); ntpSet = true; }

  // --- Layar: redup & mati otomatis ---
  bool needAwake = (ov == OV_ALARM || ov == OV_DANGER || ov == OV_SOS);
  if (needAwake) lastTouchMs = ms;
  uint32_t idle = ms - lastTouchMs;
  if (screenOn && idle > SCREEN_OFF_MS && ov == OV_QUIZ) clearOverlay();       // tidak dijawab -> ditawarkan lagi 3 jam lagi
  if (screenOn && idle > SCREEN_OFF_MS) { screenOn = false; ledcWrite(PIN_LCD_BL, 0); gfx->displayOff(); setCpuFrequencyMhz(80); }
  else if (screenOn && !screenDim && idle > SCREEN_DIM_MS) { screenDim = true; ledcWrite(PIN_LCD_BL, BRIGHT_DIM); }
}

// ============================================================================
//  INPUT
// ============================================================================
static void onTap(int x, int y) {
  switch (ov) {
    case OV_ALARM:
      if (hit(AL_MUTE, x, y)) { hapticMuteUntil = alarmHiddenUntil = millis() + 60000; hapticSet(H_NONE); clearOverlay(); }   // Diam: getar & layar alarm disembunyikan 60 dtk
      else if (hit(AL_MENU, x, y)) { setOverlay(OV_SOS); hapticSet(H_ONESHOT_PROX); }
      return;
    case OV_PROX: {
      if (hit(PX_CARRY, x, y)) {
        time_t now = time(nullptr); computeDoses(now);
        carryFor = activeDose ? activeDose : nextDose; prefs.putLong64("carry", (int64_t)carryFor);
        queueEvent("manual_carry", "one_dose_in_pocket");
        toast("Tercatat", COL_GOLD);
      } else if (hit(PX_CLOSE, x, y)) clearOverlay();
      return; }
    case OV_SOS:
      if (hit(SOS_YES, x, y)) { queueEvent("sos", "user_confirmed"); toast("SOS Terkirim", COL_RED); }
      else if (hit(SOS_NO, x, y)) { clearOverlay(); }
      return;
    case OV_DANGER: if (hit(DG_OK, x, y)) clearOverlay(); return;
    case OV_TOAST: if (millis() - ovSince < 600) return; clearOverlay(); return;
    case OV_TAKEN: clearOverlay(); return;
    case OV_QUIZ:
      if (millis() - ovSince < 500) return;                       // cegah ketukan tak sengaja saat muncul
      if (hit(Q_LATER, x, y)) { lonSnooze = time(nullptr) + 3 * 3600; queueEvent("loneliness_ucla3", "postponed"); clearOverlay(); return; }
      for (int i = 0; i < 3; i++) if (hit(Q_R[i], x, y)) { quizAnswer(i + 1); return; }
      return;
    default: break;
  }
  if (page == 1) {
    if (hit(SYM_OK, x, y)) { queueEvent("symptom", "none"); toast("Baik-baik saja", COL_AGREEN, 4, "Tercatat"); return; }
    for (int i = 0; i < 4; i++) if (hit(SYM_R[i], x, y)) {
      queueEvent("symptom", SYM_VAL[i]); toast(SYM_L1[i], SYM_C[i], i, "Terkirim ke PMO");
      return;
    }
  } else if (page == 0) {
    if (x < 116 && y > 150) vitalTap = true;
  } else if (page == 2) {
    if (hit(SOS_R, x, y)) { setOverlay(OV_SOS); hapticSet(H_ONESHOT_PROX); }
  } else if (page == 3) {
    if (hit(LON_BTN, x, y)) startQuiz();
    else if (y > 44 && y < 146) eda::d.reqNow = true;
  }
}
static void handleTouch() {
  TouchEv e;
  if (!pollTouch(e)) return;
  bool wasOff = !screenOn;
  wakeScreen();
  if (wasOff && ov == OV_NONE) return;       // sentuhan pertama hanya membangunkan layar
  hapticSet(H_ONESHOT_TAP);
  if (ov != OV_NONE) { if (e.g == G_TAP) onTap(e.x, e.y); return; }
  if (e.g == G_LEFT && page < NPAGE - 1) { page++; fullRedraw = true; }
  else if (e.g == G_RIGHT && page > 0) { page--; fullRedraw = true; }
  else if (e.g == G_TAP) onTap(e.x, e.y);
}

// Tombol BOOT: klik singkat (dilepas < 2 dtk) = ganti halaman / tutup overlay.
//              tahan 2 dtk = buka halaman Kondisi dan ukur ulang BPM, SpO2, suhu.
#define BOOT_HOLD_MS 2000
static void handleButton() {
  static bool prev = true, held = false; static uint32_t t0 = 0, last = 0;
  bool v = digitalRead(PIN_BTN_BOOT);
  uint32_t ms = millis();
  if (!v && prev) { t0 = ms; held = false; }
  if (!v && !held && ms - t0 >= BOOT_HOLD_MS) {
    held = true;
    if (ov == OV_NONE || ov == OV_TOAST) {
      wakeScreen();
      if (ov == OV_TOAST) clearOverlay();
      if (page != 2) { page = 2; fullRedraw = true; }
      vit::d.reqNow = true;                     // diabaikan bila sedang mengukur
      Serial.println("[BOOT] tahan 2 dtk -> ukur ulang");
    }
  }
  if (v && !prev && !held && ms - t0 > 30 && ms - last > 250) {
    last = ms;
    bool wasOff = !screenOn || screenDim; wakeScreen();
    if (!wasOff) { if (ov != OV_NONE) clearOverlay(); else { page = (page + 1) % NPAGE; fullRedraw = true; } }
  }
  prev = v;
}

// Gerbang daya: ESP hanya "hidup" jika PWR ditahan PWR_HOLD_MS. Dipakai saat menyala & setelah dimatikan.
// Mode baterai : BAT_EN belum di-HIGH-kan, jadi tombol dilepas sebelum waktunya = daya putus sendiri.
// Mode USB     : daya tak bisa diputus -> tidur ringan (light sleep) sampai PWR ditahan lagi.
static void powerHoldGate() {
  for (;;) {
    if (digitalRead(PIN_BTN_PWR) != LOW) {          // tombol belum ditekan: tidur sampai ditekan
      gpio_wakeup_enable((gpio_num_t)PIN_BTN_PWR, GPIO_INTR_LOW_LEVEL);
      esp_sleep_enable_gpio_wakeup();
      esp_light_sleep_start();
    }
    uint32_t t0 = millis();
    while (digitalRead(PIN_BTN_PWR) == LOW && millis() - t0 < PWR_HOLD_MS) delay(10);
    if (millis() - t0 >= PWR_HOLD_MS) return;       // ditahan cukup lama -> nyala
    delay(30);
    if (digitalRead(PIN_BTN_PWR) != LOW) {          // dilepas terlalu cepat
      digitalWrite(PIN_BAT_EN, LOW);                // mode baterai: daya putus di sini
      delay(100);
    }
  }
}
static void powerOff() {
  ledcWrite(PIN_LCD_BL, 0); gfx->displayOff();
  while (digitalRead(PIN_BTN_PWR) == LOW) delay(10);   // tunggu tombol dilepas
  delay(50);
  digitalWrite(PIN_BAT_EN, LOW);                       // mode baterai: daya putus di sini
  powerHoldGate();                                     // mode USB: tunggu tahan 3 dtk lagi
  ESP.restart();
}
static void handlePwrButton() {
  static bool prev = false; static uint32_t t0 = 0; static bool held = false;
  bool down = digitalRead(PIN_BTN_PWR) == LOW;
  uint32_t ms = millis();
  if (down && !prev) { t0 = ms; held = false; }
  if (down && !held && ms - t0 >= PWR_HOLD_MS) { held = true; powerOff(); }
  if (!down && prev && !held && ms - t0 > 30 && ms - t0 < PWR_HOLD_MS) {   // klik singkat
    if (screenOn) { screenOn = false; ledcWrite(PIN_LCD_BL, 0); gfx->displayOff(); setCpuFrequencyMhz(80); }
    else wakeScreen();
  }
  prev = down;
}

static void handleSerial() {
  if (!Serial.available()) return;
  String c = Serial.readStringUntil('\n'); c.trim();
  time_t now = time(nullptr);
  if (c == "taken") markTaken();
  else if (c == "open") onBoxOpened();
  else if (c == "near") simProx = 0;
  else if (c == "far") simProx = 1;
  else if (c == "auto") simProx = -1;
  else if (c == "sos") setOverlay(OV_SOS);
  else if (c == "untake") { lastTaken = 0; prefs.putLong64("lt", 0); escFor = 0; carryFor = 0; }
  else if (c.startsWith("sched ")) {
    int h, m; if (sscanf(c.c_str() + 6, "%d:%d", &h, &m) == 2) { sched[0] = h * 60 + m; schedN = 1; saveSched(); installT = now - 86400; }
  } else if (c.startsWith("day ")) { int d = c.substring(4).toInt(); startDay = now - (long)(d - 1) * 86400; prefs.putLong64("start", (int64_t)startDay); }
  else if (c.startsWith("time ")) {
    struct tm t = {}; int Y, M, D, h, m, s;
    if (sscanf(c.c_str() + 5, "%d-%d-%d %d:%d:%d", &Y, &M, &D, &h, &m, &s) == 6) {
      t.tm_year = Y - 1900; t.tm_mon = M - 1; t.tm_mday = D; t.tm_hour = h; t.tm_min = m; t.tm_sec = s; t.tm_isdst = 0;
      setClock(mktime(&t));
    }
  } else if (c.startsWith("batcal")) {
    if (c.indexOf("reset") > 0) { battery::calibrateReset(); Serial.println("batcal: bawaan"); }
    else { float v = c.substring(6).toFloat(); Serial.println(battery::calibrate(v) ? "batcal ok" : "batcal gagal (dicas / nilai aneh)"); }
  } else if (c == "ukur") { vit::d.reqNow = true;
  } else if (c == "eda") { eda::d.reqNow = true; Serial.printf("eda ada=%d ukur=%d kontak=%d adc10=%u uS=%.2f scl=%.2f scr/mnt=%.1f stres=%s\n", eda::d.has, eda::d.measuring, eda::d.contact, (unsigned)eda::d.adc, (float)eda::d.us, (float)eda::d.scl, (float)eda::d.scrPerMin, eda::label(eda::d.stress));
  } else if (c == "sepi") { startQuiz();
  } else if (c == "sepi log") {
    Serial.printf("NVS: skor=%d waktu=%ld jawaban=0x%02X | tertunda kirim: %d\n", lonScore, (long)lonAt, prefs.getUChar("lq", 0), lonelyPending());
    File f = LittleFS.open("/lonely_hist.jsonl", FILE_READ);
    if (f) { while (f.available()) Serial.println(f.readStringUntil('\n')); f.close(); } else Serial.println("(riwayat kosong)");
  } else if (c == "imu") { Serial.printf("IMU addr=0x%02X accel=%.2f g gyro=%.1f dps langkah=%u\n", imuAddr, imuMag, imuGyro, (unsigned)steps);
  } else if (c.startsWith("steps ")) { steps = c.substring(6).toInt(); activitySave();
  } else if (c.startsWith("profile ")) {
    float w, h; if (sscanf(c.c_str() + 8, "%f %f", &w, &h) == 2 && w > 20 && w < 200 && h > 100 && h < 230) { userKg = w; userCm = h; prefs.putFloat("kg", w); prefs.putFloat("cm", h); }
  } else if (c == "status") {
    Serial.printf("max=%d mlx=%d mengukur=%d ir=%u hr=%.0f spo2=%.0f suhu=%.1f\n", vit::d.hasMax, vit::d.hasMlx, vit::d.measuring, (unsigned)vit::d.ir, (float)vit::d.hr, (float)vit::d.spo2, (float)vit::d.temp);
    Serial.printf("bat=%d%% pin=%dmV chg=%d\n", battery::percent(), battery::pinMillivolts(), battery::isCharging());
    Serial.printf("imu=0x%02X mag=%.2fg steps=%u jarak=%.0fm kkal=%.0f (BB %.0f TB %.0f)\n", imuAddr, imuMag, (unsigned)steps, distM(), kcalNow(), userKg, userCm);
    char ts[32]; isoNow(ts, 32);
    Serial.printf("now=%s active=%ld next=%ld taken=%ld box=%d rssi=%d ov=%d\n", ts, (long)activeDose, (long)nextDose, (long)lastTaken, boxInRange(), boxRssi, ov);
  }
  fullRedraw = true;
}

// ---- splash: logo ARTA-C dirakit per lapisan, sama dengan splash Layar CYD (ui.cpp build_boot)
//      aset: splash_logo.h, dibuat ui3d/buat_splash_watch.py. Dirender ke kanvas lalu dikirim utuh per frame.
static float clamp01f(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }
static float eOut(float t)    { t = clamp01f(t); return 1 - (1 - t) * (1 - t) * (1 - t); }
static float eInOut(float t)  { t = clamp01f(t); return t < .5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2; }
static float eOver(float t)   { t = clamp01f(t); float c1 = 1.70158f, c3 = c1 + 1; return 1 + c3 * powf(t - 1, 3) + c1 * powf(t - 1, 2); }
static float eBounce(float t) {
  t = clamp01f(t); const float n = 7.5625f, d = 2.75f;
  if (t < 1 / d) return n * t * t;
  if (t < 2 / d) { t -= 1.5f / d; return n * t * t + .75f; }
  if (t < 2.5f / d) { t -= 2.25f / d; return n * t * t + .9375f; }
  t -= 2.625f / d; return n * t * t + .984375f;
}
static inline uint16_t blend565(uint16_t d, uint16_t s, uint8_t a) {
  uint32_t dr = d >> 11, dg = (d >> 5) & 63, db = d & 31, sr = s >> 11, sg = (s >> 5) & 63, sb = s & 31;
  dr += ((sr - dr) * a) >> 8; dg += ((sg - dg) * a) >> 8; db += ((sb - db) * a) >> 8;
  return (uint16_t)((dr << 11) | (dg << 5) | db);
}
// gambar satu lapisan: opa 0-255, zoom (1 = ukuran asli, dari tengah lapisan), dy geser vertikal
static void splLayer(uint16_t* fb, const SplLayer& L, int opa, float zoom, int dy) {
  if (opa <= 0 || zoom <= 0.02f) return;
  float cx = L.x + L.w / 2.0f, cy = L.y + dy + L.h / 2.0f;
  int x0 = (int)floorf(cx - L.w * zoom / 2), x1 = (int)ceilf(cx + L.w * zoom / 2);
  int y0 = (int)floorf(cy - L.h * zoom / 2), y1 = (int)ceilf(cy + L.h * zoom / 2);
  if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > SPL_W) x1 = SPL_W; if (y1 > SPL_H) y1 = SPL_H;
  float inv = 1.0f / zoom;
  for (int y = y0; y < y1; y++) {
    int sy = (int)((y + .5f - cy) * inv + L.h / 2.0f); if (sy < 0 || sy >= L.h) continue;
    const uint16_t* cr = L.c + sy * L.w; const uint8_t* ar = L.a + sy * L.w; uint16_t* row = fb + y * SPL_W;
    for (int x = x0; x < x1; x++) {
      int sx = (int)((x + .5f - cx) * inv + L.w / 2.0f); if (sx < 0 || sx >= L.w) continue;
      uint32_t a = (uint32_t)ar[sx] * opa / 255; if (!a) continue;
      row[x] = a >= 250 ? cr[sx] : blend565(row[x], cr[sx], a);
    }
  }
}
static bool splashLogo() {
  Arduino_Canvas* cv = new Arduino_Canvas(SW, SH, gfx, 0, 0);
  if (!cv->begin(GFX_SKIP_OUTPUT_BEGIN)) { delete cv; return false; }
  uint16_t* fb = cv->getFramebuffer();
  if (!fb) { delete cv; return false; }
  const uint32_t TOTAL = 5400, FADE = 350;                   // CYD: beranda muncul di 5,6 dtk
  uint32_t t0 = millis();
  for (;;) {
    uint32_t t = millis() - t0;
    if (t > TOTAL) break;
    memcpy(fb, spl_bg, sizeof spl_bg);
    // lapisan logo: (lapisan, mulai ms, lama ms, zoom awal /256, dy awal)  = layer() di ui.cpp
    struct { uint8_t i; uint16_t d, ms; uint16_t z0; int8_t dy; } A[] = {
      {SPL_ARCH, 0, 450, 190, 0}, {SPL_INNER, 550, 300, 0, 34}};             // kaki A membesar, bentuk dalam memantul naik
    for (auto& a : A) {
      if (t < a.d) continue;
      float u = (float)(t - a.d);
      int opa = (int)(255 * eOut(u / a.ms));
      float z = a.z0 ? (a.z0 + (256 - a.z0) * eOver(u / (a.ms + 250))) / 256.0f : 1.0f;
      int dy = a.dy ? (int)(a.dy * (1 - eBounce(u / (a.ms + 350)))) : 0;
      if (a.i == SPL_INNER && t >= 1700) {                                    // berdenyut terus selama memuat
        float ph = fmodf((t - 1700) / 900.0f, 2.0f); float k = eInOut(ph < 1 ? ph : 2 - ph); opa = (int)(255 - 145 * k);
      }
      splLayer(fb, SPL[a.i], opa, z, (int)(dy * 1.1f));
    }
    for (int i = 0; i < 6; i++) {                                             // huruf muncul berurutan dari bawah
      uint32_t d = 1500 + i * 110; if (t < d) continue;
      float u = (float)(t - d);
      splLayer(fb, SPL[SPL_CH_A1 + i], (int)(255 * eOut(u / 300)), 1.0f, (int)(11 * (1 - eOut(u / 400))));
    }
    if (t >= 2300) splLayer(fb, SPL[SPL_SUB], (int)(255 * eOut((t - 2300) / 400.0f)), 1.0f, 0);
    {                                                                         // bilah progres
      cv->fillRoundRect(SPL_BAR_X, SPL_BAR_Y, SPL_BAR_W, SPL_BAR_H, 3, C565(52, 78, 150));
      int bw = t >= 2300 ? (int)(SPL_BAR_W * eInOut((t - 2300) / 2600.0f)) : 0;
      if (bw >= 4) cv->fillRoundRect(SPL_BAR_X, SPL_BAR_Y, bw, SPL_BAR_H, 3, C565(95, 162, 255));
    }
    if (t >= 2500) splLayer(fb, SPL[SPL_CONN], (int)(255 * eOut((t - 2500) / 400.0f)), 1.0f, 0);
    // lampu: naik di awal, redup di akhir (transisi halus ke jam berlatar hitam)
    float bl = t < 300 ? t / 300.0f : (t > TOTAL - FADE ? (TOTAL - t) / (float)FADE : 1.0f);
    ledcWrite(PIN_LCD_BL, (int)(BRIGHT_NORM * clamp01f(bl)));
    cv->flush();
  }
  delete cv;
  gfx->fillScreen(COL_BG);
  return true;
}

// ---- cadangan bila memori kanvas tidak cukup: gambar akhir splash tanpa animasi
static void splash() {
  gfx->draw16bitRGBBitmap(0, 0, (uint16_t*)spl_bg, SW, SH);
  ledcWrite(PIN_LCD_BL, BRIGHT_NORM);
  delay(1500);
}

// ============================================================================
//  SETUP / LOOP
// ============================================================================
void setup() {
  pinMode(PIN_BTN_PWR, INPUT_PULLUP);
  pinMode(PIN_BAT_EN, OUTPUT); digitalWrite(PIN_BAT_EN, LOW);
  { esp_reset_reason_t rr = esp_reset_reason();
    // Nyala dari mati total / dari "off": wajib tahan PWR 3 detik. Reset biasa (upload, restart, watchdog) langsung jalan.
    if (rr == ESP_RST_POWERON || rr == ESP_RST_DEEPSLEEP) powerHoldGate(); }
  digitalWrite(PIN_BAT_EN, HIGH);                // wajib agar jam menyala dari baterai
  pinMode(PIN_BTN_BOOT, INPUT_PULLUP);
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(0);   // USB tercolok tapi log tidak dibaca: jangan menahan program (layar sentuh jadi lambat)
#endif
  bootMs = millis();
  setenv("TZ", "WIB-7", 1); tzset();
#if PIN_HAPTIC >= 0
  pinMode(PIN_HAPTIC, OUTPUT); hapticWrite(false);
#endif
  ledcAttach(PIN_LCD_BL, 5000, 8); ledcWrite(PIN_LCD_BL, 0);
  if (!gfx->begin()) Serial.println("Display gagal init");
  gfx->fillScreen(COL_BG);
  ledcWrite(PIN_LCD_BL, BRIGHT_NORM);

  LittleFS.begin(true);
  loadState();
  time_t base = compileTime();
  time_t saved = (time_t)prefs.getLong64("clk", 0);
  if (!timeValid()) setClock(saved > base ? saved : base);
  time_t now = time(nullptr);
  if (!installT) { installT = now; prefs.putLong64("inst", (int64_t)installT); }
  if (!startDay) { startDay = now; prefs.putLong64("start", (int64_t)startDay); }

  ledcWrite(PIN_LCD_BL, 0);
  if (!splashLogo()) splash();
  ledcWrite(PIN_LCD_BL, BRIGHT_NORM);

  battery::begin();
  tpInit();
  imuInit();
  vit::begin();
  eda::begin();
  bleInit();
  if (WIFI_SSID[0]) { WiFi.mode(WIFI_STA); WiFi.begin(WIFI_SSID, WIFI_PASS); }
  lastTouchMs = millis();
  fullRedraw = true;
  Serial.println("Siap. Ketik 'status' untuk info.");
}

void loop() {
  static uint32_t tSec = 0, tFlash = 0; static bool flash = false;
  uint32_t ms = millis();

  handleSerial();
  handleTouch();
  handleButton();
  handlePwrButton();
  hapticTick();
  bleKeepScanning();
  imuTick();
  vit::d.stay = (page == 2 && screenOn && ov == OV_NONE);
  eda::d.stay = (page == 3 && screenOn && ov == OV_NONE);
  { static uint32_t batT = 0; if (ms - batT > 500) { batT = ms; battery::update(); } }

  if (boxEvent) { boxEvent = false; onBoxOpened(); }

  if (ms - tSec >= 1000) { tSec = ms; secondTick(); if (screenOn && ov == OV_NONE) { /* partial update */ } }
  if (ms - tFlash >= 500) { tFlash = ms; flash = !flash; }

  if (!screenOn) { delay(25); return; }

  static Overlay lastOv = OV_NONE; static uint8_t lastPage = 255; static bool lastFlash = false; static uint32_t lastOvDraw = 0;
  bool redraw = fullRedraw || ov != lastOv || page != lastPage;
  if (redraw && !screenOn) return;

  if (ov == OV_NONE) {
    if (redraw) { if (lastOv == OV_NONE && lastPage == page && !fullRedraw) {} }
    if (page == 0) drawMain(redraw);
    else if (page == 1) { if (redraw) drawSymptoms(); }
    else if (page == 2) drawVitals(redraw);
    else drawFeel(redraw);
  } else {
    bool urgent = (ov == OV_DANGER);
    bool tick = (ms - lastOvDraw > 60000) || (urgent && flash != lastFlash);
    if (ov == OV_ALARM) {   // gambar ulang hanya saat fase/menit berubah: render AA di C6 (tanpa FPU) lambat & memblokir sentuhan
      static int lastSig = -1; time_t n = time(nullptr);
      int sig = alarmPhase(n) * 100000 + (int)((n - activeDose) / 60);
      if (sig != lastSig) { lastSig = sig; tick = true; }
    }
    if (redraw || tick) {
      lastOvDraw = ms;
      switch (ov) {
        case OV_ALARM:  drawAlarm(flash); break;
        case OV_TAKEN:  drawTaken(); break;
        case OV_DANGER: drawDanger(flash); break;
        case OV_PROX:   drawProx(); break;
        case OV_SOS:    drawSos(SOS_COUNTDOWN_S - (int)((ms - ovSince) / 1000)); break;
        case OV_TOAST:  drawToast(); break;
        case OV_QUIZ:   drawQuiz(); break;
        default: break;
      }
    }
  }
  lastFlash = flash; lastOv = ov; lastPage = page; fullRedraw = false;
}
