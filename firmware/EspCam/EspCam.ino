/*
 * ARTA-C  -  ESP32-CAM (AI-Thinker) : kamera, buzzer, DHT22, MAX30102
 * ---------------------------------------------------------------------------
 *  Terhubung ke layar CYD tanpa kabel data (ESP-NOW, lihat arta_proto.h):
 *    layar -> CAM : perintah bip buzzer, sesi verifikasi (WATCH) untuk sebuah kantong
 *    CAM -> layar : suhu & lembap, detak jantung & SpO2, status verifikasi
 *  WATCH : CAM mengirim frame ke Supabase Edge Function; foto disimpan hanya bila wajah terlihat
 *          DAN sedang minum. Path foto SNAP : <bucket>/<DEVICE_ID>/YYYY-MM-DD/HHMMSS_p<kantong>_<n>.jpg
 *
 *  Board   : "AI Thinker ESP32-CAM", Partition Scheme "Minimal SPIFFS (1.9MB APP with OTA)"
 *  Library : "DHT sensor library", "SparkFun MAX3010x Pulse and Proximity Sensor Library"
 *  Upload  : ./build.sh <port>  (USB, pertama kali)  |  ./build.sh arta-cam.local  (WiFi/OTA)
 *  Wiring  : lihat ../WIRING.md
 *  Uji     : Serial Monitor 115200 ketik "snap", "watch", "bip", "sensor", "scan",
 *            atau buka http://<ip>/capture untuk foto langsung.
 * ---------------------------------------------------------------------------
 */
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <ArduinoOTA.h>
#include <time.h>
#include <Wire.h>
#include <DHT.h>
#include <MAX30105.h>
#include "esp_camera.h"
#include "config.h"
#include "ppg.h"          // setelah config.h: memakai PPG_AMBANG_JARI
#include "arta_proto.h"

// ---- Pin AI-Thinker ESP32-CAM ----
#define PWDN_GPIO_NUM 32
#define RESET_GPIO_NUM -1
#define XCLK_GPIO_NUM 0
#define SIOD_GPIO_NUM 26
#define SIOC_GPIO_NUM 27
#define Y9_GPIO_NUM 35
#define Y8_GPIO_NUM 34
#define Y7_GPIO_NUM 39
#define Y6_GPIO_NUM 36
#define Y5_GPIO_NUM 21
#define Y4_GPIO_NUM 19
#define Y3_GPIO_NUM 18
#define Y2_GPIO_NUM 5
#define VSYNC_GPIO_NUM 25
#define HREF_GPIO_NUM 23
#define PCLK_GPIO_NUM 22
#define PIN_FLASH_LED 4

static WebServer web(80);
static bool camOk = false;
static String usbBuf;

// ---------------------------------------------------------------- link ke layar (ESP-NOW)
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static ArtaKontrol ctl = {};                     // perintah terakhir dari layar
static ArtaSensor laporan = {};                  // keadaan yang dikirim ke layar
static volatile uint8_t bipAntre = 0;
static volatile bool otaJalan = false;
static volatile uint32_t tKontrol = 0;     // terakhir menerima pesan dari layar

static void onNow(const esp_now_recv_info_t*, const uint8_t* data, int len) {
  ArtaKontrol m;
  if (!artaCocok(data, len, ARTA_MSG_KONTROL, m)) return;
  static bool pertama = true; static uint8_t seq = 0;
  portENTER_CRITICAL(&mux);
  ctl = m; tKontrol = millis();
  if (!pertama && m.bipSeq != seq) bipAntre = m.bipJumlah;
  pertama = false; seq = m.bipSeq;
  portEXIT_CRITICAL(&mux);
}

// Task terpisah: tetap melapor walau loop() sedang memotret / mengunggah.
static void taskLink(void*) {
  for (;;) {
    ArtaSensor m;
    portENTER_CRITICAL(&mux); m = laporan; portEXIT_CRITICAL(&mux);
    if (!otaJalan) artaKirim(m, ARTA_MSG_SENSOR);          // radio dipakai penuh saat OTA
    vTaskDelay(pdMS_TO_TICKS(ARTA_KIRIM_MS));
  }
}

static volatile uint16_t ujiMs = 0, ujiHz = 0;   // uji buzzer dari /buzz

