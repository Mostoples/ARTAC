// Lihat dispenser.h. Wiring (lihat ../WIRING.md):
//   servo vertical   (penurun wadah, baris)  -> IO27 (CN1)
//   servo horizontal (tuas kereta, kolom)    -> IO22 (CN1)
//   servo pelatuk    (dorong kaplet)         -> IO1 / TX (P1/P5)
// IO1 = TX UART0, jadi sketch ini TIDAK BOLEH memakai Serial.
#include "dispenser.h"
#include "audio.h"
#include <Arduino.h>
#include <Preferences.h>
#include <time.h>
#include "arta_proto.h"

// ================= pin =================
#define PIN_VERTIKAL    27
#define PIN_HORIZONTAL  22
#define PIN_PELATUK     1

// ================= tahap pengembangan =================
// 1 = hanya servo vertical yang dipasang. Tiap dosis wadah naik LANGKAH_DEV_DEG (0, 30, ... 180), lalu dosis
//     berikutnya kembali ke 0. Horizontal & pelatuk tidak diberi sinyal. 0 = mekanisme lengkap (3 servo).
#define HANYA_VERTIKAL  1
static const float LANGKAH_DEV_DEG = 30.0f;
static const int   POSISI_DEV = (int)(180.0f / LANGKAH_DEV_DEG) + 1;   // 0..180 = 7 posisi

// ================= KALIBRASI (WAJIB diuji di alat) =================
static const float BARIS1_DEG     = 17.2f;     // servo vertical di baris 1
static const float DEG_PER_BARIS  = 19.6f;     // baris 7 = 134,8 derajat
static const float KELUAR_DEG     = 0.0f;      // posisi masuk/keluar wadah (isi ulang)
// Urutan pemakaian kolom tiap baris: kolom fisik 2 -> 3 -> 4, lalu baris berikutnya kembali ke kolom 2
// (kolom 1 tidak terjangkau). Urutan naik dipakai karena gerak 4 -> 3 tidak pernah sampai tepat.
static const int   KOLOM_FISIK[KOLOM] = {2, 3, 4};
static const float KOLOM_DEG[KOLOM]   = {79.0f, 90.0f, 100.0f};   // sudut horizontal kolom 2 / 3 / 4 (hasil kalibrasi)
static const float PELATUK_NAIK   = 0.0f;
static const float PELATUK_TEMBUS = 180.0f;
static const int   SERVO_MIN_US   = 500;       // MG90S: 500 us = 0 derajat, 2400 us = 180
static const int   SERVO_MAX_US   = 2400;
static const uint32_t MS_PER_DERAJAT = 12;     // sama dengan firmware/test
static const float    DERAJAT_HORIZONTAL = 180.0f; // batas derajat per panggilan: 180 = langsung ke target (sat set)
static const float    DERAJAT_MAKS_LAIN  = 8.0f;   // vertical/pelatuk: batas lompatan bila loop sempat macet
// Servo horizontal punya celah (backlash): dari arah sudut besar (kolom 4 -> 3) kereta berhenti sebelum target.
// Karena itu bila sudut turun, kereta dibawa LEWAT_DEG di bawah target dulu, lalu naik ke target,
// sehingga kolom selalu didekati dari arah yang sama seperti kolom 2 -> 3 (yang terbukti tepat).
static const float    LEWAT_DEG = 0.0f;           // 0 = mati (tidak membantu di alat; urutan kolom sekarang 2 -> 3 -> 4)
static const uint32_t LEWAT_MS  = 350;           // waktu servo mencapai titik lewat sebelum naik ke target
static const uint32_t TAHAN_MS       = 500;    // pelatuk ditahan di bawah
static const uint32_t JEDA_POSISI_MS = 300;

// ================= jadwal =================
struct Jadwal { uint8_t jam, menit; };
static const Jadwal JADWAL[] = {ARTA_JADWAL};          // ubah di ../arta_config.h
static const int JUMLAH_JADWAL = sizeof(JADWAL) / sizeof(JADWAL[0]);
static const int JENDELA_MENIT = ARTA_JENDELA_MENIT;
static const uint32_t TUNGGU_VERIFIKASI_MS = 150000;  // CAM memantau maks 120 dtk
static const uint32_t CAM_HILANG_MS        = 30000;

