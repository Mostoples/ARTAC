# Firmware ARTA-C: cara perangkat saling terhubung

Wiring lengkap: [WIRING.md](WIRING.md).

```
        Firebase RTDB /arta/<ARTA_PATIENT_ID>/{dispenser,watch,room}
             ^                                     ^
             | WiFi                                | WiFi
   Layar CYD (jadwal, stok, 3 servo)          Smartwatch
             ^
             | ESP-NOW (tanpa kabel data)
             v
   ESP32-CAM (kamera, buzzer, DHT22, MAX30102) --> Supabase (verifikasi + foto)
```

| Folder | Isi |
|---|---|
| `ARTA-C_CYD_UI` | Layar + `dispenser.cpp` (servo, jadwal, kalibrasi) + `link.cpp` (ESP-NOW, Firebase) |
| `EspCam` | Kamera, buzzer, DHT22, MAX30102, verifikasi cloud |
| `Smartwatch` | Jam tangan (tidak berubah) |
| `test` | Tes 1 servo dengan tombol BOOT |
| `esp32c3` | **Tidak dipakai lagi** pada wiring ini (arsip) |

## Konfigurasi bersama

1. Kalau baru clone: salin `arta_config.example.h` jadi `arta_config.h` (berisi kata sandi, tidak masuk git). Edit `arta_config.h` (WiFi, alamat Firebase, ID pasien, jadwal) atau `arta_proto.h` (pesan ESP-NOW).
2. Jalankan:

   ```sh
   cd /mnt/data/1oT/ARTAC/firmware
   ./sync_config.sh
   ```

3. ESP32-CAM: salin `EspCam/secrets.example.h` jadi `EspCam/secrets.h` dan isi kunci Supabase (file ini tidak masuk git).

## Setup cloud verifikasi (sekali saja)

Tanpa langkah ini ESP32-CAM mendapat 404 dan setiap dosis tercatat "terlewat".
Semua perintah tinggal disalin ke terminal laptop (`Ctrl+Alt+T`), berurutan, di jendela terminal yang sama.

**1. Database.** Supabase Dashboard > SQL Editor: tempel isi `EspCam/supabase/schema.sql`, lalu Run.

**2. Masuk folder dan login** (browser terbuka; bila `npx` bertanya mau menginstal, jawab `y`):

```sh
cd /mnt/data/1oT/ARTAC/firmware/EspCam
npx supabase login
```

**3. Deploy fungsi:**

```sh
npx supabase functions deploy verify-dose --project-ref bhiooolzolqbddozzbqx --no-verify-jwt --use-api
```

`--no-verify-jwt` wajib: kamera tidak mengirim JWT, aksesnya diperiksa lewat `DEVICE_TOKEN`.

