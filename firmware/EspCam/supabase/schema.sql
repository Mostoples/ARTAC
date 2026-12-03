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
