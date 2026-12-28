create table public.request_attempts (
  key text primary key,
  attempts int not null,
  window_start timestamptz not null default now()
);
alter table public.request_attempts enable row level security;
revoke all on public.request_attempts from anon, authenticated;
grant all on public.request_attempts to service_role;

create function public.take_request_attempt(_key text, _limit int, _window_seconds int)
returns boolean
language sql
set search_path = ''
as $$
  insert into public.request_attempts as a (key, attempts) values (_key, 1)
  on conflict (key) do update set
    attempts = case when a.window_start < now() - make_interval(secs => _window_seconds) then 1 else a.attempts + 1 end,
    window_start = case when a.window_start < now() - make_interval(secs => _window_seconds) then now() else a.window_start end
  returning a.attempts <= _limit;
$$;
revoke execute on function public.take_request_attempt(text, int, int) from public, anon, authenticated;
grant execute on function public.take_request_attempt(text, int, int) to service_role;

create function public.return_request_attempt(_key text)
returns void
language sql
set search_path = ''
as $$
  update public.request_attempts set attempts = greatest(attempts - 1, 0) where key = _key;
$$;
revoke execute on function public.return_request_attempt(text) from public, anon, authenticated;
grant execute on function public.return_request_attempt(text) to service_role;