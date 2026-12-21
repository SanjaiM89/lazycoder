# 11 - Bridge
Create `bridge/` (Python). Copy `ref/bridge_core.py` and its test unchanged.

Add to teamd these methods:
- `pair.start` -> 6-digit code from a secure random source; store SHA-256; expires in 10 minutes. Desktop/CLI only.
- `pair.claim{platform,user_id,chat_id,code}` -> {ok}. One use. Each wrong guess lowers attempts_left on every open code; at 0 delete it.
- `auth.check{platform,user_id}` -> {ok,current_project}
- `project.select`, `head.chat`, `pair.list`, `pair.remove`
- `outbox.claim{platform}`, `outbox.ack{id}`, `outbox.fail{id}` (retry after 30s, 2m, 10m, 1h; then give up)

Add:
- `api.py`: socket client with `call(method, params)`, reconnects.
- `adapter.py`: base class: `start()`, `send(chat_id, text)`.
- `main.py`: starts adapters that have a token in the keyring (`keyring` library); runs the outbox loop (every 3 s); calls Router in a worker thread so slow replies don't block; one message at a time per user.
- A fake adapter reading stdin, for testing.
Errors sent to chat say "Something went wrong", never a stack trace.

**Test:** unit tests pass; with the fake adapter and real teamd: pair, /new, /status.
