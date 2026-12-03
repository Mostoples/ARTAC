// Lihat dispenser.h. Wiring (lihat ../WIRING.md):
//   servo vertical   (penurun wadah, baris)  -> IO27 (CN1)
//   servo horizontal (tuas kereta, kolom)    -> IO22 (CN1)
//   servo pelatuk    (dorong kaplet)         -> IO1 / TX (P1/P5)
// IO1 = TX UART0, jadi sketch ini TIDAK BOLEH memakai Serial.
#include "dispenser.h"
#include <Arduino.h>
#include <Preferences.h>
#include <time.h>
#include "arta_proto.h"

// ================= pin =================
#define PIN_VERTIKAL    27
#define PIN_HORIZONTAL  22
#define PIN_PELATUK     1

// ================= KALIBRASI (WAJIB diuji di alat) =================
static const float BARIS1_DEG     = 17.2f;     // servo vertical di baris 1
static const float DEG_PER_BARIS  = 19.6f;     // baris 7 = 134,8 derajat
static const float KELUAR_DEG     = 0.0f;      // posisi masuk/keluar wadah (isi ulang)
static const float KOLOM_DEG[KOLOM] = {71.4f, 82.0f, 91.5f, 101.0f};   // dikoreksi di alat; desain: 71,4 / 83,9 / 96,1 / 108,6
static const float PELATUK_NAIK   = 0.0f;
static const float PELATUK_TEMBUS = 180.0f;
static const int   SERVO_MIN_US   = 500;       // MG90S: 500 us = 0 derajat, 2400 us = 180
static const int   SERVO_MAX_US   = 2400;
static const uint32_t MS_PER_DERAJAT = 15;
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
struct Sumbu { uint8_t pin; float pos, target; };
static Sumbu sv = {PIN_VERTIKAL, 0, 0}, sh = {PIN_HORIZONTAL, 0, 0}, sp = {PIN_PELATUK, 0, 0};

static void tulis(Sumbu &s) {
  float us = SERVO_MIN_US + constrain(s.pos, 0.0f, 180.0f) / 180.0f * (SERVO_MAX_US - SERVO_MIN_US);
  ledcWrite(s.pin, (uint32_t)(us * 16384.0f / 20000.0f));      // 50 Hz, 14 bit
}

// Gerak 1 derajat per MS_PER_DERAJAT; true bila sudah sampai.
static bool gerak(Sumbu &s) {
  static uint32_t t = 0;
  if (s.pos == s.target) return true;
  if (millis() - t < MS_PER_DERAJAT) return false;
  t = millis();
  float d = s.target - s.pos;
  s.pos += constrain(d, -1.0f, 1.0f);
  tulis(s);
  return s.pos == s.target;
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

static float sudutBaris(int p) { return BARIS1_DEG + (p / KOLOM) * DEG_PER_BARIS; }
static float sudutKolom(int p) { return KOLOM_DEG[p % KOLOM]; }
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
  if (used >= TOTAL_OBAT)  { link_msg("Blister habis"); link_bip(10); return false; }
  uint32_t k = kunciJendela();
  if (k && k == doseDone)  { link_msg("Dosis jadwal ini sudah keluar"); return false; }
  if (k) { doseDone = k; prefs.putUInt("dosis", doseDone); }
  kantong = used;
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
    mulai();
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

// Uji kalibrasi: kereta berhenti di kolom 1..4 lalu kembali. Pelatuk tetap naik, vertical diam.
static const uint32_t UJI_TAHAN_MS = 3000;
static int ujiKe = 0;                  // 0..3 = kolom 1..4, 4 = kembali ke kolom semula

bool disp_uji(int kolom, float sudut) {
  if (langkah != DIAM) return false;
  bool satu = kolom >= 1 && kolom <= KOLOM;   // satu kolom: pindah ke sana lalu diam
  bool bebas = sudut >= 60 && sudut <= 120;    // sudut langsung, dibatasi agar tuas tidak mentok
  ujiKe = satu || bebas ? KOLOM : 0;
  sp.target = PELATUK_NAIK; sh.target = bebas ? sudut : sudutKolom(satu ? kolom - 1 : 0);
  ke(UJI);
  return true;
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
    case VERTIKAL:   if (gerak(sv)) { sh.target = sudutKolom(kantong); ke(HORIZONTAL); } break;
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
    case UJI:
      if (!gerak(sp) || !gerak(sh)) { tLangkah = millis(); break; }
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

  // jadwal otomatis
  static uint32_t tCek = 0;
  if (mode == 'A' && langkah == DIAM && millis() - tCek > 1000) {
    tCek = millis();
    uint32_t k = kunciJendela();
    if (k && k != doseDone) {
      if (used < TOTAL_OBAT) { link_bip(5); mulai(); }
      else { doseDone = k; prefs.putUInt("dosis", doseDone); link_msg("Blister habis"); link_bip(10); }
    }
  }
}

void disp_status(disp_status_t *o) {
  o->mode = mode; o->used = used; o->taken = taken;
  if (langkah == VERIFIKASI) o->state = DS_TUNGGU;
  else if (langkah != DIAM && langkah != PARKIR && langkah != UJI) o->state = DS_KELUAR;
  else o->state = used >= TOTAL_OBAT ? DS_HABIS : DS_SIAP;
  strlcpy(o->next, "--:--", sizeof o->next);
  struct tm t;
  if (jam_lokal(&t)) {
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
  ledcAttach(PIN_PELATUK, 50, 14);
  sp.pos = sp.target = PELATUK_NAIK; tulis(sp);
  delay(500);

  prefs.begin("arta", false);
  used  = constrain(prefs.getInt("idx", 0), 0, TOTAL_OBAT);
  taken = constrain(prefs.getInt("ambil", 0), 0, TOTAL_OBAT);
  mode  = prefs.getChar("mode", 'A') == 'M' ? 'M' : 'A';
  doseDone = prefs.getUInt("dosis", 0);

  // wadah kembali ke baris kantong berikutnya (bila habis: posisi isi ulang)
  ledcAttach(PIN_VERTIKAL, 50, 14);
  sv.pos = sv.target = used < TOTAL_OBAT ? sudutBaris(used) : KELUAR_DEG; tulis(sv);
  delay(400);
  ledcAttach(PIN_HORIZONTAL, 50, 14);
  sh.pos = sh.target = sudutKolom(used < TOTAL_OBAT ? used : 0); tulis(sh);
}