static void taskBuzzer(void*) {
  for (;;) {
    if (ujiMs) {                                      // uji: nyala terus (hz 0) atau nada PWM (buzzer pasif)
      uint16_t ms = ujiMs, hz = ujiHz; ujiMs = 0;
      if (hz) { tone(PIN_BUZZER, hz); vTaskDelay(pdMS_TO_TICKS(ms)); noTone(PIN_BUZZER); pinMode(PIN_BUZZER, OUTPUT); }
      else { digitalWrite(PIN_BUZZER, HIGH); vTaskDelay(pdMS_TO_TICKS(ms)); }
      digitalWrite(PIN_BUZZER, LOW);
    } else if (bipAntre) {
      bipAntre = bipAntre - 1;
      digitalWrite(PIN_BUZZER, HIGH); vTaskDelay(pdMS_TO_TICKS(150));
      digitalWrite(PIN_BUZZER, LOW);  vTaskDelay(pdMS_TO_TICKS(120));
    } else vTaskDelay(pdMS_TO_TICKS(30));
  }
}

static void lapor(uint32_t watchId, uint8_t status) {
  portENTER_CRITICAL(&mux); laporan.watchId = watchId; laporan.watchStatus = status; portEXIT_CRITICAL(&mux);
}

// ---------------------------------------------------------------- DHT22 & MAX30102
static DHT dht(PIN_DHT, DHT22);
static MAX30105 ppg;
static bool maxOk = false;
static bool alarmLingkungan = false;       // suhu/lembap di bawah batas normal

// 25 Hz (100 sps, rata-rata 4): cocok dengan algoritma SpO2 Maxim, dan FIFO 32 sampel menampung ~1,3 dtk
// bila loop tersendat (pada 100 Hz hanya 0,3 dtk). Parameter sama dengan Scentra1.
static bool ppgInit() {
  if (!ppg.begin(Wire, I2C_SPEED_FAST)) return false;
  ppg.setup(0x24, 4, 2, 100, 411, 4096);                   // merah+IR
  ppg.setPulseAmplitudeGreen(0);
  return true;
}

static void sensorBegin() {
  dht.begin();
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setTimeOut(50);                                     // bus macet tidak menahan loop
  maxOk = ppgInit();
  if (!maxOk) Serial.println("MAX30102 TIDAK terdeteksi - cek SDA 15 / SCL 14");
}

// Bebaskan bus I2C yang ditahan slave (9 pulsa SCL + kondisi STOP), lalu pasang ulang.
static void i2cPulihkan() {
  Wire.end();
  pinMode(PIN_I2C_SCL, OUTPUT_OPEN_DRAIN); pinMode(PIN_I2C_SDA, INPUT_PULLUP);
  for (int i = 0; i < 9; i++) { digitalWrite(PIN_I2C_SCL, LOW); delayMicroseconds(6); digitalWrite(PIN_I2C_SCL, HIGH); delayMicroseconds(6); }
  pinMode(PIN_I2C_SDA, OUTPUT_OPEN_DRAIN);
  digitalWrite(PIN_I2C_SDA, LOW); delayMicroseconds(6); digitalWrite(PIN_I2C_SCL, HIGH); delayMicroseconds(6); digitalWrite(PIN_I2C_SDA, HIGH); delayMicroseconds(6);
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setTimeOut(50);
}

