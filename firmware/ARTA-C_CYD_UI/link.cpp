// Lihat link.h dan ../arta_proto.h. Tanpa Serial: IO1 (TX) dipakai servo pelatuk.
#include "link.h"
#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <time.h>
#include <Preferences.h>
#include "arta_proto.h"
#include "dispenser.h"
#include "ui.h"

#define POLL_MS 2000
#define ROOM_PUSH_MS 15000
#define STATUS_PUSH_MS 5000
#define CAM_FRESH_MS 5000
#define WATCH_FRESH_MS 90000
#define GMT_OFFSET (7 * 3600)    // WIB

struct Watch { int hr = -1, spo2 = -1, bat = -1; long ts = 0; };

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

// dari RTDB (net task, core 0) & ESP-NOW (task WiFi) -> dibaca loop (core 1)
static Watch netWatch; static volatile uint32_t netWatchAt = 0;
static ArtaSensor cam = {}; static volatile uint32_t camAt = 0;
// ke net task
static disp_status_t pubStatus = {'A', 0, 0, 0, "--:--"};
static char pubMsg[64] = ""; static uint32_t pubMid = 0;
// ke ESP32-CAM
static ArtaKontrol ctl = {};
static volatile bool netPaused = false;
// diagnosis (tanpa Serial): hasil permintaan Firebase terakhir, negatif = gagal tersambung
static volatile int putCode = 0, getCode = 0, tlsErr = 0;
static volatile uint32_t netLoop = 0;

