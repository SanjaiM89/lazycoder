# 15 - WhatsApp (only if you have Settings > Agents)
Stop if the user has no API key from WhatsApp > Settings > Agents. Do NOT use Baileys or the Business Cloud API.

These details are from third-party reports; verify each with one real request before coding:
- Base `https://api.whatsapp.com/agent/v1`, header `Authorization: Bearer <key>`
- `GET /updates` long poll (up to 25 s), `POST /messages`
- One poller only (a second gets HTTP 409). About 12 sends and 15 polls per minute.
- Only the creator can message it. Text limit 4096.
First, print one raw update and one send response with the key hidden, and build from what you see.
Also test whether it can message you first after a long silence. If not, the completion report waits for your next message; keep the desktop notification.

Use `split(text, "whatsapp")`, is_direct = True, respect the rate limit, back off on errors.
