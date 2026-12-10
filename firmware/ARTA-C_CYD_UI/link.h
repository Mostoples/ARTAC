// Penghubung layar CYD <-> perangkat ARTA-C lain.
//   ESP-NOW                    : ESP32-CAM (buzzer, verifikasi minum obat, DHT22, MAX30102)
//   WiFi + Firebase RTDB       : data Smartwatch (/watch), status dispenser (/dispenser), suhu-lembap (/room)
//   NTP                        : jam di header & jadwal
#pragma once
#include <stdbool.h>

void link_init(void);               // panggil di setup(), SESUDAH ui_init() dan disp_init()
void link_tick(void);               // panggil di loop(): jalankan dispenser & terapkan data ke layar
void link_send(const char *cmd);    // "MODE,A" | "MODE,M" | "DISP" | "TAKE" | "RESET" | "EJECT"
bool link_watch_ok(void);           // data Smartwatch masih baru (< 90 dtk)
void link_diag(char *out, unsigned n);  // JSON diagnosis untuk http://arta-layar.local/status
char link_mode(void);               // 'A' otomatis | 'M' manual
void link_pause(bool p);            // hentikan sementara lalu lintas Firebase (dipakai saat update OTA)
bool link_jari(void);               // jari menempel di MAX30102 (lewat ESP32-CAM)
bool link_dispensing(void);         // sedang mengeluarkan / menunggu verifikasi