// HR & SpO2: lihat ppg.h (bandpass, hitung denyut 15 dtk, SpO2 Maxim). Kalibrasi SpO2: PPG_SPO2_CAL_A/B.
static void ppgTick() {
  static PpgProc proc;
  static uint32_t tPanggil = 0, tSampel = 0, tPulih = 0;
  static bool nyala = true;                                // setelah setup() sensor menyala
  uint32_t now = millis();
  bool perlu;
  portENTER_CRITICAL(&mux); perlu = ctl.ppgAktif && now - tKontrol < 3000; portEXIT_CRITICAL(&mux);

  if (!maxOk) {                                            // tidak terdeteksi: coba lagi tiap 3 dtk selama halaman Kesehatan dibuka
    if (!perlu || now - tPulih < 3000) return;
    tPulih = now; maxOk = ppgInit();
    if (!maxOk) return;
    portENTER_CRITICAL(&mux); laporan.maxOk = 1; portEXIT_CRITICAL(&mux);
    nyala = true; tSampel = now; proc.reset();
  }
  // MAX30102 hanya menyala selama layar membuka halaman Kesehatan (dan layar masih terdengar)
  if (perlu != nyala) {
    nyala = perlu; proc.reset(); tSampel = now;
    if (nyala) { ppg.wakeUp(); ppg.clearFIFO(); } else ppg.shutDown();
    if (!nyala) { portENTER_CRITICAL(&mux); laporan.jari = 0; laporan.hr = laporan.spo2 = laporan.rmssd = laporan.sdnn = laporan.pnn50 = -1; portEXIT_CRITICAL(&mux); }
  }
  if (!nyala) return;

  // Loop tersendat > 1 dtk (WiFi/kamera): FIFO 32 sampel sudah melimpah, urutan sampel putus -> mulai bersih.
  if (tPanggil && now - tPanggil > 1000) { ppg.clearFIFO(); proc.reset(); tSampel = now; }
  tPanggil = now;

  ppg.check();
  while (ppg.available()) {
    uint32_t red = ppg.getFIFORed(), ir = ppg.getFIFOIR();
    ppg.nextSample();
    proc.push(red, ir);
    tSampel = now;
  }
  // Sensor diam > 3 dtk padahal menyala: bus I2C macet -> pulihkan & inisialisasi ulang
  if (now - tSampel > 3000 && now - tPulih > 3000) {
    tPulih = now; Serial.println("MAX30102 macet, pulihkan I2C");
    i2cPulihkan(); maxOk = ppgInit(); tSampel = millis(); proc.reset();
    if (!maxOk) { portENTER_CRITICAL(&mux); laporan.maxOk = 0; laporan.jari = 0; laporan.hr = laporan.spo2 = laporan.rmssd = laporan.sdnn = laporan.pnn50 = -1; portEXIT_CRITICAL(&mux); return; }
  }
  portENTER_CRITICAL(&mux);
  laporan.jari = proc.jari(); laporan.hr = proc.hr(); laporan.spo2 = proc.spo2();
  laporan.rmssd = proc.rmssd(); laporan.sdnn = proc.sdnn(); laporan.pnn50 = proc.pnn50();
  portEXIT_CRITICAL(&mux);
}

static void dhtTick() {
  static uint32_t t = 0;
  if (laporan.jari || millis() - t < 5000) return;        // pembacaan DHT mengganggu sampling PPG
  t = millis();
  float s = dht.readTemperature(), h = dht.readHumidity();
  portENTER_CRITICAL(&mux); laporan.suhu = s; laporan.lembap = h; portEXIT_CRITICAL(&mux);

  // alarm lingkungan dengan histeresis; pembacaan gagal (NaN) tidak memicu alarm
  bool lama = alarmLingkungan;
  if (isnan(s) || isnan(h)) alarmLingkungan = false;
  else if (s < SUHU_MIN || h < LEMBAP_MIN) alarmLingkungan = true;
  else if (s >= SUHU_MIN + SUHU_HIST && h >= LEMBAP_MIN + LEMBAP_HIST) alarmLingkungan = false;
  if (alarmLingkungan != lama)
    Serial.printf("ALARM lingkungan %s (suhu %.1f lembap %.1f)\n", alarmLingkungan ? "AKTIF" : "padam", s, h);
}

// Bunyikan ALARM_BIP bip tiap ALARM_ULANG_MS selama alarm aktif (langsung saat baru aktif).
static void alarmTick() {
  static uint32_t t = 0; static bool aktifLalu = false;
  if (!alarmLingkungan) { aktifLalu = false; return; }
  if (otaJalan || bipAntre) return;                          // jangan menimpa bip dari layar
  if (!aktifLalu || millis() - t >= ALARM_ULANG_MS) {
    aktifLalu = true; t = millis();
    bipAntre = ALARM_BIP;
  }
}