// ================= servo (LEDC langsung, karena IO1 ikut dipakai) =================
struct Sumbu { uint8_t pin; float pos, target, maks; uint32_t t; bool jalan; float lewat; bool tahap; };   // maks = derajat per panggilan
static Sumbu sv = {PIN_VERTIKAL, 0, 0, DERAJAT_MAKS_LAIN}, sh = {PIN_HORIZONTAL, 0, 0, DERAJAT_HORIZONTAL, 0, false, LEWAT_DEG},
             sp = {PIN_PELATUK, 0, 0, DERAJAT_MAKS_LAIN};

static void tulis(Sumbu &s) {
  if (HANYA_VERTIKAL && s.pin != PIN_VERTIKAL) return;           // servo lain belum dipasang
  float us = SERVO_MIN_US + constrain(s.pos, 0.0f, 180.0f) / 180.0f * (SERVO_MAX_US - SERVO_MIN_US);
  ledcWrite(s.pin, (uint32_t)(us * 16384.0f / 20000.0f));      // 50 Hz, 14 bit
}

// Gerak berbasis waktu: 1 derajat per MS_PER_DERAJAT berapa pun lamanya satu putaran loop
// (render LVGL bisa puluhan ms), dibatasi s.maks derajat per panggilan. true bila sudah sampai.
static bool gerak(Sumbu &s) {
  if (s.pos == s.target && !s.tahap) { s.jalan = false; return true; }
  uint32_t now = millis();
  if (s.maks >= 180.0f) {                                         // sumbu instan (horizontal)
    if (!s.tahap && s.lewat > 0 && s.target < s.pos) {            // sudut turun: lewati target dulu
      s.pos = s.target - s.lewat; tulis(s); s.tahap = true; s.t = now; return false;
    }
    if (s.tahap && now - s.t < LEWAT_MS) return false;
    s.tahap = false; s.pos = s.target; tulis(s); s.jalan = false;
    return true;
  }
  if (!s.jalan) { s.jalan = true; s.t = now - MS_PER_DERAJAT; }   // langkah pertama langsung
  float boleh = min((float)(now - s.t) / MS_PER_DERAJAT, s.maks);
  if (boleh <= 0) return false;
  s.t = now;
  float d = s.target - s.pos;
  s.pos += constrain(d, -boleh, boleh);
  tulis(s);
  if (s.pos == s.target) { s.jalan = false; return true; }
  return false;
}

// ================= keadaan =================
static Preferences prefs;
static char mode = 'A';
static int used = 0, taken = 0;
static uint32_t doseDone = 0;          // kunci dosis jadwal yang sudah dikeluarkan (tahan mati daya)

enum Langkah { DIAM, TARIK, VERTIKAL, HORIZONTAL, JEDA, DORONG, TAHAN, KEMBALI, VERIFIKASI, PARKIR, UJI };
static Langkah langkah = DIAM;
static uint32_t tLangkah = 0, watchId = 0, tCamAda = 0;
static int kantong = 0;
static float parkirDeg = 0;

static float sudutBaris(int p) {
  if (HANYA_VERTIKAL) return (p % POSISI_DEV) * LANGKAH_DEV_DEG;   // 0, 30, ... 180, lalu kembali 0
  return BARIS1_DEG + (p / KOLOM) * DEG_PER_BARIS;
}
static float sudutKolom(int p) { return KOLOM_DEG[p % KOLOM]; }
int disp_kolom_fisik(int p) { return KOLOM_FISIK[p % KOLOM]; }
static void ke(Langkah l) { langkah = l; tLangkah = millis(); }
static void simpan() { prefs.putInt("idx", used); prefs.putInt("ambil", taken); prefs.putChar("mode", mode); }

