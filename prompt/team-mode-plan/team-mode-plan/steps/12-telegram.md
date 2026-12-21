# 12 - Telegram
`bridge/telegram_adapter.py` with `python-telegram-bot` (pin the version), long polling.
- Text messages only. `is_direct` = chat type is private.
- user_id = sender id. Send with `split(text, "telegram")`, plain text, no Markdown parsing.
- On start, drop pending old updates so old commands do not run.
- Never log the token or the request URL (it contains the token).
Setup: create a bot with @BotFather; store the token with `python -m bridge.set_token telegram` (write this; input hidden).

**Test (manual):** unpaired account gets no reply; pair; /new; approve with yes; /status; completion report arrives.
