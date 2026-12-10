// Supabase Edge Function: notify
// Web Push (VAPID) ke PWA ARTA-C di HP, tanpa Firebase Cloud Functions/FCM (Firebase tetap paket gratis).
//
// 1. Dari layar CYD (header x-device-token = secret DEVICE_TOKEN):
//      POST {"artaId":"TBC-2026-089","event":"alarm"|"alarm15"|"missed"|"done","hhmm":"07:00"}
//    Penerima menurut dokumen I2ASPO:
//      alarm (T0), alarm15 (T+15) -> HP pasien
//      missed (T+30)              -> HP pasien, PMO, dokter
//      done (terverifikasi)       -> HP PMO
// 3. Dari web tanpa akun: lihat fromDemo.
// 2. Dari web (header Authorization: Bearer <Firebase ID token>):
//      POST   {"pid":"<id dokumen pasien>","sub":PushSubscription}  daftar HP ini
//      DELETE {"endpoint":"..."}                                     berhenti berlangganan
//    Hak akses & peran dibaca dari dokumen Firestore patients/<pid> memakai token pengguna itu sendiri
//    (firestore.rules): doctorId -> dokter, pmoIds -> pmo, userId -> pasien.
//
// Secret:  VAPID_PUBLIC_KEY, VAPID_PRIVATE_KEY   (npx web-push generate-vapid-keys)
//          VAPID_SUBJECT (mis. mailto:tim@arta-c.id), DEVICE_TOKEN (sudah ada, sama dengan verify-dose)
// Deploy:  npx supabase functions deploy notify --no-verify-jwt --project-ref <ref>
import { createClient } from "npm:@supabase/supabase-js@2";
import { createRemoteJWKSet, jwtVerify } from "npm:jose@5";
import webpush from "npm:web-push@3.6.7";

const FIREBASE_PROJECT = Deno.env.get("FIREBASE_PROJECT") ?? "arta-id";
const jwks = createRemoteJWKSet(
  new URL("https://www.googleapis.com/service_accounts/v1/jwk/securetoken@system.gserviceaccount.com"),
);
webpush.setVapidDetails(
  Deno.env.get("VAPID_SUBJECT") ?? "mailto:admin@example.com",
  Deno.env.get("VAPID_PUBLIC_KEY")!,
  Deno.env.get("VAPID_PRIVATE_KEY")!,
);
const sb = createClient(Deno.env.get("SUPABASE_URL")!, Deno.env.get("SUPABASE_SERVICE_ROLE_KEY")!);

const CORS = {
  "access-control-allow-origin": "*",
  "access-control-allow-headers": "authorization, content-type, x-device-token",
  "access-control-allow-methods": "POST, DELETE, OPTIONS",
};
const json = (o: unknown, status = 200) =>
  new Response(JSON.stringify(o), { status, headers: { ...CORS, "content-type": "application/json" } });

type Ev = "alarm" | "alarm15" | "missed" | "done";
const EVENTS: Record<Ev, { roles: string[]; title: string; body: (t: string) => string; urgent: boolean }> = {
  alarm:   { roles: ["pasien"], urgent: true, title: "Waktunya minum obat",
             body: (t) => `Jadwal ${t}. Tempelkan jari di sensor kotak obat untuk cek kesehatan.` },
  alarm15: { roles: ["pasien"], urgent: true, title: "Sudah lewat 15 menit",
             body: () => "Obat belum diminum. Segera ke kotak obat ARTA-C." },
  missed:  { roles: ["pasien", "pmo", "dokter"], urgent: true, title: "Dosis terlewat",
             body: (t) => `Obat jadwal ${t} belum diminum setelah 30 menit. PMO mohon menghubungi pasien.` },
  done:    { roles: ["pmo"], urgent: false, title: "Obat sudah diminum",
             body: (t) => `Pasien minum obat pukul ${t} (terverifikasi kamera).` },
};

async function fromDevice(req: Request) {
  const b = await req.json().catch(() => null);
  const artaId = String(b?.artaId ?? "");
  const ev = EVENTS[b?.event as Ev];
  if (!/^[A-Za-z0-9_-]{3,40}$/.test(artaId) || !ev) return json({ error: "artaId/event tidak valid" }, 400);

  const { data, error } = await sb.from("push_subs").select("id, sub, role").eq("arta_id", artaId).in("role", ev.roles);
  if (error) return json({ error: error.message }, 500);
  const payload = JSON.stringify({
    event: b.event, title: ev.title, body: ev.body(String(b.hhmm ?? "").slice(0, 5)), urgent: ev.urgent, at: Date.now(),
  });
  let sent = 0;
  const gone: number[] = [];
  await Promise.all((data ?? []).map(async (r) => {
    try {
      await webpush.sendNotification(r.sub, payload, { TTL: 1800, urgency: ev.urgent ? "high" : "normal" });
      sent++;
    } catch (e) {
      const code = (e as { statusCode?: number }).statusCode;
      if (code === 404 || code === 410) gone.push(r.id);         // HP sudah berhenti berlangganan
    }
  }));
  if (gone.length) await sb.from("push_subs").delete().in("id", gone);
  return json({ sent, removed: gone.length });
}

