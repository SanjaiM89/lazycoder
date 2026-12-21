# 14 - Slack
`bridge/slack_adapter.py` with `slack_bolt` in Socket Mode (pin the version).
Tokens: bot `xoxb-` and app `xapp-` (scope `connections:write`). Bot scopes: `chat:write`, `im:history`. Event: `message.im`. Enable the Messages tab in App Home.
Ignore bot messages and message subtypes. user_id = `<team_id>:<user_id>`.
Slack treats a leading `/` as its own command, so convert a leading `!` to `/` before calling the Router, and say "use !status" in Slack's help text.
Use `split(text, "slack")`.

**Test:** same manual list as Telegram.
