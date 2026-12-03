# Spesifikasi Fitur & Arsitektur Smartwatch: Sistem Pendamping Smart Medicine Box (TBC)

## 1. Konteks & Tujuan Sistem
Dokumen ini berisi rancangan fitur untuk aplikasi pendamping (*companion app*) berbasis **Smartwatch** (Wear OS / WatchOS / Custom RTOS) yang terintegrasi dengan ekosistem **Smart Medicine Box (Kotak Obat Pintar)** dan **Aplikasi Mobile Utama** untuk pasien Tuberkulosis (TBC).

**Tujuan Utama Smartwatch:**
Menutup celah kelemahan pada kotak obat dan ponsel pintar, khususnya:
1. **Kelemahan HP di-silent / tidak terbawa:** Smartwatch menempel langsung di pergelangan tangan pasien dan menggunakan *haptic feedback* (getaran kuat) yang tidak bisa diabaikan.
2. **Kelemahan Kotak Obat Ketinggalan:** Menggunakan sensor kedekatan (*proximity/BLE*) antara jam tangan, HP, dan kotak obat sebelum jadwal minum obat tiba.
3. **Pemantauan Kondisi Klinis Pasien:** Mengambil data biometrik (detak jantung, suhu tubuh, SpO2) untuk dilaporkan ke dasbor Pengawas Minum Obat (PMO) dan Dokter.

---

## 2. Daftar Fitur Utama Smartwatch

### A. Sistem Pengingat & Alarm Haptik (Anti-Silent)
* **Sinkronisasi Jadwal Real-Time:** Mengambil jadwal minum obat dari aplikasi utama / cloud (NTP synced).
* **Tampilan Watchface / Complication:** Menampilkan *countdown* (hitung mundur) menuju jam minum obat berikutnya serta indikator hari pengobatan (misal: `Hari ke-45/180`).
* **Alarm Getar Bertingkat (Haptic Escalation):**
  * **T-0 Menit (Waktunya Minum):** Getaran ritmis lembut + layar menyala menampilkan instruksi *"Waktunya Minum Obat TBC"*.
  * **T+10 Menit (Belum Ada Respons dari Sensor Kotak):** Getaran berubah menjadi pola *urgent* (terus-menerus) yang mengabaikan mode *Do Not Disturb* (DND) pada jam.
  * **T+20 Menit (Eskalasi):** Mengirim sinyal ke server/aplikasi utama untuk memicu notifikasi darurat ke HP Pengawas Minum Obat (PMO).

### B. Deteksi Jarak & Peringatan Kotak Tertinggal (Proximity Alert)
* **BLE Beacon / RSSI Tracking:** Smartwatch memantau kekuatan sinyal Bluetooth (BLE) dari Smart Medicine Box (secara langsung atau melalui jembatan HP).
* **Logika Peringatan Bepergian:**
  * Jika dalam rentang waktu **1 jam sebelum jadwal minum obat**, pasien terdeteksi bergerak menjauh (misal: > 15 meter / koneksi terputus) dari kotak obat, smartwatch langsung bergetar dan menampilkan peringatan: *"Peringatan: Jadwal obat sebentar lagi, kotak obat tertinggal!"*.
* **Tombol "Obat Dibawa Manual":** Jika pasien hanya membawa 1 dosis obat di saku (tanpa membawa kotak besarnya), pasien bisa menekan tombol konfirmasi di jam agar sistem tidak memicu alarm kehilangan, dan mengubah mode verifikasi menjadi konfirmasi manual/foto via HP.

### C. Verifikasi & Pencegahan Dosis Ganda (Anti-Double Dosing)
* **Sinkronisasi Status Sensor Kotak:** Begitu sensor gerak/kamera di kotak obat mendeteksi obat diambil, alarm di smartwatch otomatis berhenti dan layar berubah menjadi ikon centang hijau (*"Obat Sudah Diambil - 07:02 WIB"*).
* **Peringatan Pengulangan Minum Obat:** Jika pasien mencoba membuka kotak obat lagi di luar jadwal (dalam rentang waktu < 12 jam dari dosis terakhir), smartwatch langsung bergetar merah memberikan peringatan: *"BAHAYA: Anda sudah minum obat hari ini pada pukul 07:02"*.