// ---------------------------------------------------------------- kamera
static bool camInit() {
  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0; c.ledc_timer = LEDC_TIMER_0;
  c.pin_d0 = Y2_GPIO_NUM; c.pin_d1 = Y3_GPIO_NUM; c.pin_d2 = Y4_GPIO_NUM; c.pin_d3 = Y5_GPIO_NUM;
  c.pin_d4 = Y6_GPIO_NUM; c.pin_d5 = Y7_GPIO_NUM; c.pin_d6 = Y8_GPIO_NUM; c.pin_d7 = Y9_GPIO_NUM;
  c.pin_xclk = XCLK_GPIO_NUM; c.pin_pclk = PCLK_GPIO_NUM; c.pin_vsync = VSYNC_GPIO_NUM; c.pin_href = HREF_GPIO_NUM;
  c.pin_sccb_sda = SIOD_GPIO_NUM; c.pin_sccb_scl = SIOC_GPIO_NUM;
  c.pin_pwdn = PWDN_GPIO_NUM; c.pin_reset = RESET_GPIO_NUM;
  c.xclk_freq_hz = 10000000; c.pixel_format = PIXFORMAT_JPEG;
  if (psramFound()) {
    c.frame_size = FRAME_SIZE; c.jpeg_quality = JPEG_QUALITY;
    c.fb_count = 2; c.grab_mode = CAMERA_GRAB_LATEST; c.fb_location = CAMERA_FB_IN_PSRAM;   // frame selalu yang terbaru
  } else {
    c.frame_size = FRAMESIZE_QVGA; c.jpeg_quality = 15;
    c.fb_count = 1; c.grab_mode = CAMERA_GRAB_WHEN_EMPTY; c.fb_location = CAMERA_FB_IN_DRAM;
  }
  esp_err_t e = esp_camera_init(&c);
  if (e != ESP_OK) { Serial.printf("Kamera GAGAL init: 0x%x\n", e); return false; }
  sensor_t* s = esp_camera_sensor_get();
  if (s) { s->set_vflip(s, 0); s->set_hmirror(s, 0); }
  Serial.printf("Kamera siap (PSRAM %s)\n", psramFound() ? "ada" : "TIDAK ada");
  return true;
}

// Ambil frame; buang beberapa frame awal agar auto-exposure stabil.
static camera_fb_t* grab(int discard) {
  for (int i = 0; i < discard; i++) { camera_fb_t* f = esp_camera_fb_get(); if (f) esp_camera_fb_return(f); }
  return esp_camera_fb_get();
}

// ---------------------------------------------------------------- jaringan
static bool wifiUp() {
  if (WiFi.status() == WL_CONNECTED) return true;
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  for (int i = 0; i < 40 && WiFi.status() != WL_CONNECTED; i++) delay(250);   // maks ~10 dtk
  if (WiFi.status() != WL_CONNECTED) { Serial.printf("WiFi gagal (status %d)\n", (int)WiFi.status()); return false; }
  Serial.printf("WiFi OK %s\n", WiFi.localIP().toString().c_str());
  static bool ntp = false;
  if (!ntp) { configTime(GMT_OFFSET_SEC, 0, "pool.ntp.org", "time.google.com"); ntp = true; }
  return true;
}

static String stamp(char* dayOut, size_t n) {
  struct tm t;
  if (getLocalTime(&t, 1500)) {
    char b[16]; strftime(b, sizeof b, "%H%M%S", &t); strftime(dayOut, n, "%Y-%m-%d", &t); return String(b);
  }
  snprintf(dayOut, n, "no-time"); return String(millis());      // NTP belum siap
}

static bool upload(const uint8_t* data, size_t len, const String& path) {
  String url = String(SUPABASE_URL) + "/storage/v1/object/" + SUPABASE_BUCKET + "/" + path;
  for (int a = 1; a <= UPLOAD_RETRIES; a++) {
    if (!wifiUp()) { delay(1000); continue; }
    WiFiClientSecure cl; cl.setInsecure();                      // TODO produksi: pasang root CA Supabase
    HTTPClient http; http.setTimeout(20000);
    if (!http.begin(cl, url)) continue;
    http.addHeader("Authorization", String("Bearer ") + SUPABASE_KEY);
    http.addHeader("apikey", SUPABASE_KEY);
    http.addHeader("Content-Type", "image/jpeg");
    int code = http.POST((uint8_t*)data, len);
    String body = code > 0 ? http.getString() : http.errorToString(code);
    http.end();
    if (code == 200 || code == 201) { Serial.printf("Upload OK %s (%u B)\n", path.c_str(), (unsigned)len); return true; }
    Serial.printf("Upload gagal (%d) percobaan %d/%d: %s\n", code, a, UPLOAD_RETRIES, body.c_str());
    delay(1000 * a);
  }
  return false;
}

