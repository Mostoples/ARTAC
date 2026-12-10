/* ============================================================
   ARTA-C — PWA + notifikasi HP (Web Push lewat Supabase)
   Kotak obat (CYD) memanggil Edge Function "notify" di jam jadwal (T0),
   T+15 dan T+30; Supabase mengirim Web Push ke HP yang berlangganan,
   jadi notifikasi tetap masuk walaupun aplikasi sedang ditutup.
   Menyentuh notifikasi membuka layar alarm (suara + getar) di sini.
   ============================================================ */

import { auth } from "./firebase-config.js";
import { SUPABASE_URL } from "./verify.js";
import { toast } from "./ui.js";

// Kunci publik VAPID (pasangan VAPID_PRIVATE_KEY di secret Supabase). Buat: npx web-push generate-vapid-keys
export const VAPID_PUBLIC_KEY = "BP0YZSzPbmmlCPK2-Dze1u5Pprc_QznoUYat4dtWCb-xK93DJDvAZ9xo6HZtl4c1h4JIq0z_IgUEgAQPaC96e50";
const NOTIFY_URL = `${SUPABASE_URL}/functions/v1/notify`;
const ALARM_MAX_MS = 120e3;

const isIOS = /iphone|ipad|ipod/i.test(navigator.userAgent);
const standalone = () => matchMedia("(display-mode: standalone)").matches || navigator.standalone === true;
let reg = null;

/* ---------------- service worker ---------------- */
export async function initPush() {
  if (!("serviceWorker" in navigator)) return;
  try { reg = await navigator.serviceWorker.register("/sw.js"); } catch (e) { console.warn("SW gagal", e); return; }
  navigator.serviceWorker.addEventListener("message", (e) => {
    const d = e.data || {};
    if (d.type === "arta-push") d.urgent ? showAlarm(d) : toast(d.title || "ARTA-C", "info", 5000);
    if (d.type === "arta-open") {
      const ev = new URL(d.url, location.href).searchParams.get("alarm");
      if (ev) showAlarm({ event: ev });
    }
  });
  const ev = new URLSearchParams(location.search).get("alarm");
  if (ev) {
    showAlarm({ event: ev });
    history.replaceState(null, "", location.pathname + location.hash);
  }
}

/** "unsupported" | "no-key" | "ios-install" | "denied" | "on" | "off" */
export async function pushState() {
  if (isIOS && !standalone()) return "ios-install";        // iPhone: notifikasi hanya untuk PWA yang dipasang
  if (!("serviceWorker" in navigator) || !("PushManager" in window) || !("Notification" in window)) return "unsupported";
  if (!VAPID_PUBLIC_KEY) return "no-key";
  if (Notification.permission === "denied") return "denied";
  const r = reg || await navigator.serviceWorker.getRegistration();
  return (await r?.pushManager.getSubscription()) ? "on" : "off";
}

const b64ToBytes = (s) => {
  const p = (s + "=".repeat((4 - (s.length % 4)) % 4)).replace(/-/g, "+").replace(/_/g, "/");
  return Uint8Array.from(atob(p), (c) => c.charCodeAt(0));
};

async function call(method, body, demo = false) {
  if (demo) {                                          // masuk tanpa akun (mode Dokter/Pengawas/Pasien)
    const r = await fetch(NOTIFY_URL, { method, headers: { "content-type": "application/json" }, body: JSON.stringify({ ...body, demo: true }) });
    const j = await r.json().catch(() => ({}));
    if (!r.ok) throw new Error(j.error || `Supabase menjawab ${r.status}`);
    return j;
  }
  const user = auth.currentUser;
  if (!user) throw new Error("Masuk dulu untuk mengaktifkan notifikasi.");
  const r = await fetch(NOTIFY_URL, {
    method,
    headers: { authorization: `Bearer ${await user.getIdToken()}`, "content-type": "application/json" },
    body: JSON.stringify(body),
  });
  const j = await r.json().catch(() => ({}));
  if (!r.ok) throw new Error(j.error || `Supabase menjawab ${r.status}`);
  return j;
}

/** Daftarkan HP ini untuk pasien-pasien yang terlihat oleh akun (pasien: dirinya, PMO/dokter: pasiennya). */
export async function enablePush(pids, demo = null) {
  if (!demo && !pids.length) throw new Error("Belum ada pasien yang terhubung dengan akun ini.");
  if (await Notification.requestPermission() !== "granted") throw new Error("Izin notifikasi ditolak.");
  const r = reg || await navigator.serviceWorker.ready;
  const sub = await r.pushManager.getSubscription()
    || await r.pushManager.subscribe({ userVisibleOnly: true, applicationServerKey: b64ToBytes(VAPID_PUBLIC_KEY) });
  if (demo) return call("POST", { artaId: demo.artaId, role: demo.role, sub: sub.toJSON() }, true);
  for (const pid of pids) await call("POST", { pid, sub: sub.toJSON() });
}

