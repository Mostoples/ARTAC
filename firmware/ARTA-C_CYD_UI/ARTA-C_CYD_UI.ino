/*
  ARTA-C - UI layar alat (ESP32-2432S028 "CYD" 2,8" ILI9341 + sentuh XPT2046), LVGL 8.3.

  Library: lvgl 8.3.x (lv_conf.h: LV_COLOR_DEPTH 16, LV_COLOR_16_SWAP 1), GFX Library for Arduino 1.6.x.
  Board  : "ESP32 Dev Module", Partition Scheme "Minimal SPIFFS (1.9MB APP with OTA)".
  Upload via WiFi (OTA): lihat ota.cpp dan build.sh.
  Pin CYD sudah ditulis di sini, jadi User_Setup TFT_eSPI global tidak perlu diubah.

  DEMO_MODE 1 : layar berganti otomatis (alur satu jadwal) - untuk presentasi/video.
  DEMO_MODE 0 : interaktif - geser kiri di Beranda = Menu, geser kanan (kiri -> kanan) = kembali. Logika asli: panggil ui_show()/ui_state() dari logika jadwal, servo, PPG (lihat dokumen teknis bab 6).
*/
#include <Arduino.h>
#include <Arduino_GFX_Library.h>
#include <Preferences.h>
#include <lvgl.h>
#include "ui.h"
#include "link.h"
#include "dispenser.h"
#include "ota.h"
#include "audio.h"

#define DEMO_MODE 0
// LINK_MODE 1 : layar menggerakkan servo, terhubung ke ESP32-CAM (ESP-NOW) & jam tangan (WiFi/Firebase), lihat dispenser.cpp / link.cpp.
// PENTING: jangan pakai Serial di sketch ini, IO1 (TX) dipakai servo pelatuk (jadi TOUCH_DEBUG juga harus 0).
// LINK_MODE 0 : mandiri, semua data simulasi (untuk uji tampilan tanpa perangkat lain).
#define LINK_MODE 1

// ---- layar ILI9341 (HSPI) ----
#define TFT_DC 2
#define TFT_CS 15
#define TFT_SCK 14
#define TFT_MOSI 13
#define TFT_MISO 12
#define TFT_BL 21
// ---- sentuh XPT2046 (SPI terpisah, bit-bang) ----
#define T_CLK 25
#define T_MOSI 32
#define T_MISO 39
#define T_CS 33
#define T_IRQ 36
#define T_XMIN 200   // kalibrasi mentah (sesuaikan bila sentuhan meleset)
#define T_XMAX 3700
#define T_YMIN 240
#define T_YMAX 3800

// Panel CYD varian ST7789 (2 port USB) menampilkan warna negatif bila tidak diinvers. Ganti 0 <-> 1 bila warna terbalik.
#define PANEL_INVERT 1

Arduino_DataBus *bus = new Arduino_ESP32SPI(TFT_DC, TFT_CS, TFT_SCK, TFT_MOSI, TFT_MISO, HSPI);
Arduino_GFX *gfx = new Arduino_ILI9341(bus, GFX_NOT_DEFINED, 1 /* landscape */);

static lv_disp_draw_buf_t draw_buf;
static lv_color_t *buf1;

static void flush_cb(lv_disp_drv_t *d, const lv_area_t *a, lv_color_t *px) {
#if LV_COLOR_16_SWAP
  gfx->draw16bitBeRGBBitmap(a->x1, a->y1, (uint16_t *)px, a->x2 - a->x1 + 1, a->y2 - a->y1 + 1);
#else
  gfx->draw16bitRGBBitmap(a->x1, a->y1, (uint16_t *)px, a->x2 - a->x1 + 1, a->y2 - a->y1 + 1);
#endif
  lv_disp_flush_ready(d);
}

static uint16_t xpt_read(uint8_t cmd) {
  digitalWrite(T_CS, LOW);
  for (int i = 7; i >= 0; i--) {
    digitalWrite(T_MOSI, (cmd >> i) & 1);
    digitalWrite(T_CLK, HIGH); digitalWrite(T_CLK, LOW);
  }
  uint16_t v = 0;
  for (int i = 0; i < 16; i++) {
    digitalWrite(T_CLK, HIGH);
    v = (v << 1) | digitalRead(T_MISO);
    digitalWrite(T_CLK, LOW);
  }
  digitalWrite(T_CS, HIGH);
  return (v >> 3) & 0x0FFF;   // 16 bit dibaca: [null][12 bit data][000] -> geser 3 (bukan 4, itu setengah skala)
}

