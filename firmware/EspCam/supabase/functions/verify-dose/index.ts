// Supabase Edge Function: verify-dose
// Terima 1 frame JPEG dari ESP32-CAM -> model vision menilai "ada wajah & sedang minum obat".
// Bila positif: simpan foto ke Storage (bucket private) + catat ke tabel dose_events.
//
// Secret yang dibutuhkan (supabase secrets set ...):
//   GEMINI_API_KEY      kunci API Gemini (https://aistudio.google.com/apikey); boleh beberapa, dipisah koma
//   DEVICE_TOKEN        token acak, sama dengan DEVICE_TOKEN di EspCam/config.h
// (SUPABASE_URL & SUPABASE_SERVICE_ROLE_KEY disediakan otomatis)
import { createClient } from "npm:@supabase/supabase-js@2";
import { encodeBase64 } from "jsr:@std/encoding@1/base64";

const MODEL = "gemini-3.5-flash-lite";
const BUCKET = "arta-photos";
const PROMPT =
  `Ini frame dari kamera kecil di kotak obat lansia. Nilai gambar dan jawab HANYA JSON satu baris:
{"face":true/false,"drinking":true/false,"reason":"singkat"}
- face: true jika wajah manusia terlihat jelas.
- drinking: true HANYA jika wajah terlihat DAN orang itu tampak memasukkan obat/pil ke mulut atau minum (gelas/botol di mulut, tangan memegang pil dekat mulut). Wajah saja = false.`;

const json = (o: unknown, status = 200) =>
  new Response(JSON.stringify(o), { status, headers: { "content-type": "application/json" } });

Deno.serve(async (req) => {
  if (req.method !== "POST") return json({ error: "POST only" }, 405);
  if (req.headers.get("x-device-token") !== Deno.env.get("DEVICE_TOKEN")) return json({ error: "unauthorized" }, 401);

  const device = req.headers.get("x-device-id") ?? "unknown";
  const jpeg = new Uint8Array(await req.arrayBuffer());
  if (jpeg.length < 1000 || jpeg.length > 1_000_000) return json({ error: "bad image size" }, 400);

  const keys = (Deno.env.get("GEMINI_API_KEY") ?? "").split(",").map((k) => k.trim()).filter(Boolean);
  if (!keys.length) return json({ error: "GEMINI_API_KEY kosong" }, 500);

  const body = JSON.stringify({
      model: MODEL,
      store: false,                                   // jangan simpan foto di riwayat interaksi
      input: [
        { type: "text", text: PROMPT },
        { type: "image", mime_type: "image/jpeg", data: encodeBase64(jpeg) },
      ],
      generation_config: { thinking_level: "minimal" },
      response_format: {
        type: "text",
        mime_type: "application/json",
        schema: {
          type: "object",
          properties: { face: { type: "boolean" }, drinking: { type: "boolean" }, reason: { type: "string" } },
          required: ["face", "drinking", "reason"],
        },
      },
  });

  // kunci ditolak / kena batas -> coba kunci berikutnya
  let r!: Response;
  for (const key of keys) {
    r = await fetch("https://generativelanguage.googleapis.com/v1beta/interactions", {
      method: "POST",
      headers: { "x-goog-api-key": key, "Api-Revision": "2026-05-20", "content-type": "application/json" },
      body,
    });
    if (![400, 401, 403, 429].includes(r.status)) break;
  }
  if (!r.ok) return json({ error: "vision failed", status: r.status, detail: await r.text() }, 502);

  // jawaban ada di langkah "model_output" -> content[] bertipe text
  type Step = { type: string; content?: { type: string; text?: string }[] };
  const reply: { steps?: Step[] } = await r.json();
  const text = (reply.steps ?? [])
    .filter((s) => s.type === "model_output")
    .flatMap((s) => s.content ?? [])
    .map((c) => (c.type === "text" ? c.text ?? "" : ""))
    .join("");
  if (!text) return json({ error: "vision empty" }, 502);
  let v = { face: false, drinking: false, reason: "" };
  try { v = { ...v, ...JSON.parse(text.slice(text.indexOf("{"), text.lastIndexOf("}") + 1)) }; } catch { /* anggap negatif */ }

  const out: Record<string, unknown> = { face: !!v.face, drinking: !!(v.face && v.drinking), reason: v.reason, saved: false };
  if (out.drinking) {
    const sb = createClient(Deno.env.get("SUPABASE_URL")!, Deno.env.get("SUPABASE_SERVICE_ROLE_KEY")!);
    const now = new Date();
    const wib = new Date(now.getTime() + 7 * 3600_000).toISOString(); // YYYY-MM-DDTHH:MM:SS
    const path = `${device}/${wib.slice(0, 10)}/${wib.slice(11, 19).replaceAll(":", "")}.jpg`;
    const up = await sb.storage.from(BUCKET).upload(path, jpeg, { contentType: "image/jpeg", upsert: true });
    if (up.error) { out.error = up.error.message; }
    else {
      out.saved = true; out.path = path;
      const ins = await sb.from("dose_events").insert({ device_id: device, photo_path: path });
      if (ins.error) out.db_error = ins.error.message;
    }
  }
  return json(out);
});
