// Mekanisme dispenser di layar CYD: 3 servo, jadwal, stok blister, verifikasi minum obat lewat ESP32-CAM.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <time.h>

// Waktu lokal tanpa menunggu; false bila jam belum sinkron. Pengganti getLocalTime(t, 0),
// yang sesekali gagal palsu (millis() berganti) sehingga jam di layar berkedip "--:--".
static inline bool jam_lokal(struct tm *t) {
  time_t n = time(nullptr);
  localtime_r(&n, t);
  return t->tm_year > 116;
}

// Hanya 3 kolom blister yang terjangkau kereta: kolom fisik 2, 3, 4 (kolom 1 tidak dipakai).
#define KOLOM      3
#define BARIS      7
#define TOTAL_OBAT (KOLOM * BARIS)   // 21 kantong
#define KOLOM_FISIK_TOTAL 4            // kolom blister sebenarnya (untuk gambar di layar)

enum { DS_SIAP = 0, DS_KELUAR = 1, DS_TUNGGU = 2, DS_HABIS = 3 };

typedef struct {
  char mode;             // 'A' otomatis | 'M' manual
  int  used, taken;      // kantong terpakai & yang terverifikasi diminum
  int  state;            // DS_*
  char next[8];          // jadwal berikutnya "HH:MM"
  bool jadwal;           // sekarang di jendela jadwal & dosisnya belum keluar
  int  sisa_s;           // detik tersisa di jendela jadwal
} disp_status_t;

void disp_init(void);                      // panggil paling awal di setup()
void disp_tick(void);                      // panggil di loop(), tidak memblokir lama
void disp_cmd(const char *cmd);            // "MODE,A" | "MODE,M" | "DISP" | "TAKE" | "RESET" | "EJECT"
void disp_status(disp_status_t *out);
bool disp_uji(char servo, int nomor, float sudut, bool adaSudut);   // uji kalibrasi 'h'/'v'/'p', lihat dispenser.cpp
void disp_posisi(char *buf, size_t n);     // sudut servo sekarang (JSON) untuk /posisi
int  disp_kolom_fisik(int kantong);        // kolom blister fisik 1..4 untuk kantong 0..TOTAL_OBAT-1

// disediakan link.cpp
void link_bip(uint8_t jumlah);             // bunyikan buzzer di ESP32-CAM
void link_watch(uint32_t id, uint8_t kantong);   // id 0 = hentikan
uint8_t link_watch_status(uint32_t id);    // WATCH_* untuk sesi id
bool link_cam_ok(void);
void link_msg(const char *id_text);        // toast + dicatat ke RTDB
