# LazyCode Team Mode: implementation plan

## 1. What exists today
Sidebar item, role editor, model picker and a board showing **sample data**. No agent runs yet, so the engine comes before any chat app.

## 2. What we are building
- You give a whole project from the desktop, CLI, Telegram, Discord, Slack or WhatsApp.
- The **project head** (your Tech lead role) plans it, and you approve the plan.
- Juniors build tickets, each in its own sandbox with a browser and a test environment.
- Seniors review. Every step is recorded, and the head reports from that record.
- On completion you get a report in your linked chats, or a desktop notification.

## 3. Architecture

```
Telegram / Discord / Slack / WhatsApp
              |
     lazy-bridge  (Python: thin adapters + command router)
              |   JSON lines over a local Unix socket
Desktop ----> teamd  (C++ / QtCore, no GUI) <---- CLI
              |-- SQLite (all state)
              |-- agent loop (calls models; API keys stay here)
              |-- sandbox manager --> one container per active ticket
                                      (git worktree, tests, app, browser)
```

## 4. Decisions, and why
| Decision | Reason |
|---|---|
| `teamd` is a separate program | Work and reports continue when the window is closed |
| Code controls the flow, models only fill each step | A small model cannot be trusted to remember a process |
| Agents never chat with each other | They write events; the head reads them |
| Status is formatted by code | No model can invent progress |
| Chat adapters in Python | Maintained libraries handle reconnects for you |
| Agent loop on the host, commands in the sandbox | Secrets never enter the container |

**About Hermes Agent** (MIT, Python): it already has a gateway for these four apps. Use it as a reference for adapter behaviour. Don't put it in the middle: it is a whole agent of its own, with its own model and tools, and your Team Mode already plays that role.

## 5. Chat apps
| App | Connection | Needs a public URL | Notes |
|---|---|---|---|
| Telegram | Long polling | No | Easiest. Build first |
| Discord | Gateway WebSocket | No | Direct messages only |
| Slack | Socket Mode | No | Needs a bot token and an app token |
| WhatsApp | Agents API (Settings > Agents) | No | Build last. See below |

**WhatsApp warning (checked 21 Dec 2026).**
- Meta blocks general-purpose AI assistants on the Business (Cloud) API in India and most markets, so don't use it.
- Unofficial Baileys bridges (which Hermes offers) break WhatsApp's personal terms and risk a ban.
- The official route for a personal agent is **WhatsApp > Settings > Agents**, which gives an API key. Only you can message it, it has no groups, it is not end-to-end encrypted, and it is rolling out to a limited set of countries. If you don't see that menu, skip WhatsApp for now.
- Its API details come from third-party write-ups, not official developer docs, and it is unconfirmed whether it can message you first. Test that before relying on completion reports there.

## 6. Security (not optional)
Anyone who can message your bot can make your computer run code.
- Pair each account with a one-time code shown on the desktop. An unpaired account gets no reply, except to a `/pair` attempt.
- Direct messages only.
- `approve` and `stop` need a "yes". Push, merge to main and deploy are **desktop only**.
- Sandboxes: non-root, no home folder, no container socket, CPU and memory limits, no network unless the project asks.
- Bot tokens go in the system keyring, never in files or logs.

## 7. Your laptop (4GB VRAM, 16GB RAM)
Each sandbox with a browser may use roughly 1 to 2 GB (my estimate). Default to **one sandbox at a time**, at most two, and use API models while sandboxes run.

## 8. Build order
| Step | Builds | You can then |
|---|---|---|
| 01 | Audit of your code | Know what to reuse |
| 02-03 | Database, `teamd` | Create projects |
| 04-06 | Agent loop, planner, execution | **Run a real team** |
| 07 | Board on real data | Watch it work |
| 08-09 | Sandbox, test env, browser | Test safely |
| 10 | Head chat, reports, notification | Ask for status |
| 11-12 | Bridge, Telegram | **Use your phone** |
| 13-15 | Discord, Slack, WhatsApp | More apps |
| 16 | Channels settings screen | Set up without editing files |

Do one step per agent session. Commit after each. Don't start the next until its test passes.

## 9. Where a 35B model will likely struggle
Steps 04, 06 and 08 (the agent loop, the scheduler, the sandbox). Use a stronger model for those, or review its diff with one.