**4. Kunci Gemini** (buat di https://aistudio.google.com/apikey). Jalankan baris ini **sendirian**, tempel kuncinya, tekan Enter (tidak tampil di layar):

```sh
read -rs "KUNCI?Kunci API Gemini: "
```

(Baris di atas untuk zsh. Di bash: `read -rsp "Kunci API Gemini: " KUNCI`)

**5. Simpan kunci di Supabase** (`DEVICE_TOKEN` diambil otomatis dari `secrets.h`):

```sh
TOKEN=$(sed -n 's/^#define DEVICE_TOKEN *"\([^"]*\)".*/\1/p' secrets.h)
npx supabase secrets set --project-ref bhiooolzolqbddozzbqx GEMINI_API_KEY="$KUNCI" DEVICE_TOKEN="$TOKEN"
```

**6. Cek.** Hasil yang benar `{"error":"POST only"}`; kalau muncul `NOT_FOUND`, ulangi langkah 3.

```sh
curl https://bhiooolzolqbddozzbqx.supabase.co/functions/v1/verify-dose
```

`GEMINI_API_KEY` boleh berisi beberapa kunci dipisah koma; bila satu ditolak atau kena batas, dipakai kunci berikutnya. Model: `gemini-3.5-flash-lite` (ubah di `verify-dose/index.ts`, lalu ulangi langkah 3). Di paket gratis Gemini, foto dapat dipakai Google untuk meningkatkan produknya; untuk pasien sungguhan gunakan paket berbayar.

**7. Foto verifikasi di web.** Web (`public/js/verify.js`, halaman *Alat Terhubung*) membaca `dose_events` dan foto lewat Edge Function `dose-history`. Fungsi ini menerima token login Firebase pengguna web, lalu membaca dokumen pasien di Firestore dengan token itu, jadi hanya dokter, PMO, atau pasien yang bersangkutan yang bisa melihat fotonya. Foto dikirim sebagai tautan sementara (1 jam); bucket tetap private.
```sh
npx supabase functions deploy dose-history --project-ref bhiooolzolqbddozzbqx --no-verify-jwt --use-api
```
Kamera dipilih dari field pasien `camId`, atau dari secret `CAM_MAP` (JSON `{"<ID alat ARTA-C>":"<DEVICE_ID kamera>"}`, bawaan `{"TBC-2026-089":"arta-cam-01"}`). Batas alarm buzzer ESP32-CAM (`SUHU_MIN`, `LEMBAP_MIN` di `EspCam/config.h`) sama dengan `TEMP_LIMITS.min` dan `HUMID_LIMITS.min` di `public/js/logic.js`; ubah keduanya bersamaan.

**8. Notifikasi HP (PWA, Web Push).** Layar CYD memanggil Edge Function `notify` di T0, T+15, T+30 (dan saat obat terverifikasi); Supabase meneruskan Web Push ke HP yang berlangganan, tanpa Firebase Cloud Functions. Langkahnya:

| No | Langkah | Perintah / tempat |
|---|---|---|
| 8.1 | Buat tabel `push_subs` | Jalankan bagian `push_subs` di `EspCam/supabase/schema.sql` di SQL Editor |
| 8.2 | Buat pasangan kunci VAPID | `npx web-push generate-vapid-keys` |
| 8.3 | Simpan kunci di Supabase | `npx supabase secrets set --project-ref bhiooolzolqbddozzbqx VAPID_PUBLIC_KEY="<public>" VAPID_PRIVATE_KEY="<private>" VAPID_SUBJECT="mailto:<email tim>"` |
| 8.4 | Tempel kunci **public** di web | `VAPID_PUBLIC_KEY` di `public/js/push.js`, lalu `firebase deploy --only hosting` |
| 8.5 | Deploy fungsi | `npx supabase functions deploy notify --project-ref bhiooolzolqbddozzbqx --no-verify-jwt --use-api` |
| 8.6 | Isi `ARTA_SUPABASE_URL` dan `ARTA_DEVICE_TOKEN` | `arta_config.h` (token sama dengan `DEVICE_TOKEN`), `./sync_config.sh`, upload CYD |
| 8.7 | Di HP | Buka `/app`, pasang ke layar utama, Profil → **Aktifkan notifikasi** |
| 8.8 | Uji tanpa menunggu jadwal | `curl -X POST https://bhiooolzolqbddozzbqx.supabase.co/functions/v1/notify -H "x-device-token: $TOKEN" -H 'content-type: application/json' -d '{"artaId":"TBC-2026-089","event":"alarm","hhmm":"07:00"}'` |

Batasan: getar hanya di Android; iPhone butuh iOS 16.4+ dan PWA yang sudah dipasang; mode senyap/Jangan Ganggu HP tetap berlaku. Suara alarm penuh berbunyi setelah notifikasi disentuh.

## Board dan library

| Sketch | Board (FQBN) | Library |
|---|---|---|
| `ARTA-C_CYD_UI` | `esp32:esp32:esp32:PartitionScheme=min_spiffs` | lvgl 8.3/8.4, GFX Library for Arduino, ArduinoJson 7 |
| `EspCam` | `esp32:esp32:esp32cam:PartitionScheme=min_spiffs` | DHT sensor library, SparkFun MAX3010x |
| `Smartwatch` | ESP32C6 Dev Module | GFX Library for Arduino |

## Upload layar (CYD)

Pertama kali lewat USB. **Cabut dulu kabel sinyal servo pelatuk (IO1/TX).**

```sh
cd /mnt/data/1oT/ARTAC/firmware/ARTA-C_CYD_UI
./build.sh /dev/ttyUSB0
```

Selanjutnya lewat WiFi (laptop di WiFi `arta-c`, layar menyala):

```sh
cd /mnt/data/1oT/ARTAC/firmware/ARTA-C_CYD_UI
./build.sh arta-layar.local
```

Nama dan kata sandi OTA ada di `arta_config.h` (`ARTA_OTA_HOST`, `ARTA_OTA_PASS`). OTA aktif bila `LINK_MODE 1`. Firmware baru harus tetap menyertakan `ota_tick()`; kalau tidak, upload berikutnya harus lewat USB lagi.

## Upload ESP32-CAM

Pertama kali lewat USB (tanpa papan ESP32-CAM-MB: hubungkan GPIO0 ke GND saat upload, lalu lepas dan reset):

```sh
cd /mnt/data/1oT/ARTAC/firmware/EspCam
./build.sh /dev/ttyUSB0
```

Selanjutnya lewat WiFi:

```sh
cd /mnt/data/1oT/ARTAC/firmware/EspCam
./build.sh arta-cam.local
```

Nama OTA ada di `EspCam/config.h` (`OTA_HOST`), kata sandinya `ARTA_OTA_PASS` di `arta_config.h`. Upload tidak dilayani selama sesi foto atau pemantauan (maksimal 2 menit); ulangi setelah selesai. Firmware baru harus tetap memanggil `otaTick()`.

Bila port bukan `/dev/ttyUSB0`, cek dengan `ls /dev/ttyUSB* /dev/ttyACM*`.

## Cek bila data tidak masuk Firebase

```sh
curl http://arta-layar.local/status
```

`put`/`get` = kode HTTP terakhir (200 benar). `put: 401` berarti aturan RTDB menolak: aturan hanya menerima kolom yang sudah terdaftar, jadi kolom baru harus ditambahkan di aturan Firebase dulu. `cam: 1` = ESP32-CAM tersambung.

## Alur minum obat

1. Mode otomatis: pada jam jadwal, buzzer berbunyi dan CYD mengeluarkan kaplet (vertical -> horizontal -> pelatuk).
2. Tombol "Saya siap": layar wajah, cek PPG 15 detik, lalu dispensing. Satu jendela jadwal hanya bisa keluar sekali.
3. CAM memantau maks 120 detik. Dosis tercatat "diminum" hanya bila Edge Function menilai pasien sedang minum dan foto tersimpan; selain itu "terlewat".

Jadwal diubah di `arta_config.h` (`ARTA_JADWAL`, lalu `./sync_config.sh`); sudut servo di `ARTA-C_CYD_UI/dispenser.cpp`.

## Yang belum ada

- Iklan BLE `SmartMedBox` untuk Smartwatch (dulu tugas ESP32-C3): peringatan kotak tertinggal dan tanda dosis di jam tidak berfungsi.
- Layar verifikasi wajah masih animasi; penilaian terjadi di cloud setelah obat keluar.
- Sensor obat diambil (IR) dan tombol fisik tidak ada di wiring baru.