// Sentuhan + deteksi geseran ala Layar.ino: titik awal vs titik akhir dinilai saat jari lepas.
//  - debounce 60 ms agar sentuhan resistif yang putus-putus tidak memutus geseran
//  - geseran 4 arah: sumbu dominan > SWIPE_MIN piksel (toleran, tidak perlu lurus sempurna)
#define TOUCH_DEBUG 0   // 1 = cetak koordinat sentuh ke Serial (115200)
#define SWIPE_MIN 40
#define RELEASE_MS 100
#define GERAK_MAX 18    // jari bergeser lebih dari ini = bukan ketukan
volatile int16_t touch_dbg[8];   // geseran terakhir: awal x, y, akhir x, y (layar) + awal & akhir mentah (tampil di /status)
static void touch_cb(lv_indev_drv_t *, lv_indev_data_t *data) {
  static bool down = false;
  static int sx = 0, sy = 0, lx = 0, ly = 0;
  static uint32_t lastSeen = 0;
  uint32_t now = millis();
  if (digitalRead(T_IRQ) == LOW) {
    uint32_t ax = 0, ay = 0;
    for (int i = 0; i < 4; i++) { ax += xpt_read(0xD0); ay += xpt_read(0x90); }
    // panel ini: kanal 0x90 = sumbu X layar (terbalik), kanal 0xD0 = sumbu Y layar. Diukur di alat.
    lx = constrain(map(ay / 4, T_YMAX, T_YMIN, 0, 320), 0, 319);
    ly = constrain(map(ax / 4, T_XMIN, T_XMAX, 0, 240), 0, 239);
    lastSeen = now;
    if (!down) { down = true; sx = lx; sy = ly; ui_swiped = false; touch_dbg[0] = lx; touch_dbg[1] = ly; touch_dbg[4] = ax / 4; touch_dbg[5] = ay / 4; }
    else if (abs(lx - sx) > GERAK_MAX || abs(ly - sy) > GERAK_MAX) ui_swiped = true;   // sedang menggeser: batalkan klik
    touch_dbg[2] = lx; touch_dbg[3] = ly; touch_dbg[6] = ax / 4; touch_dbg[7] = ay / 4;
  } else if (down && now - lastSeen > RELEASE_MS) {          // jari benar-benar lepas
    down = false;
    int dx = lx - sx, dy = ly - sy, ax = abs(dx), ay = abs(dy);
    // arah dominan: geser harus > SWIPE_MIN dan jelas lebih panjang dari sumbu lain (rasio 1,3x)
    if (ax > SWIPE_MIN && ax * 10 > ay * 13) {
      ui_swiped = true;                                      // set sebelum LVGL memproses "lepas" (cegah klik)
      ui_swipe(dx < 0 ? UI_SWIPE_LEFT : UI_SWIPE_RIGHT);
    } else if (ay > SWIPE_MIN && ay * 10 > ax * 13) {
      ui_swiped = true;
      ui_swipe(dy < 0 ? UI_SWIPE_UP : UI_SWIPE_DOWN);        // jari naik = layar di bawah muncul
    }
  }
#if TOUCH_DEBUG
  if (down) { static uint32_t ld = 0; if (now - ld > 100) { ld = now; Serial.printf("touch x=%d y=%d\n", lx, ly); } }
#endif
  data->point.x = lx; data->point.y = ly;
  data->state = down ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
}

// ---- aksi tombol -> alur ----
// Alur minum obat (dimulai dari "Saya siap" / "Minum sekarang"):
//   Wajah -> PPG -> Dispensing -> Selesai -> Beranda. Geser layar / Batal menghentikan alur otomatis.
static bool flow = false;
static ui_screen_t flow_at = UI_HOME;
static uint32_t flow_t = 0;
static void flow_go(ui_screen_t sc) { flow_at = sc; flow_t = millis(); ui_show(sc); }
static void T(const char *en, const char *id) { ui_toast(ui_state()->lang_id ? id : en); }

