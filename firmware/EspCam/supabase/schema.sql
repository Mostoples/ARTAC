-- Jalankan sekali di Supabase Dashboard > SQL Editor.
create table if not exists public.dose_events (
  id         bigint generated always as identity primary key,
  device_id  text not null,
  photo_path text not null,
  created_at timestamptz not null default now()
);
alter table public.dose_events enable row level security;   -- tanpa policy: hanya Edge Function (service role)

insert into storage.buckets (id, name, public)
values ('arta-photos', 'arta-photos', false)
on conflict (id) do nothing;

-- Langganan Web Push (PWA) per HP. Diisi Edge Function notify; tanpa policy = hanya service role.
create table if not exists public.push_subs (
  id         bigint generated always as identity primary key,
  arta_id    text not null,                -- ID alat (RTDB /arta/<arta_id>)
  role       text not null,                -- pasien | pmo | dokter
  uid        text not null,                -- Firebase UID pemilik HP
  endpoint   text not null unique,
  sub        jsonb not null,               -- PushSubscription.toJSON()
  created_at timestamptz not null default now()
);
create index if not exists push_subs_arta on public.push_subs (arta_id);
alter table public.push_subs enable row level security;