// ---------------------------------------------------------------- sesi foto
// Mengembalikan jumlah foto yang berhasil terkirim (-1 bila kamera tidak siap).
static int captureSession(const char* reason, int pocket) {
  if (!camOk) { Serial.println("Kamera tidak siap"); return -1; }
  Serial.printf("== Sesi foto (%s) kantong %d\n", reason, pocket);
  wifiUp();
  char day[16]; String hms = stamp(day, sizeof day);
  int ok = 0;
  for (int i = 0; i < SHOTS_PER_EVENT; i++) {
    uint32_t t0 = millis();
#if USE_FLASH_LED
    digitalWrite(PIN_FLASH_LED, HIGH); delay(120);
#endif
    camera_fb_t* fb = grab(i == 0 ? 2 : 0);
#if USE_FLASH_LED
    digitalWrite(PIN_FLASH_LED, LOW);
#endif
    if (!fb) { Serial.println("Ambil frame gagal"); continue; }
    String path = String(DEVICE_ID) + "/" + day + "/" + hms + "_p" + pocket + "_" + (i + 1) + ".jpg";
    if (upload(fb->buf, fb->len, path)) ok++;
    esp_camera_fb_return(fb);
    uint32_t used = millis() - t0;
    if (i + 1 < SHOTS_PER_EVENT && used < SHOT_INTERVAL_MS) delay(SHOT_INTERVAL_MS - used);
  }
  Serial.printf("== Selesai: %d/%d foto terkirim\n", ok, SHOTS_PER_EVENT);
  return ok;
}

// Baca baris dari stream tanpa memblokir loop.
static bool readLine(Stream& s, String& buf, String& out) {
  while (s.available()) {
    char c = s.read();
    if (c == '\r') continue;
    if (c == '\n') { out = buf; buf = ""; return true; }
    if (buf.length() < 64) buf += c;
  }
  return false;
}

// ---------------------------------------------------------------- mode WATCH
// Kirim 1 frame ke Edge Function. Return: 1 = tersimpan (wajah & minum), 0 = belum, -1 = error cloud.
static int verifyFrame(const uint8_t* data, size_t len, bool& face) {
  face = false;
  if (!wifiUp()) return -1;
  WiFiClientSecure cl; cl.setInsecure();
  HTTPClient http; http.setTimeout(25000);
  if (!http.begin(cl, FUNCTION_URL)) return -1;
  http.addHeader("Content-Type", "image/jpeg");
  http.addHeader("x-device-token", DEVICE_TOKEN);
  http.addHeader("x-device-id", DEVICE_ID);
  int code = http.POST((uint8_t*)data, len);
  String body = code > 0 ? http.getString() : http.errorToString(code);
  http.end();
  if (code != 200) { Serial.printf("Cloud %d: %s\n", code, body.c_str()); return -1; }
  Serial.printf("Cloud: %s\n", body.c_str());
  face = body.indexOf("\"face\":true") >= 0;
  if (body.indexOf("\"drinking\":true") >= 0) return body.indexOf("\"saved\":true") >= 0 ? 1 : -1;
  return 0;
}

// Return: 1 sukses tersimpan, 0 timeout, -1 error cloud beruntun, -2 dibatalkan.
static int watchSession(int pocket, uint32_t sesi) {   // sesi 0 = uji dari USB
  if (!camOk) return -1;
  Serial.printf("== WATCH kantong %d (maks %d dtk)\n", pocket, WATCH_WINDOW_MS / 1000);
  uint32_t end = millis() + WATCH_WINDOW_MS; int errs = 0;
  grab(2);                                                  // stabilkan exposure
  while ((int32_t)(end - millis()) > 0) {
    uint32_t t0 = millis();
    web.handleClient();
    if (sesi && ctl.watchId != sesi) return -2;             // dibatalkan / diganti layar
    camera_fb_t* fb = grab(0);
    if (fb) {
      bool face; int r = verifyFrame(fb->buf, fb->len, face);
      esp_camera_fb_return(fb);
      if (r == 1) return 1;
      if (r < 0) { if (++errs >= 5) return -1; } else errs = 0;
    }
    uint32_t used = millis() - t0;
    if (used < CHECK_INTERVAL_MS) delay(CHECK_INTERVAL_MS - used);
  }
  return 0;
}