// Cek kesehatan sebelum kaplet keluar (LINK_MODE): jari harus menempel dan HR + SpO2 terbaca
// selama PPG_STABIL_MS (total minimal PPG_MIN_MS). Tanpa jari PPG_BATAS_MS -> kembali ke Beranda.
#define PPG_MIN_MS    10000
#define PPG_STABIL_MS 5000
#define PPG_BATAS_MS  180000
static uint32_t ppg_t0 = 0, ppg_ok_t = 0, ppg_jari_t = 0;
static void ppg_mulai() { ppg_t0 = ppg_jari_t = millis(); ppg_ok_t = 0; }

// gula darah isian pengguna, disimpan di NVS
static Preferences vital;
static void vital_muat() {
  vital.begin("vital", false);
  ui_state_t *s = ui_state();
  s->glucose = vital.getInt("gula", 0);
  vital.getString("gulaW", s->glu_time, sizeof s->glu_time);
  s->lang_id = vital.getBool("indo", true);
}
static void vital_simpan() {
  ui_state_t *s = ui_state();
  struct tm t;
  char w[12] = "";
  if (jam_lokal(&t)) strftime(w, sizeof w, "%H:%M %d/%m", &t);
  // ui.cpp mengosongkan waktu pada nilai yang baru diisi
  if (s->glucose && !s->glu_time[0]) strlcpy(s->glu_time, w, sizeof s->glu_time);
  vital.putInt("gula", s->glucose);
  vital.putString("gulaW", s->glu_time);
}

static void on_action(ui_action_t a) {
  ui_state_t *s = ui_state();
  char b[56];
  switch (a) {
    case UI_ACT_READY: case UI_ACT_TAKE_NOW:
      s->face_progress = 0; s->disp_i = 1;
      if (s->blister_left <= 0) { T("Blister empty - refill first", "Blister habis - isi ulang dulu"); ui_show(UI_REFILL); break; }
#if LINK_MODE
      {
        disp_status_t st; disp_status(&st);
        if (st.mode == 'A' && !st.jadwal) { T("Not dose time yet", "Belum jadwal minum obat"); ui_show(UI_HOME); break; }
      }
      // cek kesehatan dulu (jari di MAX30102), kaplet keluar setelah PPG terbaca; lalu kamera memverifikasi minum
      audio_stop(); ppg_mulai(); flow = true; flow_go(UI_PPG);
      T("Place your finger on the sensor", "Tempelkan jari di sensor"); break;
#else
      flow = true; flow_go(UI_FACE); break;
#endif
    case UI_ACT_SNOOZE:
      flow = false;
      ui_show(UI_HOME); T("Reminder again in 5 minutes", "Diingatkan lagi 5 menit"); break;
    case UI_ACT_HOME: flow = false; ui_show(UI_HOME); break;
    case UI_ACT_CANCEL: flow = false; ui_show(UI_HOME); T("Cancelled", "Dibatalkan"); break;
    case UI_ACT_LANGUAGE: s->lang_id = !s->lang_id; vital.putBool("indo", s->lang_id); ui_show(UI_SETTINGS); T("Language: English", "Bahasa: Indonesia"); break;
    case UI_ACT_REFILL_START:
#if LINK_MODE
      link_send("RESET"); ui_show(UI_HOME); break;
#else
      s->blister_left = 28; s->blister_row = 1; s->taken_mask = 0;
      ui_show(UI_HOME); T("New blister: 28 caplets", "Blister baru: 28 kaplet"); break;
#endif
    case UI_ACT_MODE:
#if LINK_MODE
      link_send(link_mode() == 'A' ? "MODE,M" : "MODE,A"); ui_show(UI_SETTINGS);
#else
      s->autonomous = !s->autonomous; ui_show(UI_SETTINGS);
#endif
      break;
    case UI_ACT_SAVE_VITAL: vital_simpan(); break;
    case UI_ACT_CALL_PMO: T("Calling PMO...", "Menghubungi PMO..."); break;
    case UI_ACT_CALIBRATE: T("Calibration started...", "Kalibrasi dimulai..."); break;
    case UI_ACT_ENROLL_FACE:
      flow = false; s->face_progress = 0; ui_show(UI_FACE); T("Face the camera to enroll", "Hadapkan wajah ke kamera"); break;
    case UI_ACT_WIFI: snprintf(b, sizeof b, "Wi-Fi: %s", s->wifi); ui_toast(b); break;
    case UI_ACT_DEVICE_ID: snprintf(b, sizeof b, "ID: %s", s->device_id); ui_toast(b); break;
    case UI_ACT_OPEN_ALARM: flow = false; ui_show(UI_ALARM); break;
    case UI_ACT_OPEN_REFILL:
      flow = false;
#if LINK_MODE
      link_send("EJECT");                                     // wadah naik ke posisi masuk/keluar
#endif
      ui_show(UI_REFILL); break;
    default: break;
  }
}

