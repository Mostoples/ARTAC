/* ============================================================
   ARTA-C — verifikasi minum obat (Supabase)
   ESP32-CAM mengirim frame ke Edge Function verify-dose; foto yang
   lolos (wajah + sedang minum) disimpan di Storage private dan
   dicatat di tabel dose_events. Web membacanya lewat Edge Function
   dose-history dengan token login Firebase pengguna, yang memeriksa
   hak akses lewat firestore.rules.
   ============================================================ */

import { auth } from "./firebase-config.js";

export const SUPABASE_URL = "https://bhiooolzolqbddozzbqx.supabase.co";
const HISTORY_URL = `${SUPABASE_URL}/functions/v1/dose-history`;
export const VERIFY_REFRESH_MS = 60e3;

/**
 * Riwayat verifikasi untuk satu pasien Firestore.
 * Hasil: { cam, events: [{ id, at, path, url }] } — terbaru dulu.
 */
export async function fetchDoseEvents(pid, limit = 20, demoArta = null) {
  if (demoArta) {                                     // mode pratinjau: tanpa login, alat prototipe saja
    const r = await fetch(`${HISTORY_URL}?demo=1&arta=${encodeURIComponent(demoArta)}&limit=${limit}`);
    const body = await r.json().catch(() => null);
    if (!r.ok) throw new Error(body?.error || `Supabase menjawab ${r.status}`);
    return body;
  }
  const user = auth.currentUser;
  if (!user) throw new Error("Masuk dengan akun Firebase untuk melihat foto verifikasi.");
  const token = await user.getIdToken();
  const r = await fetch(`${HISTORY_URL}?pid=${encodeURIComponent(pid)}&limit=${limit}`, {
    headers: { authorization: `Bearer ${token}` },
  });
  let body = null;
  try { body = await r.json(); } catch { /* bukan JSON */ }
  if (!r.ok) throw new Error(body?.error || `Supabase menjawab ${r.status}`);
  return body;
}