// ---------------------------------------------------------------- perintah dari layar
static void linkTick() {
  static uint32_t selesai = 0;                            // sesi yang sudah dikerjakan
  uint32_t id; uint8_t kantong;
  portENTER_CRITICAL(&mux); id = ctl.watchId; kantong = ctl.kantong; portEXIT_CRITICAL(&mux);
  if (!id || id == selesai) return;
  portENTER_CRITICAL(&mux); laporan.jari = 0; laporan.hr = laporan.spo2 = laporan.rmssd = laporan.sdnn = laporan.pnn50 = -1; portEXIT_CRITICAL(&mux);   // PPG berhenti selama memantau
  lapor(id, WATCH_JALAN);
  int r = watchSession(kantong, id);
  selesai = id;
  lapor(id, r == 1 ? WATCH_TERSIMPAN : r == 0 ? WATCH_TIMEOUT : WATCH_GAGAL);
  Serial.printf("WATCH selesai: %d\n", r);
}

// ---------------------------------------------------------------- upload via WiFi (OTA)
static void otaBegin() {
  ArduinoOTA.setHostname(OTA_HOST);
  ArduinoOTA.setPassword(ARTA_OTA_PASS);
  ArduinoOTA.onStart([]() {
    Serial.println("OTA: mulai menerima firmware");
    digitalWrite(PIN_FLASH_LED, LOW);
    otaJalan = true; bipAntre = 0;
    if (camOk) { esp_camera_deinit(); camOk = false; }      // hentikan DMA kamera selama menulis flash
  });
  ArduinoOTA.onEnd([]() { Serial.println("OTA: selesai, restart"); });
  ArduinoOTA.onError([](ota_error_t e) {
    Serial.printf("OTA gagal (error %d)\n", (int)e);
    otaJalan = false;
    if (!camOk) camOk = camInit();                          // kembali bekerja seperti biasa
  });
  ArduinoOTA.begin();
  Serial.printf("OTA siap: %s.local (%s)\n", OTA_HOST, WiFi.localIP().toString().c_str());
}

// Hanya dipanggil dari loop(), jadi sesi WATCH/SNAP tidak terpotong oleh upload.
static void otaTick() {
  static bool started = false;
  if (WiFi.status() != WL_CONNECTED) return;
  if (!started) { otaBegin(); started = true; }
  ArduinoOTA.handle();
}

// ---------------------------------------------------------------- web uji
// Uji buzzer via WiFi: http://arta-cam.local/buzz?ms=2000&hz=0   hz 0 = nyala terus (buzzer aktif),
// hz 2000-4000 = nada PWM (buzzer pasif)
static void handleBuzz() {
  int ms = constrain(web.hasArg("ms") ? web.arg("ms").toInt() : 2000, 50, 5000);
  int hz = constrain(web.hasArg("hz") ? web.arg("hz").toInt() : 0, 0, 10000);
  ujiHz = hz; ujiMs = ms;
  web.sendHeader("Cache-Control", "no-store");
  web.send(200, "application/json", String("{\"ms\":") + ms + ",\"hz\":" + hz + ",\"pin\":" + PIN_BUZZER + "}");
}

// Uji buzzer via WiFi: http://arta-cam.local/bip?n=3  (1-10 bip)
static void handleBip() {
  int n = web.hasArg("n") ? web.arg("n").toInt() : 3;
  n = constrain(n, 1, 10);
  bipAntre = n;
  web.sendHeader("Cache-Control", "no-store");
  web.send(200, "application/json", String("{\"bip\":") + n + "}");
}

static void handleCapture() {
  camera_fb_t* fb = grab(1);
  if (!fb) { web.send(500, "text/plain", "gagal"); return; }
  web.sendHeader("Cache-Control", "no-store");
  web.send_P(200, "image/jpeg", (const char*)fb->buf, fb->len);
  esp_camera_fb_return(fb);
}

