// Suara lewat DFPlayer Mini + speaker. Kirim perintah satu arah lewat UART2 (TX = GPIO3, pin "RX" di header CYD).
// Isi microSD (FAT32), mp3 44,1 kHz mono dinormalisasi:
//   /01/001.mp3 ... = English      /02/001.mp3 ... = Bahasa Indonesia   (nomor file = audio_klip_t)
// Klip 001, 007, 005 sebaiknya direkam oleh orang terdekat pasien ("notifikasi humanoid", dokumen I2ASPO).
#pragma once
#include <stdint.h>

typedef enum {
  AU_ALARM    = 1,   // "Waktunya minum obat"
  AU_DISPENSE = 2,   // "Obat sedang dikeluarkan"
  AU_MINUM    = 3,   // "Silakan minum obat di depan kamera"
  AU_DONE     = 4,   // "Terima kasih, obat sudah diminum"
  AU_MISSED   = 5,   // "Obat belum diminum, PMO diberi tahu"
  AU_HABIS    = 6,   // "Blister habis, minta PMO isi ulang"
  AU_ALARM15  = 7,   // "Sudah lewat 15 menit, ayo minum obat sekarang" (lebih tegas)
  AU_JUMLAH   = 7
} audio_klip_t;

void audio_init(void);               // panggil di setup()
void audio_tick(void);               // panggil di loop(), tidak memblokir
void audio_play(audio_klip_t k);     // folder mengikuti bahasa layar (ui_state()->lang_id)
void audio_play_nanti(audio_klip_t k, uint32_t ms);   // putar setelah ms (agar tidak memotong klip lain)
void audio_stop(void);
void audio_volume(uint8_t v);        // 0..30
uint8_t audio_get_volume(void);
bool audio_busy(void);               // true saat memutar (butuh pin BUSY), false bila tidak diketahui
