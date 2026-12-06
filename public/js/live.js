/* ============================================================
   ARTA-C — live device bridge (Firebase Realtime Database)
   The hardware writes to RTDB, not Firestore:
     /arta/<artaId>/dispenser  <- Layar CYD   (mode, stok, status, jadwal)
     /arta/<artaId>/room       <- ESP32-CAM   (suhu & kelembapan ruang, via Layar)
     /arta/<artaId>/watch      <- Smartwatch  (vital, baterai, langkah, EDA, kesepian terakhir)
     /arta/<artaId>/lonely/<ts><- Smartwatch  (riwayat kuesioner kesepian UCLA-3)
   Rules: database.rules.json (read-only for the web).
   ============================================================ */

import { app } from "./firebase-config.js";
import {
  getDatabase, ref, onValue, query, limitToLast,
} from "https://www.gstatic.com/firebasejs/10.12.2/firebase-database.js";

const RTDB_URL = "https://arta-id-default-rtdb.asia-southeast1.firebasedatabase.app";
const rtdb = getDatabase(app, RTDB_URL);

/** Device ID used by the firmware when a patient record does not name one. */
export const DEFAULT_ARTA_ID = "TBC-2026-089";

export const DISP_STATE = ["Siap", "Mengeluarkan obat", "Menunggu diambil", "Stok habis"];
export const STRESS_LABEL = ["Tenang", "Sedang", "Tinggi"];
export const LONELY_CUTOFF = 6;          // UCLA-3: skor >= 6 dari 9 = kesepian
export const UCLA3_ITEMS = [
  "Seberapa sering merasa kurang teman?",
  "Seberapa sering merasa tersisih?",
  "Seberapa sering merasa terasing dari orang lain?",
];
export const UCLA3_ANS = ["", "Hampir tidak pernah", "Kadang-kadang", "Sering"];

/* Freshness windows: each device pushes far more often than this. */
const FRESH = { watch: 90e3, room: 60e3, dispenser: 30e3 };

/**
 * Subscribes to one device set. cb receives
 *   { watch, room, dispenser, lonely: [...newest first], seen: {watch, room, dispenser} }
 * where seen.* is the local time (ms) the node last changed while the page was open,
 * or the device's own timestamp when it reports one.
 */
export function watchLive(artaId, cb) {
  if (!artaId) { cb(null); return () => {}; }
  const base = `arta/${artaId}`;
  const s = { watch: null, room: null, dispenser: null, lonely: [], seen: {}, error: null };
  let lastSeq = null;
  const emit = () => cb({ ...s, seen: { ...s.seen } });
  const fail = (e) => { s.error = e?.message || String(e); emit(); };

  const offs = [
    onValue(ref(rtdb, `${base}/watch`), (snap) => {
      s.watch = snap.val();
      if (s.watch?.ts) s.seen.watch = s.watch.ts * 1000;
      emit();
    }, fail),
    onValue(ref(rtdb, `${base}/room`), (snap) => {
      s.room = snap.val();
      if (s.room?.ts) s.seen.room = s.room.ts * 1000;
      emit();
    }, fail),
    onValue(ref(rtdb, `${base}/dispenser`), (snap) => {
      s.dispenser = snap.val();
      // the display sends no clock, only a sequence number that grows on every push
      if (lastSeq !== null && s.dispenser?.seq !== lastSeq) s.seen.dispenser = Date.now();
      lastSeq = s.dispenser?.seq ?? null;
      emit();
    }, fail),
    onValue(query(ref(rtdb, `${base}/lonely`), limitToLast(52)), (snap) => {
      const rows = [];
      snap.forEach((c) => { rows.push(c.val()); });
      s.lonely = rows.filter((r) => r && r.ts).sort((a, b) => b.ts - a.ts);
      emit();
    }, fail),
  ];
  return () => offs.forEach((off) => off());
}

/** true when a node changed within its freshness window. */
export function isFresh(live, node) {
  const t = live?.seen?.[node];
  return !!t && Date.now() - t < FRESH[node];
}

/**
 * Overlays live hardware readings on the Firestore device record so the
 * existing dashboard cards show real values. Returns a synthetic device
 * when the patient has hardware but no Firestore device document.
 */
export function mergeLive(device, live) {
  if (!live || (!live.dispenser && !live.room && !live.watch)) return device;
  const d = { ...(device || { id: null, name: "ARTA-C", targetTempC: 26, dosePerDay: 1, lidOpenCount: 0 }) };
  const disp = live.dispenser, room = live.room, w = live.watch;
  if (disp && Number.isFinite(disp.total)) {
    d.pillsCapacity = disp.total;
    d.pillsLeft = Math.max(0, disp.total - (disp.used || 0));
    d.alarmOn = disp.state === 2;
  }
  if (room && Number.isFinite(room.suhu)) { d.tempC = room.suhu; d.humidity = Math.round(room.lembap ?? d.humidity ?? 0); }
  if (d.battery == null) d.battery = "–";          // the box does not report its battery yet
  const seen = Math.max(live.seen.dispenser || 0, live.seen.room || 0);
  if (seen) d.lastSeen = seen;
  d.online = isFresh(live, "dispenser") || isFresh(live, "room");
  d.live = true;
  return d;
}
