// ARTA-C device UI (LVGL 8.3) - konsep B "glass depth", layar CYD 320x240.
#pragma once
#include "lvgl.h"

typedef enum {
  UI_BOOT, UI_HOME, UI_ALARM, UI_FACE, UI_PPG, UI_DISPENSE, UI_DONE, UI_REFILL, UI_MISSED, UI_SETTINGS, UI_MENU, UI_INPUT, UI_COUNT
} ui_screen_t;

typedef enum {   // aksi dari tombol layar -> logika aplikasi
  UI_ACT_READY, UI_ACT_SNOOZE, UI_ACT_TAKE_NOW, UI_ACT_CALL_PMO, UI_ACT_REFILL_START,
  UI_ACT_CALIBRATE, UI_ACT_ENROLL_FACE, UI_ACT_LANGUAGE, UI_ACT_HOME,
  UI_ACT_CANCEL, UI_ACT_WIFI, UI_ACT_DEVICE_ID, UI_ACT_OPEN_ALARM, UI_ACT_OPEN_REFILL, UI_ACT_MODE,
  UI_ACT_OPEN_HEALTH, UI_ACT_OPEN_SETTINGS, UI_ACT_SAVE_VITAL
} ui_action_t;

typedef struct {
  char clock[6];          // "06:52"
  int temp_c, humidity, battery;
  char next_dose[6];      // "07:00"
  int minutes_to_dose;
  int caplets_per_dose;
  int day, total_days;
  int blister_left;       // dari blister_total
  int blister_total;      // kantong yang bisa dikeluarkan (21: kolom 4,3,2)
  int week_taken, week_total;   // dosis terverifikasi 7 hari terakhir / dosis terjadwal 7 hari
  int alarm_left_s;       // hitung mundur respon
  int face_progress;      // 0..100
  int hr, spo2;
  int rmssd, sdnn, pnn50;        // HRV (ms, ms, %), berlaku bila hrv = true
  bool hrv;
  int glucose;                   // diisi manual dari glukometer; 0 = belum ada
  char glu_time[12];             // waktu pengisian "HH:MM dd/mm"
  bool finger;
  int disp_i, disp_n, blister_row;
  uint32_t taken_mask;    // bit (row*4+col) = kantong sudah kosong
  uint32_t unused_mask;   // bit (row*4+col) = sel tidak terjangkau mekanisme (kolom 1)
  char done_time[6];
  int streak;
  char wifi[24];
  char device_id[20];
  int cur_cell;           // sel blister yang sedang dikeluarkan (-1 = ikuti disp_i, mode demo)
  bool online;            // ESP32-C3 terhubung
  bool autonomous;        // mode C3: true = otomatis (ikut jadwal), false = manual
  bool lang_id;           // false = English, true = Bahasa Indonesia
} ui_state_t;

void ui_init(void);
void ui_show(ui_screen_t s);
ui_screen_t ui_current(void);
ui_state_t *ui_state(void);
void ui_refresh(void);                  // tulis ulang label dari state
void ui_ppg_push(int16_t sample);       // satu sampel gelombang PPG (0..100)
void ui_set_action_cb(void (*cb)(ui_action_t));
void ui_toast(const char *msg);         // pesan singkat di bawah layar (hilang sendiri ~2 dtk)
typedef enum { UI_SWIPE_LEFT, UI_SWIPE_RIGHT, UI_SWIPE_UP, UI_SWIPE_DOWN } ui_swipe_t;
void ui_swipe(ui_swipe_t dir);          // pindah layar menurut peta 2D (lihat ui.cpp)
extern volatile bool ui_swiped;         // true bila sentuhan terakhir adalah geseran (bukan ketukan)
