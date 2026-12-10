// Lihat ota.h. ArduinoOTA dijalankan dari loop() agar layar boleh digambar langsung dari callback-nya.
#include "ota.h"
#include "audio.h"
#include <Arduino.h>
#include <WiFi.h>
#include <ArduinoOTA.h>
#include <WebServer.h>
#include <lvgl.h>
#include "arta_config.h"
#include "link.h"
#include "dispenser.h"

static lv_obj_t *box, *label, *bar;
static WebServer web(80);                           // diagnosis /status, uji servo /uji, /posisi

static void show(const char *text, int pct) {
  if (!box) {                                       // layar penutup di atas UI
    box = lv_obj_create(lv_layer_top());
    lv_obj_set_size(box, 320, 240);
    lv_obj_set_style_bg_color(box, lv_color_black(), 0);
    lv_obj_set_style_border_width(box, 0, 0);
    lv_obj_set_style_radius(box, 0, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    label = lv_label_create(box);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, -20);
    bar = lv_bar_create(box);
    lv_obj_set_size(bar, 240, 12);
    lv_obj_align(bar, LV_ALIGN_CENTER, 0, 16);
  }
  lv_label_set_text(label, text);
  lv_bar_set_value(bar, pct, LV_ANIM_OFF);
  lv_refr_now(NULL);
}

static void begin_ota(void) {
  ArduinoOTA.setHostname(ARTA_OTA_HOST);
  ArduinoOTA.setPassword(ARTA_OTA_PASS);
  ArduinoOTA.onStart([]() { link_pause(true); show("Updating firmware...", 0); });
  ArduinoOTA.onProgress([](unsigned int done, unsigned int total) {
    static int last = -1;
    int pct = total ? (int)((uint64_t)done * 100 / total) : 0;
    if (pct == last) return;
    last = pct;
    char b[40];
    snprintf(b, sizeof b, "Updating firmware... %d%%", pct);
    show(b, pct);
  });
  ArduinoOTA.onEnd([]() { show("Done. Restarting...", 100); });
  ArduinoOTA.onError([](ota_error_t e) {
    if (!box) return;                               // gagal sebelum mulai (mis. sandi salah)
    char b[40];
    snprintf(b, sizeof b, "Update failed (error %d)", (int)e);
    show(b, 0);
    delay(3000);
    lv_obj_del(box); box = NULL;
    link_pause(false);
  });
  ArduinoOTA.begin();
  web.on("/status", []() { char b[256]; link_diag(b, sizeof b); web.send(200, "application/json", b); });
  web.on("/uji", []() {                            // ?servo=h|v|p (bawaan h) & kolom= / baris= / sudut=
    String sv = web.arg("servo");
    char servo = sv.length() ? sv[0] : 'h';
    int nomor = web.arg(servo == 'v' ? "baris" : "kolom").toInt();   // argumen kosong -> 0
    bool ok = disp_uji(servo, nomor, web.arg("sudut").toFloat(), web.hasArg("sudut"));
    char b[96];
    if (ok) { disp_posisi(b, sizeof b); web.send(200, "text/plain", "bergerak, posisi sebelumnya " + String(b)); }
    else web.send(409, "text/plain", "ditolak: alat sedang bekerja, atau nilai di luar batas (h: kolom 2-4 / sudut 60-120, v: baris 1-7 / sudut 0-150, p: sudut 0-180)\n");
  });
  web.on("/audio", []() {                          // ?f=1..6 putar klip, &vol=0..30, ?stop=1
    if (web.hasArg("vol")) audio_volume(web.arg("vol").toInt());
    if (web.hasArg("stop")) audio_stop();
    else if (web.hasArg("f")) audio_play((audio_klip_t)web.arg("f").toInt());
    char b[48]; snprintf(b, sizeof b, "{\"vol\":%u,\"busy\":%d}\n", audio_get_volume(), (int)audio_busy());
    web.send(200, "application/json", b);
  });
  web.on("/posisi", []() { char b[96]; disp_posisi(b, sizeof b); web.send(200, "application/json", b); });
  web.begin();
}

void ota_tick(void) {
  static bool started = false;
  if (WiFi.status() != WL_CONNECTED) return;
  if (!started) { begin_ota(); started = true; }
  ArduinoOTA.handle();
  web.handleClient();
}