### D. Pemantauan Biometrik & Pelaporan Keluhan Cepat
* **Passive Health Monitoring:** Mengambil data sensor bawaan smartwatch secara berkala untuk dikirim ke Dasbor Pengawas & Dokter:
  * **Detak Jantung (Heart Rate):** Mendeteksi takikardia atau respons stres tubuh.
  * **Suhu Kulit / Tubuh (Skin Temp):** Mendeteksi demam (gejala umum TBC atau efek samping obat).
  * **Saturasi Oksigen ($SpO_2$):** Memantau fungsi pernapasan pasien TBC.
* **Quick Symptom Logger (Pelaporan Keluhan 1-Tap):**
  * Pasien dapat melaporkan efek samping obat langsung dari layar jam menggunakan ikon sederhana tanpa harus membuka HP:
    * `[Mual / Muntah]`
    * `[Pusing / Lemas]`
    * `[Gatal / Ruam Kulit]`
    * `[Sesak Napas]`
    * `[Baik-baik Saja]`
  * Data langsung diteruskan ke Dasbor PMO dan catatan konsultasi dokter.

### E. Komunikasi Darurat & Pengingat Kontrol
* **SOS / Panggil PMO:** Tombol pintas untuk mengirim ping darurat atau melakukan panggilan cepat ke Pengawas Minum Obat jika pasien mengalami efek samping berat.
* **Notifikasi Refill & Jadwal Dokter:** Pengingat H-3 dan H-1 sebelum obat bulanan habis atau jadwal kontrol ke fasilitas kesehatan.

---

## 3. Arsitektur Alur Data (Data Flow untuk Implementasi)

```text
[Smart Medicine Box] <--- (BLE / Wi-Fi) ---> [Cloud / Backend API]
       ^                                            ^
       | (BLE Proximity / RSSI)                     | (HTTPS / MQTT / Push)
       v                                            v
 [Smartwatch App] <---- (Bluetooth / Sync) ---> [Mobile App (Pasien & PMO)]
```

### Struktur Payload JSON (Contoh untuk API / State Management)
Gunakan skema data berikut sebagai acuan pembuatan *state* atau *endpoint* komunikasi antara Smartwatch dan Backend/Mobile App:

```json
{
  "patient_id": "TBC-2026-089",
  "device_type": "smartwatch",
  "timestamp": "2026-11-20T07:05:00+07:00",
  "medication_status": {
    "current_day": 45,
    "total_days": 180,
    "next_schedule": "2026-11-21T07:00:00+07:00",
    "is_taken_today": true,
    "taken_timestamp": "2026-11-20T07:02:15+07:00",
    "verification_method": "box_sensor_and_camera"
  },
  "proximity_alert": {
    "box_in_range": true,
    "rssi_signal": -62,
    "manual_carry_override": false
  },
  "biometrics": {
    "heart_rate_bpm": 84,
    "spo2_percentage": 97,
    "body_temp_celsius": 36.8
  },
  "quick_symptom_report": "none"
}
```

---

## 4. Panduan UI/UX Khusus Smartwatch (Instruksi untuk Claude Code)
Saat membangun antarmuka (*frontend*) untuk smartwatch, terapkan prinsip berikut:
1. **High Contrast & Large Typography:** Pasien TBC memiliki rentang usia yang luas (termasuk lansia). Gunakan latar belakang hitam pekat (`#000000`) untuk menghemat baterai OLED dan teks putih/kuning/hijau terang dengan ukuran minimal `16sp - 20sp`.
2. **Minimalist Navigation:** Hindari *scrolling* yang panjang. Gunakan maksimal 3 layar geser (*swipeable views*):
   * **Layar 1 (Utama):** Jam, Hitung Mundur Obat, Status Hari ke-X, dan Status Koneksi Kotak Obat.
   * **Layar 2 (Keluhan):** Grid 2x2 tombol besar untuk lapor keluhan efek samping obat.
   * **Layar 3 (Biometrik & SOS):** Ringkasan detak jantung, $SpO_2$, dan tombol darurat PMO.
3. **Offline-First Capability:** Jadwal alarm dan log keluhan harus disimpan di *local storage* jam tangan terlebih dahulu (SQLite / SharedPreferences) agar alarm tetap berbunyi meskipun koneksi internet/Bluetooth terputus sementara, dan otomatis melakukan *sync* saat terhubung kembali.