// dipanggil dari loop(): menjalankan alur otomatis selama pengguna tidak menggeser/menutupnya
static void flow_tick(uint32_t now) {
  if (!flow) return;
  ui_state_t *s = ui_state();
  // hasil verifikasi (link.cpp) memindahkan ke "Selesai": lanjutkan alur supaya kembali ke Beranda
  if (LINK_MODE && flow_at == UI_DISPENSE && ui_current() == UI_DONE) { flow_at = UI_DONE; flow_t = now; }
  if (ui_current() != flow_at) { flow = false; return; }   // pengguna pindah layar sendiri
  switch (flow_at) {
    case UI_FACE:     if (s->face_progress >= 100 && now - flow_t > 900) flow_go(UI_PPG); break;
    case UI_PPG:
#if LINK_MODE
      {
        bool jari = link_jari();
        bool terbaca = jari && s->hr > 0 && s->spo2 > 0;
        if (jari) ppg_jari_t = now;
        if (!terbaca) ppg_ok_t = 0; else if (!ppg_ok_t) ppg_ok_t = now;
        if (terbaca && now - ppg_ok_t >= PPG_STABIL_MS && now - ppg_t0 >= PPG_MIN_MS) {
          s->disp_i = 0; link_send("TAKE"); flow_go(UI_DISPENSE);   // dispenser bekerja; layar mengikuti statusnya (link.cpp)
        } else if (now - ppg_jari_t > PPG_BATAS_MS) {
          flow = false; ui_show(UI_HOME); T("Health check not done", "Cek kesehatan belum dilakukan");
        }
      }
      break;
#endif
      if (now - flow_t > 15000) {                              // simulasi: PPG jari +-15 dtk
        s->disp_i = 1; s->taken_mask = 0x1F; flow_go(UI_DISPENSE);
      }
      break;
    case UI_DISPENSE:
#if LINK_MODE
      if (now - flow_t > 7000 && !link_dispensing()) {        // TAKE ditolak (mis. dosis sudah keluar)
        flow = false; ui_show(UI_HOME); T("Dispenser did not respond", "Dispenser tidak merespons");
      }
      break;
#endif
      if (s->disp_i >= s->disp_n && now - flow_t > 5500) {      // dosis keluar -> catat
        s->blister_left = max(0, s->blister_left - s->caplets_per_dose);
        s->week_taken = min(7, s->week_taken + 1);
        s->streak++;
        strcpy(s->done_time, s->clock);
        flow_go(UI_DONE);
      }
      break;
    case UI_DONE:
      if (now - flow_t > 5000) {
        flow = false;
        if (s->blister_left <= 0) { ui_show(UI_REFILL); T("Blister empty - ask your PMO to refill", "Blister habis - minta PMO isi ulang"); }
        else ui_show(UI_HOME);
      }
      break;
    default: flow = false; break;
  }
}

void setup() {
#if LINK_MODE
  disp_init();                       // servo diposisikan paling awal
#endif
  pinMode(TFT_BL, OUTPUT); digitalWrite(TFT_BL, HIGH);
  pinMode(T_CLK, OUTPUT); pinMode(T_MOSI, OUTPUT); pinMode(T_CS, OUTPUT); pinMode(T_MISO, INPUT); pinMode(T_IRQ, INPUT);
  digitalWrite(T_CS, HIGH);
  gfx->begin(40000000);
  gfx->invertDisplay(PANEL_INVERT);
  gfx->fillScreen(0x0000);

  lv_init();
  buf1 = (lv_color_t *)heap_caps_malloc(320 * 40 * sizeof(lv_color_t), MALLOC_CAP_DMA);
  lv_disp_draw_buf_init(&draw_buf, buf1, NULL, 320 * 40);
  static lv_disp_drv_t dd;
  lv_disp_drv_init(&dd);
  dd.hor_res = 320; dd.ver_res = 240;
  dd.flush_cb = flush_cb;
  dd.draw_buf = &draw_buf;
  lv_disp_drv_register(&dd);
  static lv_indev_drv_t id;
  lv_indev_drv_init(&id);
  id.type = LV_INDEV_TYPE_POINTER;
  id.read_cb = touch_cb;
  lv_indev_drv_register(&id);

  ui_init();
  vital_muat();
  ui_set_action_cb(on_action);
  audio_init();
#if LINK_MODE
  link_init();
#endif
}

