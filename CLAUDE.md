# Aturan proyek ARTAC

## Deploy web (Firebase Hosting)
- Versi web **otomatis berganti tiap deploy**: hook `hosting.predeploy` di `firebase.json`
  menjalankan `node tools/gen-version.js`, yang menulis ulang `public/version.json`.
  Jangan edit `version.json` manual dan jangan hapus hook itu.
- `public/js/autoupdate.js` membaca `/version.json` tiap 60 dtk; bila berubah, halaman
  yang sedang terbuka reload sendiri. Skrip ini harus ada di setiap halaman HTML baru di `public/`.
- Deploy web selalu lewat `firebase deploy` (atau `--only hosting`) agar hook jalan.
  Jangan upload `public/` dengan cara lain (mis. tanpa predeploy), karena versi tidak berganti.
- Jangan ubah header `/version.json` (`no-store`) dan JS/CSS (`no-cache`) di `firebase.json`.
- Sebelum menjalankan deploy, tanyakan dulu ke user.