// Kunci dosis bila sekarang di dalam jendela jadwal, 0 bila tidak / jam belum sinkron.
static uint32_t kunciJendela() {
  struct tm t;
  if (!jam_lokal(&t)) return 0;
  int now = t.tm_hour * 60 + t.tm_min;
  for (int i = 0; i < JUMLAH_JADWAL; i++) {
    int j = JADWAL[i].jam * 60 + JADWAL[i].menit;
    if (now >= j && now < j + JENDELA_MENIT) return (uint32_t)(t.tm_year * 400 + t.tm_yday) * 10 + i + 1;
  }
  return 0;
}

static bool mulai() {
  if (langkah != DIAM)     { link_msg("Sedang bekerja"); return false; }
  if (used >= TOTAL_OBAT)  { link_msg("Blister habis"); link_bip(10); audio_play(AU_HABIS); return false; }
  uint32_t k = kunciJendela();
  if (k && k == doseDone)  { link_msg("Dosis jadwal ini sudah keluar"); return false; }
  if (k) { doseDone = k; prefs.putUInt("dosis", doseDone); }
  kantong = used;
  if (HANYA_VERTIKAL) { sv.target = sudutBaris(kantong + 1); ke(VERTIKAL); return true; }
  sp.target = PELATUK_NAIK;
  ke(TARIK);
  return true;
}

void disp_cmd(const char *c) {
  if (!strcmp(c, "MODE,A") || !strcmp(c, "MODE,M")) {
    mode = c[5]; simpan();
    link_msg(mode == 'A' ? "Mode otomatis" : "Mode manual");
  } else if (!strcmp(c, "DISP")) {
    if (mode != 'M') link_msg("Ganti ke mode manual dulu");
    else mulai();
  } else if (!strcmp(c, "TAKE")) {
    if (mode == 'A' && !kunciJendela()) link_msg("Belum jadwal minum obat");
    else mulai();
  } else if (!strcmp(c, "RESET")) {
    if (langkah != DIAM && langkah != PARKIR) { link_msg("Sedang bekerja"); return; }
    used = 0; taken = 0; simpan();
    parkirDeg = sudutBaris(0); sh.target = sudutKolom(0); sp.target = PELATUK_NAIK; ke(PARKIR);
    link_msg("Blister baru: stok penuh");
  } else if (!strcmp(c, "EJECT")) {
    if (langkah != DIAM && langkah != PARKIR) return;
    parkirDeg = KELUAR_DEG; sp.target = PELATUK_NAIK; ke(PARKIR);
  }
}

// Uji kalibrasi lewat /uji (lihat ../uji_servo.sh). Hanya saat alat diam; pelatuk selalu dinaikkan dulu,
// kecuali saat pelatuk sendiri yang diuji.
//   'h' horizontal : kolom fisik 2..4, sudut 60..120, atau 0 tanpa sudut = sapu kolom 2,3,4 lalu kembali
//   'v' vertical   : baris 1..7, sudut 0..150, atau 0 tanpa sudut = kembali ke baris kantong berikutnya
//   'p' pelatuk    : sudut 0..180 (wadah & kereta diam)
static const uint32_t UJI_TAHAN_MS = 3000;
static int ujiKe = 0;                  // 0..KOLOM-1 = urutan sapu kolom (2,3,4), KOLOM = selesai setelah sampai

bool disp_uji(char servo, int nomor, float sudut, bool adaSudut) {
  if (langkah != DIAM) return false;
  ujiKe = KOLOM;
  if (servo == 'h') {
    int idx = -1;                              // kolom fisik (2..4) -> urutan di KOLOM_DEG
    for (int i = 0; i < KOLOM; i++) if (KOLOM_FISIK[i] == nomor) idx = i;
    if (adaSudut) { if (sudut < 60 || sudut > 120) return false; sh.target = sudut; }   // batas agar tuas tidak mentok
    else if (idx >= 0) sh.target = sudutKolom(idx);
    else if (nomor == 0) { ujiKe = 0; sh.target = sudutKolom(0); }
    else return false;                         // kolom 1 / di luar jangkauan
    sp.target = PELATUK_NAIK;
  } else if (servo == 'v') {
    if (adaSudut) { if (sudut < 0 || sudut > 150) return false; sv.target = sudut; }
    else if (nomor >= 1 && nomor <= BARIS) sv.target = sudutBaris((nomor - 1) * KOLOM);
    else if (nomor == 0) sv.target = used < TOTAL_OBAT ? sudutBaris(used) : KELUAR_DEG;
    else return false;
    sp.target = PELATUK_NAIK;
  } else if (servo == 'p') {
    if (!adaSudut || sudut < 0 || sudut > 180) return false;
    sp.target = sudut;
  } else return false;
  ke(UJI);
  return true;
}