extern volatile int16_t touch_dbg[8];
void link_diag(char *out, unsigned n) {
  snprintf(out, n, "{\"put\":%d,\"get\":%d,\"tls\":%d,\"netLoop\":%u,\"heap\":%u,\"blok\":%u,\"paused\":%d,\"cam\":%d,\"jam\":%ld,\"uptime\":%u,\"geser\":[%d,%d,%d,%d],\"mentah\":[%d,%d,%d,%d]}",
           putCode, getCode, tlsErr, (unsigned)netLoop, (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap(),
           (int)netPaused, (int)link_cam_ok(), (long)time(nullptr), (unsigned)(millis() / 1000), touch_dbg[0], touch_dbg[1], touch_dbg[2], touch_dbg[3], touch_dbg[4], touch_dbg[5], touch_dbg[6], touch_dbg[7]);
}

void link_pause(bool p) { netPaused = p; }
bool link_watch_ok(void) { return netWatchAt && millis() - netWatchAt < WATCH_FRESH_MS; }
bool link_cam_ok(void) { return camAt && millis() - camAt < CAM_FRESH_MS; }
char link_mode(void) { disp_status_t s; disp_status(&s); return s.mode; }
bool link_dispensing(void) { disp_status_t s; disp_status(&s); return s.state == DS_KELUAR || s.state == DS_TUNGGU; }
void link_send(const char *cmd) { disp_cmd(cmd); }

// ---------------------------------------------------------------- ESP-NOW
static void onNow(const esp_now_recv_info_t *, const uint8_t *data, int len) {
  ArtaSensor m;
  if (!artaCocok(data, len, ARTA_MSG_SENSOR, m)) return;
  portENTER_CRITICAL(&mux); cam = m; camAt = millis(); portEXIT_CRITICAL(&mux);
}

void link_bip(uint8_t n) { ctl.bipSeq++; ctl.bipJumlah = n; }
void link_watch(uint32_t id, uint8_t kantong) { ctl.watchId = id; ctl.kantong = kantong; }
uint8_t link_watch_status(uint32_t id) {
  portENTER_CRITICAL(&mux); uint32_t i = cam.watchId; uint8_t s = cam.watchStatus; portEXIT_CRITICAL(&mux);
  return i == id ? s : WATCH_KOSONG;
}

void link_msg(const char *t) {
  ui_toast(t);
  portENTER_CRITICAL(&mux); strlcpy(pubMsg, t, sizeof pubMsg); pubMid++; portEXIT_CRITICAL(&mux);
}

// ---------------------------------------------------------------- RTDB (task core 0)
static String fbUrl(const char *node) {
  String u = String(ARTA_FIREBASE_URL) + "/arta/" + ARTA_PATIENT_ID + "/" + node + ".json";
  if (ARTA_FIREBASE_AUTH[0]) u += String("?auth=") + ARTA_FIREBASE_AUTH;
  return u;
}

static void fbPullWatch(HTTPClient &http, WiFiClientSecure &cli) {
  if (!http.begin(cli, fbUrl("watch"))) return;
  int code = http.GET();
  getCode = code;
  if (code < 0) tlsErr = cli.lastError(nullptr, 0);
  if (code == 200) {
    JsonDocument w;
    if (!deserializeJson(w, http.getString()) && w.is<JsonObject>()) {
      Watch n; n.hr = w["hr"] | -1; n.spo2 = w["spo2"] | -1; n.bat = w["bat"] | -1; n.ts = w["ts"] | 0L;
      portENTER_CRITICAL(&mux);
      if (n.ts != netWatch.ts || !netWatchAt) netWatchAt = millis();        // ts berubah = jam masih mengirim
      netWatch = n;
      portEXIT_CRITICAL(&mux);
    }
  }
  http.end();
}

static void fbPut(HTTPClient &http, WiFiClientSecure &cli, const char *node, JsonDocument &doc) {
  String body; serializeJson(doc, body);
  if (!http.begin(cli, fbUrl(node))) return;
  http.addHeader("Content-Type", "application/json");
  putCode = http.PUT(body);
  if (putCode < 0) tlsErr = cli.lastError(nullptr, 0);
  http.end();
}

static void netTask(void *) {
  WiFiClientSecure cli; cli.setInsecure();
  HTTPClient http; http.setReuse(true); http.setTimeout(5000);
  uint32_t lastPull = 0, lastRoom = 0, lastStatus = 0, seq = 0, sentMid = 0;
  int sentKey = -1;
  for (;;) {
    netLoop++;
    if (netPaused) { cli.stop(); vTaskDelay(pdMS_TO_TICKS(500)); continue; }   // update OTA berjalan
    artaWifiJaga();
    if (WiFi.status() == WL_CONNECTED) {
      uint32_t ms = millis();
      disp_status_t s; char msg[64]; uint32_t mid; ArtaSensor c;
      portENTER_CRITICAL(&mux); s = pubStatus; memcpy(msg, pubMsg, sizeof msg); mid = pubMid; c = cam; portEXIT_CRITICAL(&mux);
      int key = s.used * 1000 + s.taken * 10 + s.state + (s.mode == 'M' ? 100000 : 0);
      if (key != sentKey || mid != sentMid || ms - lastStatus > STATUS_PUSH_MS) {
        lastStatus = ms; sentKey = key; sentMid = mid;
        char hhmm[8] = "--:--"; struct tm ti;
        if (jam_lokal(&ti)) snprintf(hhmm, sizeof hhmm, "%02d:%02d", ti.tm_hour, ti.tm_min);
        JsonDocument d;
        d["mode"] = s.mode == 'M' ? "M" : "A"; d["used"] = s.used; d["total"] = TOTAL_OBAT; d["taken"] = s.taken;
        d["state"] = s.state; d["hhmm"] = hhmm; d["next"] = s.next; d["seq"] = ++seq; d["msg"] = msg; d["mid"] = mid;
        fbPut(http, cli, "dispenser", d);
      } else if (ms - lastPull > POLL_MS) {
        lastPull = ms; fbPullWatch(http, cli);
      } else if (ms - lastRoom > ROOM_PUSH_MS && link_cam_ok() && !isnan(c.suhu)) {
        lastRoom = ms;
        float suhu = c.suhu, lembap = c.lembap;                  // salin dari struct packed
        JsonDocument d; d["suhu"] = suhu; d["lembap"] = lembap; d["ts"] = (double)time(nullptr);
        fbPut(http, cli, "room", d);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

// ---------------------------------------------------------------- terapkan ke UI
static int to_min(const char *hhmm) {
  int h, m;
  return sscanf(hhmm, "%d:%d", &h, &m) == 2 ? h * 60 + m : -1;
}

// ---------------------------------------------------------------- riwayat minum obat (NVS)
// Jumlah dosis terverifikasi per hari untuk 32 hari terakhir -> hari ke-, minggu ini, beruntun.
#define LAMA_PENGOBATAN 180                                   // hari (TB: 6 bulan)
static const uint8_t JADWAL_HARIAN = sizeof((uint8_t[][2]){ARTA_JADWAL}) / 2;
static Preferences rw;
static uint8_t hariN[32];
static int32_t hariAkhir = -1, hariMulai = -1;

static int32_t hariIni() {                                    // nomor hari lokal, -1 bila jam belum sinkron
  struct tm t;
  if (!jam_lokal(&t)) return -1;
  return (int32_t)((time(nullptr) + GMT_OFFSET) / 86400);
}
static bool riwayat_geser() {                                 // nolkan hari yang terlewati; false bila jam belum sinkron
  int32_t d = hariIni();
  if (d < 0) return false;
  if (hariMulai < 0) { hariMulai = d; rw.putInt("mulai", d); }   // hari pertama pengobatan = hari pertama alat tersinkron
  if (hariAkhir < 0 || d - hariAkhir >= 32) memset(hariN, 0, sizeof hariN);
  else for (int32_t x = hariAkhir + 1; x <= d; x++) hariN[x % 32] = 0;
  if (d != hariAkhir) { hariAkhir = d; rw.putInt("akhir", d); rw.putBytes("n", hariN, sizeof hariN); }
  return true;
}
static void riwayat_catat() {
  if (!riwayat_geser()) return;
  hariN[hariAkhir % 32]++;
  rw.putBytes("n", hariN, sizeof hariN);
}
static void riwayat_tampil(ui_state_t *S) {
  if (!riwayat_geser()) return;
  S->day = hariAkhir - hariMulai + 1;
  S->total_days = LAMA_PENGOBATAN;
  int minggu = 0, hari7 = min(7, S->day);
  for (int i = 0; i < hari7; i++) minggu += hariN[(hariAkhir - i) % 32];
  S->week_taken = minggu; S->week_total = hari7 * JADWAL_HARIAN;
  int beruntun = 0;                                           // hari berturut-turut dengan semua dosis diminum
  for (int i = hariN[hariAkhir % 32] >= JADWAL_HARIAN ? 0 : 1; i < 32 && i < S->day; i++, beruntun++)
    if (hariN[(hariAkhir - i) % 32] < JADWAL_HARIAN) break;
  S->streak = beruntun;
}

static void apply_status(const disp_status_t &n) {
  ui_state_t *S = ui_state();
  static int prevState = -1, prevTaken = -1;
  S->blister_left = max(0, TOTAL_OBAT - n.used);
  S->disp_n = 1; S->caplets_per_dose = 1;
  // sel layar = baris*4 + (kolom fisik-1); kantong 0.. berurutan kolom 2,3,4 tiap baris
  #define SEL(p) (((p) / KOLOM) * KOLOM_FISIK_TOTAL + disp_kolom_fisik(p) - 1)
  S->blister_total = TOTAL_OBAT;
  S->taken_mask = 0; S->unused_mask = 0;
  for (int p = 0; p < n.used && p < TOTAL_OBAT; p++) S->taken_mask |= 1UL << SEL(p);
  for (int c = 0; c < BARIS * KOLOM_FISIK_TOTAL; c++) S->unused_mask |= 1UL << c;
  for (int p = 0; p < TOTAL_OBAT; p++) S->unused_mask &= ~(1UL << SEL(p));
  bool aktif = n.state == DS_KELUAR || n.state == DS_TUNGGU;
  int pk = n.state == DS_TUNGGU ? n.used - 1 : n.used;     // kantong yang sedang dikerjakan
  S->cur_cell = (aktif && pk >= 0 && pk < TOTAL_OBAT) ? SEL(pk) : -1;
  #undef SEL
  S->blister_row = constrain(pk, 0, TOTAL_OBAT - 1) / KOLOM + 1;
  S->disp_i = n.state == DS_KELUAR ? 0 : 1;
  S->autonomous = (n.mode == 'A');
  strlcpy(S->next_dose, n.next, sizeof S->next_dose);
  if (prevState >= 0 && n.state != prevState) {
    bool dariTunggu = prevState == DS_TUNGGU;
    if (aktif && (prevState == DS_SIAP || prevState == DS_HABIS)) ui_show(UI_DISPENSE);
    else if (dariTunggu && n.taken > prevTaken) {
      strlcpy(S->done_time, S->clock, sizeof S->done_time); riwayat_catat(); riwayat_tampil(S); ui_show(UI_DONE);
    } else if (dariTunggu) ui_show(UI_MISSED);
    if (n.state == DS_HABIS) ui_toast(S->lang_id ? "Blister habis - minta PMO isi ulang" : "Blister empty - ask your PMO to refill");
  }
  prevState = n.state; prevTaken = n.taken;
  ui_refresh();
}

void link_tick(void) {
  ui_state_t *S = ui_state();
  static uint32_t lastRefresh = 0, lastSend = 0;
  static bool lastCam = false;
  static disp_status_t last = {0, -1, -1, -1, ""};

  disp_tick();

  disp_status_t n; disp_status(&n);

  // mode manual: alarm saat jadwal tiba, diulang tiap 5 menit selama dosis belum diambil
  static uint32_t tAlarm = 0;
  static bool alarmPernah = false;
  if (!n.jadwal) alarmPernah = false;
  else if (n.mode == 'M' && ui_current() == UI_HOME && (!alarmPernah || millis() - tAlarm > 300000)) {
    alarmPernah = true; tAlarm = millis();
    S->alarm_left_s = n.sisa_s; ui_show(UI_ALARM); link_bip(5);
  }
  if (n.mode != last.mode || n.used != last.used || n.taken != last.taken || n.state != last.state || strcmp(n.next, last.next)) {
    last = n;
    portENTER_CRITICAL(&mux); pubStatus = n; portEXIT_CRITICAL(&mux);
    apply_status(n);
  }

  if (millis() - lastSend >= ARTA_KIRIM_MS) { lastSend = millis(); ctl.ppgAktif = ui_current() == UI_PPG; artaKirim(ctl, ARTA_MSG_KONTROL); }

  bool camOk = link_cam_ok();
  if (camOk != lastCam) {
    lastCam = camOk; S->online = camOk;
    ui_toast(camOk ? (S->lang_id ? "Kamera tersambung" : "Camera connected") : (S->lang_id ? "Kamera offline" : "Camera offline"));
  }

  if (millis() - lastRefresh > 1000) {
    lastRefresh = millis();
    struct tm ti;
    if (jam_lokal(&ti)) {
      snprintf(S->clock, sizeof S->clock, "%02d:%02d", ti.tm_hour, ti.tm_min);
      int nx = to_min(S->next_dose);
      if (nx >= 0) { int d = nx - (ti.tm_hour * 60 + ti.tm_min); if (d < 0) d += 1440; S->minutes_to_dose = d; }
      S->alarm_left_s = n.jadwal ? n.sisa_s : S->minutes_to_dose * 60;
      riwayat_tampil(S);
    }
    ArtaSensor c; Watch w;
    portENTER_CRITICAL(&mux); c = cam; w = netWatch; portEXIT_CRITICAL(&mux);
    if (camOk && !isnan(c.suhu)) { S->temp_c = (int)lroundf(c.suhu); S->humidity = (int)lroundf(c.lembap); }
    // PPG: sensor jari di kotak (lewat CAM) diutamakan, kalau tidak ada jari pakai data jam tangan
    bool wok = link_watch_ok();
    bool jari = camOk && c.jari;
    S->finger = jari || (wok && w.hr > 0);
    if (jari)     { if (c.hr > 0) S->hr = c.hr; if (c.spo2 > 0) S->spo2 = c.spo2; }
    else if (wok) { if (w.hr > 0) S->hr = w.hr; if (w.spo2 > 0) S->spo2 = w.spo2; }
    if (wok && w.bat >= 0) S->battery = w.bat;
    bool wifi = WiFi.status() == WL_CONNECTED;
    snprintf(S->wifi, sizeof S->wifi, wifi ? "* %s" : "offline", ARTA_WIFI_SSID);
    ui_refresh();
  }
}

void link_init(void) {
  ui_state_t *S = ui_state();
  strlcpy(S->device_id, ARTA_PATIENT_ID, sizeof S->device_id);
  strlcpy(S->wifi, "...", sizeof S->wifi);
  S->cur_cell = -1; S->online = false; S->autonomous = true;
  S->hr = 0; S->spo2 = 0; S->finger = false;
  // tidak ada angka contoh: kosong ("--") sampai data asli datang
  S->humidity = -1; S->battery = -1; S->day = 0; S->week_taken = 0; S->week_total = 0; S->streak = 0;
  S->total_days = LAMA_PENGOBATAN; strlcpy(S->done_time, "--:--", sizeof S->done_time);
  rw.begin("riwayat", false);
  hariMulai = rw.getInt("mulai", -1); hariAkhir = rw.getInt("akhir", -1);
  if (rw.getBytes("n", hariN, sizeof hariN) != sizeof hariN) memset(hariN, 0, sizeof hariN);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);               // supaya paket ESP-NOW tidak terlewat
  WiFi.setAutoReconnect(true);        // selanjutnya diatur artaWifiJaga()
  WiFi.begin(ARTA_WIFI_SSID, ARTA_WIFI_PASS);
  configTime(GMT_OFFSET, 0, "pool.ntp.org");
  artaNowBegin(onNow);
  xTaskCreatePinnedToCore(netTask, "net", 10240, nullptr, 1, nullptr, 0);
}