static void handleSensor() {   // nilai sensor via WiFi: http://arta-cam.local/sensor
  ArtaSensor m; portENTER_CRITICAL(&mux); m = laporan; portEXIT_CRITICAL(&mux);
  char b[220];
  snprintf(b, sizeof b, "{\"suhu\":%.1f,\"lembap\":%.1f,\"maxOk\":%d,\"jari\":%d,\"hr\":%d,\"spo2\":%d,\"rmssd\":%d,\"sdnn\":%d,\"pnn50\":%d,\"kameraOk\":%d,\"alarm\":%d}",
           isnan((float)m.suhu) ? -1.0f : (float)m.suhu, isnan((float)m.lembap) ? -1.0f : (float)m.lembap, (int)maxOk, (int)m.jari, (int)m.hr, (int)m.spo2, (int)m.rmssd, (int)m.sdnn, (int)m.pnn50, (int)m.kameraOk, (int)alarmLingkungan);
  web.sendHeader("Cache-Control", "no-store"); web.send(200, "application/json", b);
}

static void handleI2c() {   // diagnosis: http://arta-cam.local/i2c  (MAX30102 normalnya di 0x57)
  String o = "{\"alamat\":[";
  bool first = true;
  for (uint8_t a = 1; a < 127; a++) { Wire.beginTransmission(a); if (Wire.endTransmission() == 0) { if (!first) o += ","; o += "\"0x" + String(a, HEX) + "\""; first = false; } }
  o += "],\"sda\":" + String(PIN_I2C_SDA) + ",\"scl\":" + String(PIN_I2C_SCL) + ",\"sdaLevel\":" + String(digitalRead(PIN_I2C_SDA)) + ",\"sclLevel\":" + String(digitalRead(PIN_I2C_SCL)) + "}";
  web.sendHeader("Cache-Control", "no-store"); web.send(200, "application/json", o);
}

void setup() {
  pinMode(PIN_BUZZER, OUTPUT); digitalWrite(PIN_BUZZER, LOW);
  Serial.begin(115200); delay(300);
  Serial.println("\nArta-C EspCam");
  pinMode(PIN_FLASH_LED, OUTPUT); digitalWrite(PIN_FLASH_LED, LOW);
  laporan.suhu = laporan.lembap = NAN; laporan.hr = laporan.spo2 = laporan.rmssd = laporan.sdnn = laporan.pnn50 = -1;
  camOk = camInit();
  sensorBegin();
  laporan.kameraOk = camOk; laporan.maxOk = maxOk;
  WiFi.mode(WIFI_STA); WiFi.setSleep(false); WiFi.setAutoReconnect(true);
  if (!artaNowBegin(onNow)) Serial.println("ESP-NOW GAGAL");
  xTaskCreate(taskLink, "link", 4096, nullptr, 2, nullptr);
  xTaskCreate(taskBuzzer, "buzzer", 2048, nullptr, 2, nullptr);
  wifiUp();
  web.on("/capture", handleCapture); web.on("/bip", handleBip); web.on("/buzz", handleBuzz); web.on("/sensor", handleSensor); web.on("/i2c", handleI2c); web.begin();
  Serial.println("Siap. Menunggu perintah dari layar.");
}

void loop() {
  artaWifiJaga();
  otaTick();
  web.handleClient();
  ppgTick();
  dhtTick();
  alarmTick();
  linkTick();

  String line;
  if (readLine(Serial, usbBuf, line)) {
    line.trim();
    if (line == "snap") captureSession("manual", 0);
    else if (line == "watch") Serial.printf("WATCH uji: %d\n", watchSession(0, 0));
    else if (line == "bip") bipAntre = 3;
    else if (line == "sensor") Serial.printf("suhu %.1f lembap %.1f alarm %d | max %d jari %d hr %d spo2 %d hrv %d/%d/%d | wifi %d\n", (float)laporan.suhu, (float)laporan.lembap, (int)alarmLingkungan, maxOk, laporan.jari, (int)laporan.hr, (int)laporan.spo2, (int)laporan.rmssd, (int)laporan.sdnn, (int)laporan.pnn50, (int)(WiFi.status() == WL_CONNECTED));
    else if (line == "scan") { int n = WiFi.scanNetworks(); for (int i = 0; i < n; i++) Serial.printf("  %-24s %4d dBm ch%d enc%d\n", WiFi.SSID(i).c_str(), WiFi.RSSI(i), WiFi.channel(i), (int)WiFi.encryptionType(i)); }
  }
}