void disp_posisi(char *buf, size_t n) {
  snprintf(buf, n, "{\"v\":%.1f,\"h\":%.1f,\"p\":%.1f,\"kantong\":%d}\n", sv.pos, sh.pos, sp.pos, used);
}

static void selesai(bool diminum) {
  link_watch(0, 0);
  if (diminum) { taken++; link_bip(1); }
  simpan();
  if (used >= TOTAL_OBAT) { parkirDeg = KELUAR_DEG; ke(PARKIR); }   // habis: angkat wadah ke posisi isi ulang
  else ke(DIAM);
}

void disp_tick(void) {
  switch (langkah) {
    case DIAM: break;
    case TARIK:      if (gerak(sp)) { sv.target = sudutBaris(kantong); ke(VERTIKAL); } break;
    case VERTIKAL:
      if (!gerak(sv)) break;
      if (HANYA_VERTIKAL) { used = kantong + 1; simpan(); ke(TAHAN); }   // langsung ke verifikasi setelah TAHAN
      else { sh.target = sudutKolom(kantong); ke(HORIZONTAL); }
      break;
    case HORIZONTAL: if (gerak(sh)) ke(JEDA); break;
    case JEDA:
      if (millis() - tLangkah >= JEDA_POSISI_MS) {
        used = kantong + 1; simpan();          // dicatat SEBELUM mendorong: mati daya tidak mengulang kantong
        sp.target = PELATUK_TEMBUS; ke(DORONG);
      }
      break;
    case DORONG: if (gerak(sp)) ke(TAHAN); break;
    case TAHAN:  if (millis() - tLangkah >= TAHAN_MS) { sp.target = PELATUK_NAIK; ke(KEMBALI); } break;
    case KEMBALI:
      if (gerak(sp)) {
        do watchId = esp_random(); while (!watchId);
        link_watch(watchId, kantong); link_bip(2);
        tCamAda = millis(); ke(VERIFIKASI);
      }
      break;
    case VERIFIKASI: {
      if (link_cam_ok()) tCamAda = millis();
      uint8_t r = link_watch_status(watchId);
      if (r == WATCH_TERSIMPAN) selesai(true);
      else if (r == WATCH_TIMEOUT) { link_msg("Obat belum diminum"); selesai(false); }
      else if (r == WATCH_GAGAL) { link_msg("Verifikasi gagal (kamera/cloud)"); selesai(false); }
      else if (millis() - tCamAda > CAM_HILANG_MS) { link_msg("Tidak terverifikasi: kamera offline"); selesai(false); }
      else if (millis() - tLangkah > TUNGGU_VERIFIKASI_MS) { link_msg("Verifikasi terlalu lama"); selesai(false); }
      break;
    }
    case UJI:                                  // pelatuk sampai dulu, baru wadah & kereta
      if (!gerak(sp)) { tLangkah = millis(); break; }
      if (!gerak(sv) | !gerak(sh)) { tLangkah = millis(); break; }   // | : keduanya tetap digerakkan
      if (ujiKe >= KOLOM) ke(DIAM);
      else if (millis() - tLangkah >= UJI_TAHAN_MS) {
        ujiKe++;
        sh.target = sudutKolom(ujiKe < KOLOM ? ujiKe : (used < TOTAL_OBAT ? used : 0));
        tLangkah = millis();
      }
      break;
    case PARKIR: {                             // pelatuk naik dulu, baru wadah / kereta bergerak
      if (!gerak(sp)) break;
      sv.target = parkirDeg;
      if (gerak(sv) && gerak(sh)) ke(DIAM);
      break;
    }
  }

  // Jadwal TIDAK mengeluarkan kaplet sendiri: link.cpp membunyikan alarm, kaplet keluar setelah pasien
  // merespons (ketuk "Saya siap" / jari di MAX30102) dan lolos cek kesehatan (PPG). Di sini hanya
  // pemberitahuan blister habis saat jadwal tiba.
  static uint32_t tCek = 0;
  if (langkah == DIAM && millis() - tCek > 1000) {
    tCek = millis();
    uint32_t k = kunciJendela();
    if (k && k != doseDone && used >= TOTAL_OBAT) {
      doseDone = k; prefs.putUInt("dosis", doseDone); link_msg("Blister habis"); link_bip(10); audio_play(AU_HABIS);
    }
  }
}