// Masuk tanpa akun di web (mode Dokter/Pengawas/Pasien): {"demo":true,"artaId","role","sub"} tanpa token.
// Hanya untuk alat di DEMO_ARTA (bawaan TBC-2026-089). Matikan dengan secret DEMO_PUSH=0.
const DEMO_ARTA = (Deno.env.get("DEMO_ARTA") ?? "TBC-2026-089").split(",").map((s) => s.trim());
async function fromDemo(req: Request, b: Record<string, unknown> | null) {
  if (Deno.env.get("DEMO_PUSH") === "0") return json({ error: "notifikasi tanpa akun dimatikan" }, 403);
  const sub = b?.sub as { endpoint?: string; keys?: { p256dh?: string } } | undefined;
  if (req.method === "DELETE") {
    await sb.from("push_subs").delete().eq("endpoint", String(b?.endpoint ?? "")).eq("uid", "demo");
    return json({ ok: true });
  }
  const artaId = String(b?.artaId ?? ""), role = String(b?.role ?? "");
  if (!DEMO_ARTA.includes(artaId) || !["pasien", "pmo", "dokter"].includes(role)
    || typeof sub?.endpoint !== "string" || !sub?.keys?.p256dh) return json({ error: "data tidak valid" }, 400);
  const { error } = await sb.from("push_subs").upsert(
    { arta_id: artaId, role, uid: "demo", endpoint: sub.endpoint, sub }, { onConflict: "endpoint" },
  );
  if (error) return json({ error: error.message }, 500);
  return json({ ok: true, artaId, role });
}

async function fromWeb(req: Request) {
  const token = (req.headers.get("authorization") ?? "").replace(/^Bearer\s+/i, "");
  let uid = "";
  try {
    const { payload } = await jwtVerify(token, jwks, {
      issuer: `https://securetoken.google.com/${FIREBASE_PROJECT}`, audience: FIREBASE_PROJECT,
    });
    uid = String(payload.sub ?? "");
  } catch {
    return json({ error: "login diperlukan" }, 401);
  }
  const b = await req.json().catch(() => null);

  if (req.method === "DELETE") {
    await sb.from("push_subs").delete().eq("endpoint", String(b?.endpoint ?? "")).eq("uid", uid);
    return json({ ok: true });
  }

  const pid = String(b?.pid ?? "");
  const sub = b?.sub;
  if (!/^[A-Za-z0-9_-]{1,128}$/.test(pid) || typeof sub?.endpoint !== "string" || !sub?.keys?.p256dh) {
    return json({ error: "pid/sub tidak valid" }, 400);
  }
  const fs = await fetch(
    `https://firestore.googleapis.com/v1/projects/${FIREBASE_PROJECT}/databases/(default)/documents/patients/${pid}`,
    { headers: { authorization: `Bearer ${token}` } },
  );
  if (!fs.ok) return json({ error: "tidak punya akses ke pasien ini" }, 403);
  const f = (await fs.json()).fields ?? {};
  const artaId: string = f.artaId?.stringValue || Deno.env.get("DEFAULT_ARTA_ID") || "TBC-2026-089";
  const pmo = (f.pmoIds?.arrayValue?.values ?? []).map((v: { stringValue?: string }) => v.stringValue);
  const role = f.doctorId?.stringValue === uid ? "dokter" : pmo.includes(uid) ? "pmo" : "pasien";

  const { error } = await sb.from("push_subs").upsert(
    { arta_id: artaId, role, uid, endpoint: sub.endpoint, sub },
    { onConflict: "endpoint" },
  );
  if (error) return json({ error: error.message }, 500);
  return json({ ok: true, artaId, role });
}

Deno.serve(async (req) => {
  if (req.method === "OPTIONS") return new Response(null, { headers: CORS });
  if (req.method !== "POST" && req.method !== "DELETE") return json({ error: "POST/DELETE only" }, 405);
  const dev = req.headers.get("x-device-token");
  if (dev !== null) {
    if (dev !== Deno.env.get("DEVICE_TOKEN")) return json({ error: "unauthorized" }, 401);
    return fromDevice(req);
  }
  if (!req.headers.get("authorization")) {
    const b = await req.json().catch(() => null);
    if (b?.demo === true) return fromDemo(req, b);
    return json({ error: "login diperlukan" }, 401);
  }
  return fromWeb(req);
});
