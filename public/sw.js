/* ARTA-C service worker: Web Push dari Supabase Edge Function "notify".
   Tidak menyimpan cache halaman (dasbor selalu memuat versi terbaru, lihat autoupdate.js). */
const POLA_ALARM = [800, 300, 800, 300, 800, 300, 1500];

self.addEventListener("install", () => self.skipWaiting());
self.addEventListener("activate", (e) => e.waitUntil(self.clients.claim()));
// Pengendali fetch kosong: syarat "bisa dipasang" di sebagian browser lama. Semua permintaan tetap ke jaringan.
self.addEventListener("fetch", () => {});

self.addEventListener("push", (e) => {
  let d = {};
  try { d = e.data ? e.data.json() : {}; } catch { d = { title: "ARTA-C", body: e.data?.text() || "" }; }
  const url = d.urgent ? `/app?alarm=${encodeURIComponent(d.event || "alarm")}` : "/app";
  e.waitUntil((async () => {
    await self.registration.showNotification(d.title || "ARTA-C", {
      body: d.body || "",
      icon: "/img/icon-192.png",
      badge: "/img/icon-192.png",
      tag: "arta-" + (d.event || "info"),
      renotify: true,
      requireInteraction: !!d.urgent,           // tetap di layar sampai disentuh
      vibrate: d.urgent ? POLA_ALARM : [200],
      data: { url, event: d.event },
    });
    // halaman yang sedang terbuka langsung menampilkan layar alarm
    const list = await self.clients.matchAll({ type: "window", includeUncontrolled: true });
    for (const c of list) c.postMessage({ type: "arta-push", ...d });
  })());
});

self.addEventListener("notificationclick", (e) => {
  e.notification.close();
  const url = e.notification.data?.url || "/app";
  e.waitUntil((async () => {
    const list = await self.clients.matchAll({ type: "window", includeUncontrolled: true });
    for (const c of list) {
      if (new URL(c.url).pathname.startsWith("/app")) {
        await c.focus();
        c.postMessage({ type: "arta-open", url });
        return;
      }
    }
    await self.clients.openWindow(url);
  })());
});