void disp_status(disp_status_t *o) {
  o->mode = mode; o->used = used; o->taken = taken;
  if (langkah == VERIFIKASI) o->state = DS_TUNGGU;
  else if (langkah != DIAM && langkah != PARKIR && langkah != UJI) o->state = DS_KELUAR;
  else o->state = used >= TOTAL_OBAT ? DS_HABIS : DS_SIAP;
  strlcpy(o->next, "--:--", sizeof o->next);
  uint32_t k = kunciJendela();
  o->jadwal = k && k != doseDone && used < TOTAL_OBAT;
  o->sisa_s = 0;
  struct tm t;
  if (jam_lokal(&t)) {
    if (k) {                                   // detik tersisa sampai jendela jadwal ini tutup
      int now = t.tm_hour * 60 + t.tm_min;
      for (int i = 0; i < JUMLAH_JADWAL; i++) {
        int j = JADWAL[i].jam * 60 + JADWAL[i].menit;
        if (now >= j && now < j + JENDELA_MENIT) o->sisa_s = (j + JENDELA_MENIT - now) * 60 - t.tm_sec;
      }
    }
    int now = t.tm_hour * 60 + t.tm_min, best = -1, first = -1;
    for (int i = 0; i < JUMLAH_JADWAL; i++) {
      int j = JADWAL[i].jam * 60 + JADWAL[i].menit;
      if (first < 0 || j < first) first = j;
      if (j > now && (best < 0 || j < best)) best = j;
    }
    if (best < 0) best = first;
    snprintf(o->next, sizeof o->next, "%02d:%02d", best / 60, best % 60);
  }
}

void disp_init(void) {
  // pelatuk dipasang & dinaikkan lebih dulu supaya tidak menyangkut saat sumbu lain bergerak
  if (!HANYA_VERTIKAL) {
    ledcAttach(PIN_PELATUK, 50, 14);
    sp.pos = sp.target = PELATUK_NAIK; tulis(sp);
    delay(500);
  }
  sp.pos = sp.target = PELATUK_NAIK;

  prefs.begin("arta", false);
  used  = constrain(prefs.getInt("idx", 0), 0, TOTAL_OBAT);
  taken = constrain(prefs.getInt("ambil", 0), 0, TOTAL_OBAT);
  mode  = prefs.getChar("mode", 'A') == 'M' ? 'M' : 'A';
  doseDone = prefs.getUInt("dosis", 0);

  // wadah kembali ke baris kantong berikutnya (bila habis: posisi isi ulang)
  ledcAttach(PIN_VERTIKAL, 50, 14);
  sv.pos = sv.target = used < TOTAL_OBAT ? sudutBaris(used) : KELUAR_DEG; tulis(sv);
  sh.pos = sh.target = sudutKolom(used < TOTAL_OBAT ? used : 0);
  if (HANYA_VERTIKAL) return;
  delay(400);
  ledcAttach(PIN_HORIZONTAL, 50, 14);
  tulis(sh);
}