#if DEMO_MODE
// urutan demo: beranda -> alarm -> wajah -> PPG -> dispensing -> selesai -> terlewat -> isi ulang -> pengaturan
static const ui_screen_t demo[] = {UI_HOME, UI_ALARM, UI_FACE, UI_PPG, UI_DISPENSE, UI_DONE, UI_MISSED, UI_REFILL, UI_SETTINGS};
static uint8_t di = 0;
#endif
static uint32_t t_next = 5600, t_tick = 0;   // splash beranimasi ±5 dtk
static float ph = 0;

void loop() {
  static uint32_t last = millis();
  uint32_t now = millis();
#if !LV_TICK_CUSTOM
  lv_tick_inc(now - last);
#endif
  last = now;
  lv_timer_handler();
  ui_state_t *s = ui_state();
#if LINK_MODE
  // alarm berbunyi + pasien menempelkan jari di MAX30102 = sama dengan ketuk "Saya siap"
  if (ui_current() == UI_ALARM && link_jari()) on_action(UI_ACT_READY);
#endif
  flow_tick(now);
  audio_tick();
  {                                  // suara mengikuti layar yang baru muncul
    static ui_screen_t prev = UI_BOOT;
    ui_screen_t cur = ui_current();
    if (cur != prev) {
      prev = cur;
      if (cur == UI_ALARM && !LINK_MODE) audio_play(AU_ALARM);   // LINK_MODE: link.cpp (tahap T0 / T+15)
      else if (cur == UI_DISPENSE) audio_play(AU_DISPENSE);
      else if (cur == UI_DONE) audio_play(AU_DONE);
      else if (cur == UI_MISSED) audio_play(AU_MISSED);
    }
  }
#if LINK_MODE
  link_tick();
  ota_tick();
#endif
#if DEMO_MODE
  if (now > t_next) {
    ui_screen_t sc = demo[di];
    di = (di + 1) % (sizeof demo / sizeof demo[0]);
    if (sc == UI_FACE) s->face_progress = 0;
    if (sc == UI_DISPENSE) s->disp_i = 1;
    ui_show(sc);
    t_next = now + (sc == UI_FACE || sc == UI_PPG || sc == UI_DISPENSE ? 6000 : 4000);
  }
#else
  if (ui_current() == UI_BOOT && now > t_next) ui_show(UI_HOME);   // splash lalu beranda
#endif
  if (now - t_tick > 30) {          // animasi nilai (data simulasi sampai sensor asli dipasang)
    t_tick = now;
    ph += 0.21f * (s->hr > 30 ? s->hr / 78.0f : 1.0f);   // gelombang PPG mengikuti detak jam tangan
    float beat = fmodf(ph, 6.2832f);
    int v = 45 + (int)(10 * sinf(ph * 0.5f));
    if (beat < 0.5f) v += (int)(50 * sinf(beat * 6.2832f));
    if (LINK_MODE && !s->finger) v = 50;                     // tanpa jari: garis datar
    ui_ppg_push(constrain(v, 0, 100));
    if (ui_current() == UI_FACE && s->face_progress < 100) { s->face_progress++; ui_refresh(); }
    if (!LINK_MODE && ui_current() == UI_DISPENSE && s->disp_i < s->disp_n) {
      static uint32_t lastd = 0;
      if (now - lastd > 1800) { lastd = now; s->disp_i++; s->taken_mask |= 1UL << (4 + s->disp_i - 2); ui_refresh(); }
    }
    if (ui_current() == UI_ALARM && s->alarm_left_s > 0) {
      static uint32_t lasta = 0;
      if (now - lasta >= 1000) { lasta = now; s->alarm_left_s--; ui_refresh(); }
    }
  }
  delay(5);
}
