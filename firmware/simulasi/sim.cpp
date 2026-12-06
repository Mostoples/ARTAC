// Menjalankan ui.cpp asli di laptop: simpan gambar tiap layar (PPM) dan peta hasil geser (nav.json).
#include <stdio.h>
#include <string.h>
#include "lvgl.h"
#include "ui.h"

static uint32_t now_ms = 0;
extern "C" uint32_t millis(void) { return now_ms; }
static lv_color_t fb[320 * 240], buf[320 * 240];
static void flush(lv_disp_drv_t *d, const lv_area_t *a, lv_color_t *px) {
  for (int y = a->y1; y <= a->y2; y++)
    for (int x = a->x1; x <= a->x2; x++) fb[y * 320 + x] = *px++;
  lv_disp_flush_ready(d);
}
static void run(int ms) { for (int t = 0; t < ms; t += 10) { now_ms += 10; lv_timer_handler(); } }
static void dump(const char *path) {
  lv_obj_invalidate(lv_scr_act()); lv_refr_now(NULL);
  FILE *f = fopen(path, "wb");
  fprintf(f, "P6\n320 240\n255\n");
  for (int i = 0; i < 320 * 240; i++) {
    uint32_t c = lv_color_to32(fb[i]);
    uint8_t rgb[3] = {(uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c};
    fwrite(rgb, 1, 3, f);
  }
  fclose(f);
}

// geser: 1 = dibuka lewat geser kanan dari Beranda; aksi >= 0 = lalu diketuk dari Menu
static const struct { const char *nama; ui_screen_t id; } L[] = {
  {"beranda", UI_HOME}, {"menu", UI_MENU}, {"kesehatan", UI_PPG}, {"isi_tensi", UI_INPUT}, {"isi_gula", UI_INPUT},
  {"isi_ulang", UI_REFILL}, {"pengaturan", UI_SETTINGS}, {"alarm", UI_ALARM}, {"wajah", UI_FACE}, {"ppg_alur", UI_PPG},
  {"dispensing", UI_DISPENSE}, {"selesai", UI_DONE}, {"terlewat", UI_MISSED}};
static const int N = sizeof L / sizeof L[0];

// ketuk titik (x, y) seperti jari
static int tx = 0, ty = 0; static bool tekan = false;
static void sentuh(lv_indev_drv_t *, lv_indev_data_t *d) { d->point.x = tx; d->point.y = ty; d->state = tekan ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL; }
static void ketuk(int x, int y) { tx = x; ty = y; tekan = true; run(80); tekan = false; run(600); }

static void buka(int i) {
  const char *n = L[i].nama;
  ui_show(UI_HOME); run(600);
  bool lewat_menu = !strcmp(n, "menu") || !strcmp(n, "kesehatan") || !strncmp(n, "isi_", 4) || !strcmp(n, "pengaturan");
  if (!lewat_menu) { ui_show(L[i].id); run(600); return; }
  ui_swipe(UI_SWIPE_LEFT); run(600);                           // Menu
  if (!strcmp(n, "kesehatan") || !strcmp(n, "isi_tensi") || !strcmp(n, "isi_gula")) ketuk(100, 60);
  if (!strcmp(n, "isi_tensi")) ketuk(160, 180);
  if (!strcmp(n, "isi_gula")) ketuk(262, 180);
  if (!strcmp(n, "isi_ulang")) ketuk(100, 122);
  if (!strcmp(n, "pengaturan")) ketuk(100, 184);
}

int main() {
  lv_init();
  static lv_disp_draw_buf_t db; lv_disp_draw_buf_init(&db, buf, NULL, 320 * 240);
  static lv_disp_drv_t dd; lv_disp_drv_init(&dd);
  dd.hor_res = 320; dd.ver_res = 240; dd.flush_cb = flush; dd.draw_buf = &db;
  lv_disp_drv_register(&dd);
  static lv_indev_drv_t in; lv_indev_drv_init(&in); in.type = LV_INDEV_TYPE_POINTER; in.read_cb = sentuh;
  lv_indev_drv_register(&in);
  ui_init();
  ui_set_action_cb([](ui_action_t a) {                         // aksi yang di alat ditangani .ino
    if (a == UI_ACT_OPEN_REFILL) ui_show(UI_REFILL);
    else if (a == UI_ACT_HOME) ui_show(UI_HOME);
  });
  ui_state_t *S = ui_state();
  S->lang_id = true; S->autonomous = true;                     // data contoh
  strcpy(S->wifi, "* arta-c"); strcpy(S->device_id, "ARTA-C");
  S->blister_left = 26; S->caplets_per_dose = 1; S->disp_n = 1; S->disp_i = 0; S->taken_mask = 3; S->cur_cell = 2; S->blister_row = 1;
  S->face_progress = 60; S->day = 12; S->week_taken = 11; S->week_total = 14; S->streak = 5;
  S->bp_sys = 0; S->glucose = 0; S->hr = 0; S->spo2 = 0;
  run(3600); dump("splash.ppm");

  static const char *arah[] = {"kiri", "kanan", "atas", "bawah"};
  static const ui_swipe_t D[] = {UI_SWIPE_LEFT, UI_SWIPE_RIGHT, UI_SWIPE_UP, UI_SWIPE_DOWN};
  FILE *j = fopen("nav.json", "w");
  fprintf(j, "{");
  for (int i = 0; i < N; i++) {
    buka(i);
    if (ui_current() != L[i].id) { fprintf(stderr, "gagal membuka %s\n", L[i].nama); return 1; }
    for (int k = 0; k < 64; k++) { int p = k % 16; ui_ppg_push(p == 4 ? 95 : p == 5 ? 20 : 45); }
    run(200);
    char path[64]; snprintf(path, sizeof path, "%s.ppm", L[i].nama); dump(path);
    fprintf(j, "%s\"%s\":{", i ? "," : "", L[i].nama);
    for (int d = 0; d < 4; d++) {
      buka(i);
      ui_swipe(D[d]); run(600);
      const char *hasil = L[i].nama;                             // tidak berubah
      if (ui_current() != L[i].id)
        for (int k = 0; k < N; k++)
          if (L[k].id == ui_current()) { hasil = L[k].nama; break; }
      fprintf(j, "%s\"%s\":\"%s\"", d ? "," : "", arah[d], hasil);
    }
    fprintf(j, "}");
  }
  fprintf(j, "}\n");
  fclose(j);
  return 0;
}
