# 13 - Discord
`bridge/discord_adapter.py` with `discord.py` (pin the version). Direct messages only; ignore bots and itself.
Enable the Message Content intent in the developer portal and in code.
Use `split(text, "discord")`. Plain message commands (the Router parses them; no Discord slash commands).
Disable mentions when sending (`AllowedMentions.none()`).
Note: if a `/status` message is swallowed by Discord's command menu, also accept `!status` in the adapter by replacing a leading `!` with `/`.

**Test:** same manual list as Telegram.