export async function disablePush(demo = false) {
  const r = reg || await navigator.serviceWorker.getRegistration();
  const sub = await r?.pushManager.getSubscription();
  if (!sub) return;
  await call("DELETE", { endpoint: sub.endpoint }, demo).catch(() => {});
  await sub.unsubscribe();
}

/* ---------------- layar alarm (suara + getar sampai disentuh) ---------------- */
const TEKS = {
  alarm:   ["Waktunya minum obat", "Tempelkan jari di sensor kotak obat ARTA-C untuk cek kesehatan, lalu minum obat."],
  alarm15: ["Sudah lewat 15 menit", "Obat belum diminum. Segera ke kotak obat ARTA-C."],
  missed:  ["Dosis terlewat", "Obat belum diminum setelah 30 menit. PMO mohon menghubungi pasien."],
};
let alarmEl = null;

export function showAlarm(d = {}) {
  stopAlarm();
  const [judul, isi] = TEKS[d.event] || [d.title || "ARTA-C", d.body || ""];
  const el = document.createElement("div");
  el.setAttribute("role", "alertdialog");
  el.setAttribute("aria-modal", "true");
  el.style.cssText = "position:fixed;inset:0;z-index:100000;display:flex;flex-direction:column;align-items:center;"
    + "justify-content:center;gap:18px;padding:24px;text-align:center;color:#fff;"
    + "background:radial-gradient(circle at 50% 35%,#e0484f,#7a1020);font-family:'Plus Jakarta Sans',system-ui,sans-serif";
  el.innerHTML = `
    <div style="font-size:64px;line-height:1;animation:artaPulse 1s ease-in-out infinite">⏰</div>
    <h2 style="margin:0;font-size:28px;font-weight:800"></h2>
    <p style="margin:0;max-width:420px;font-size:17px;opacity:.92"></p>
    <p data-hint style="margin:0;font-size:14px;opacity:.8"></p>
    <button type="button" style="margin-top:12px;padding:16px 40px;border:0;border-radius:16px;font:800 18px inherit;
      background:#fff;color:#7a1020;box-shadow:0 8px 24px rgba(0,0,0,.25)">Oke, matikan alarm</button>
    <style>@keyframes artaPulse{50%{transform:scale(1.18)}}</style>`;
  el.querySelector("h2").textContent = judul;
  el.querySelector("p").textContent = isi;
  el.querySelector("button").addEventListener("click", stopAlarm);
  document.body.appendChild(el);

  const ctx = new (window.AudioContext || window.webkitAudioContext)();
  const beep = () => {
    if (ctx.state !== "running") return;
    [0, 0.25, 0.5].forEach((t) => {
      const o = ctx.createOscillator(), g = ctx.createGain();
      o.type = "square"; o.frequency.value = 880;
      g.gain.setValueAtTime(0.25, ctx.currentTime + t);
      g.gain.setValueAtTime(0, ctx.currentTime + t + 0.18);
      o.connect(g).connect(ctx.destination);
      o.start(ctx.currentTime + t); o.stop(ctx.currentTime + t + 0.2);
    });
  };
  const vib = () => navigator.vibrate?.([800, 300, 800, 300, 800]);
  const hint = el.querySelector("[data-hint]");
  // browser menahan suara sampai layar disentuh bila halaman dibuka dari notifikasi
  ctx.resume().catch(() => {}).then(() => { if (ctx.state !== "running") hint.textContent = "Ketuk layar untuk membunyikan alarm"; });
  el.addEventListener("pointerdown", (e) => { if (e.target.closest("button")) return; ctx.resume().then(() => { hint.textContent = ""; beep(); }); });
  beep(); vib();
  const iv = setInterval(() => { beep(); vib(); }, 1500);
  const to = setTimeout(stopAlarm, ALARM_MAX_MS);
  alarmEl = { el, stop: () => { clearInterval(iv); clearTimeout(to); navigator.vibrate?.(0); ctx.close().catch(() => {}); } };
}

export function stopAlarm() {
  if (!alarmEl) return;
  alarmEl.stop(); alarmEl.el.remove(); alarmEl = null;
}
