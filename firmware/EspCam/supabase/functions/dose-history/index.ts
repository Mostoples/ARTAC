// Supabase Edge Function: dose-history
// Dibaca oleh web ARTA-C (halaman "Alat Terhubung"): daftar verifikasi minum obat dari ESP32-CAM
// beserta tautan foto sementara (bucket arta-photos tetap private).
//
// Akses: header  Authorization: Bearer <Firebase ID token>  dari pengguna web yang login.
//   1. Token diverifikasi terhadap kunci publik Firebase Auth (project FIREBASE_PROJECT).
//   2. Dokumen Firestore patients/<pid> dibaca MEMAKAI token pengguna itu sendiri, jadi aturan
//      firestore.rules (dokter / PMO / pasien yang bersangkutan) menentukan boleh tidaknya.
//   3. ID kamera diambil dari field pasien "camId", atau dari CAM_MAP[artaId].
//
// Mode pratinjau web (tanpa login): GET ?arta=<ID alat>&demo=1 -> foto kamera alat prototipe di CAM_MAP.
//   Siapa pun yang membuka pratinjau dapat melihat foto ini. Matikan dengan secret DEMO_PHOTOS=0.
//
// Deploy:  npx supabase functions deploy dose-history --no-verify-jwt --project-ref <ref>
// Secret opsional:  CAM_MAP  JSON {"<artaId>":"<DEVICE_ID kamera>"}  (bawaan di bawah)
import { createClient } from "npm:@supabase/supabase-js@2";
import { createRemoteJWKSet, jwtVerify } from "npm:jose@5";

const FIREBASE_PROJECT = Deno.env.get("FIREBASE_PROJECT") ?? "arta-id";
const BUCKET = "arta-photos";
const URL_TTL = 3600;                                         // detik masa berlaku tautan foto
const CAM_MAP: Record<string, string> = JSON.parse(Deno.env.get("CAM_MAP") ?? '{"TBC-2026-089":"arta-cam-01"}');

const jwks = createRemoteJWKSet(
  new URL("https://www.googleapis.com/service_accounts/v1/jwk/securetoken@system.gserviceaccount.com"),
);

const CORS = {
  "access-control-allow-origin": "*",
  "access-control-allow-headers": "authorization, content-type",
  "access-control-allow-methods": "GET, OPTIONS",
};
const json = (o: unknown, status = 200) =>
  new Response(JSON.stringify(o), { status, headers: { ...CORS, "content-type": "application/json" } });

Deno.serve(async (req) => {
  if (req.method === "OPTIONS") return new Response(null, { headers: CORS });
  if (req.method !== "GET") return json({ error: "GET only" }, 405);

  const q = new URL(req.url).searchParams;
  const limit = Math.min(Math.max(Number(q.get("limit")) || 20, 1), 100);
  const token = (req.headers.get("authorization") ?? "").replace(/^Bearer\s+/i, "");
  if (!token && q.get("demo") === "1") {
    if (Deno.env.get("DEMO_PHOTOS") === "0") return json({ error: "foto pratinjau dimatikan" }, 403);
    const cam = CAM_MAP[q.get("arta") ?? ""] ?? "";             // hanya alat yang terdaftar di CAM_MAP
    if (!cam) return json({ cam: null, events: [] });
    return events(cam, limit);
  }
  if (!token) return json({ error: "login diperlukan" }, 401);
  try {
    await jwtVerify(token, jwks, {
      issuer: `https://securetoken.google.com/${FIREBASE_PROJECT}`,
      audience: FIREBASE_PROJECT,
    });
  } catch {
    return json({ error: "token tidak sah" }, 401);
  }

  const pid = q.get("pid") ?? "";
  if (!/^[A-Za-z0-9_-]{1,128}$/.test(pid)) return json({ error: "pid tidak valid" }, 400);

  // Firestore memeriksa hak akses pengguna atas pasien ini
  const fs = await fetch(
    `https://firestore.googleapis.com/v1/projects/${FIREBASE_PROJECT}/databases/(default)/documents/patients/${pid}`,
    { headers: { authorization: `Bearer ${token}` } },
  );
  if (fs.status === 403 || fs.status === 404) return json({ error: "tidak punya akses ke pasien ini" }, 403);
  if (!fs.ok) return json({ error: "gagal membaca data pasien", status: fs.status }, 502);
  const f = (await fs.json()).fields ?? {};
  const artaId: string = f.artaId?.stringValue ?? "";
  const cam: string = f.camId?.stringValue || CAM_MAP[artaId] || "";
  if (!cam) return json({ cam: null, events: [] });
  return events(cam, limit);
});

async function events(cam: string, limit: number) {
  const sb = createClient(Deno.env.get("SUPABASE_URL")!, Deno.env.get("SUPABASE_SERVICE_ROLE_KEY")!);
  const { data, error } = await sb.from("dose_events")
    .select("id, device_id, photo_path, created_at")
    .eq("device_id", cam)
    .order("created_at", { ascending: false })
    .limit(limit);
  if (error) return json({ error: error.message }, 500);

  const rows = data ?? [];
  const urls = new Map<string, string>();
  if (rows.length) {
    const { data: signed } = await sb.storage.from(BUCKET).createSignedUrls(rows.map((r) => r.photo_path), URL_TTL);
    for (const s of signed ?? []) if (s.path && s.signedUrl) urls.set(s.path, s.signedUrl);
  }
  return json({
    cam,
    events: rows.map((r) => ({ id: r.id, at: r.created_at, path: r.photo_path, url: urls.get(r.photo_path) ?? null })),
  });
}
