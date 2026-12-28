# LazyCoder one-agent service: stages 1–6 report

Built from scratch in C++20/Qt 6 (no external ACP server, no third-party agent
framework). Stage 0 (label cleanup + web free-model removal) is in
`STAGE0_BASELINE.md`.

## What changed

### Stage 1 — background service `lazycoderd`
- `src/service/servicestore.*` — SQLite storage (Qt Sql) for tasks, approvals,
  schedules, named agents, project facts, skill suggestions, project check
  commands, logs, Telegram chats and meta.
- `src/service/servicetaskrunner.*` — owns the shared `AgentLoop`; runs one
  queued task at a time, reuses/creates its conversation session, attaches
  `McpManager`, and writes every status change to the store.
- `src/service/servicecore.*` — `QLocalServer` (same OS user only, per-profile
  socket), newline-delimited JSON protocol, task queue, schedule ticker,
  approval sweeper and event broadcast. Running tasks become `paused` on
  restart; nothing risky is retried automatically.
- `src/service/serviceclient.*` — async/sync client used by desktop and CLI.
- `src/service/daemon_main.cpp` — `lazycoderd` executable.
- Desktop: **Service** pill in the title bar (Running / Stopped / Error).
  Click it for **Start service**, **Stop all tasks**, **Stop service**, **Open
  log**. The desktop auto-starts `lazycoderd` beside the app if it is not up.
- Sidebar **Inbox** row with count; the Inbox overlay lists Waiting / Finished
  / All, with **Stop all** and click-to-open the task conversation. Closing the
  desktop no longer stops background tasks; reopening shows them in the Inbox.

### Stage 2 — approvals and Inbox
- One approval queue in the service for every client. First answer wins (SQL
  `WHERE status='pending'`), a second answer is rejected.
- Approvals expire as denied (5 min default, `LAZYCODER_APPROVAL_TTL_MS` for
  tests) and the pending tool is denied.
- Service approvals appear in the existing approval card above the composer
  (same card as local approvals) and in the Inbox. Decisions are routed back
  to the service.
- Terminal: `/inbox`, `/approvals`, `/approve <id>`, `/deny <id>`,
  `/service <prompt>` (queue a background task).

### Stage 3 — checked results
- Each project can set a check command (`project_check_set` /
  `project_check_get`; also a **Check command** field on the automation
  editor). The service runs it itself, never the model, with a 120 s timeout.
- On failure the agent gets at most **3 repair attempts** with the command
  output; then the task ends `failed`.
- Without a check command the task ends `done` with **Finished, not verified**
  (`verified=0`).
- Checked tasks save `verified`, `attempts`, `check_output` and changed-file
  count. Background tasks run with write/command approvals enforced, so the
  agent cannot change tests or files without approval.

### Stage 4 — Telegram
- `src/service/telegram.*` — outgoing long polling only (`getUpdates`), no
  inbound port. Bot token stored via `SecretStore` (`telegramBotToken`).
- One-time pairing code (10 min TTL) generated from the desktop; only paired
  chat ids are accepted. Unpaired chats are ignored except `/pair CODE`.
- Commands: `/run <prompt>` (optional leading project name), `/status`,
  `/stop`, `/projects`, `/help`, `/pair`, plus `/approve` / `/deny`.
- Approval cards with **Approve once / Deny** inline buttons; task result
  summaries sent back to Telegram when the task's delivery is Telegram.
- Desktop **Settings → Remote**: bot token, status, Generate pairing code,
  allowed chats with Revoke, and Send test message.

### Stage 5 — schedules and named agents
- The service owns schedules (`schedules` table; hourly, daily 02:00,
  weekly Mon 09:00, every N minutes, manual). Missed runs after a restart run
  at most once, then re-anchor to now.
- Desktop Automations now read/write/run/toggle/delete through the service when
  it is connected (JSON fallback stays when offline). The editor gained
  **Project**, **Check command**, **Time limit**, and **Send result to**
  (Inbox / Telegram).
- Named agents (`agents` table): name, instructions, model, allowed tools,
  time limit, spending limit. Tasks with `agent_id` get the agent's
  instructions prepended, its model applied, its time limit enforced, and fail
  with a spend-limit error when the session cost exceeds its cap.
  **Settings → Agents → Named agents** creates/deletes them.

### Stage 6 — memory, skills and connectors
- Project facts stored in SQLite with their source; add/edit/delete through
  `fact_*` ops, and facts for the task's project are injected into the task
  prompt as context ("may be stale"). Existing Settings → Memory already shows
  source and supports Edit / Delete / Why.
- After a successful done task that used at least two tools, a skill
  suggestion is drafted (never enabled automatically). **Settings → Skills →
  Suggested skills** shows pending suggestions with Accept (writes the
  SKILL.md under the profile's `skills/`) and Reject.
- Background tasks use the existing `McpManager`, so connectors added in
  Settings → MCP servers (GitHub is in the Discover catalog) are available to
  service tasks too.

## How to try it

```bash
cd /Users/deepakm/Projects/lazycoder
cmake --build build -j8
./build/lazycoder                 # auto-starts ./build/lazycoderd
# or run the service directly:
./build/lazycoderd
```

- Title bar **Service** pill → Start / Stop / Stop all / Open log.
- Sidebar **Inbox** → Waiting / Finished / All; click a row to open the task.
- Terminal: `./build/lazycoder-cli`, then `/service <prompt>`, `/inbox`,
  `/approvals`, `/approve <id>`, `/deny <id>`.
- Settings → **Remote**: paste a @BotFather token, Save, Generate pairing
  code, send `/pair CODE` to the bot, then `/run <prompt>` from Telegram.
- Settings → **Agents → Named agents**, **Skills → Suggested skills**,
  **Automations** editor fields.

## Verification

- Full build (`cmake --build build -j8`) succeeds: desktop app, CLI,
  `lazycoderd` and all tests.
- `test_service` (new, 12 tests) passes — includes real `AgentLoop` + scripted
  HTTP model end-to-end cases:
  - task pauses for a `write_file` approval, first answer wins, second client
    answer rejected, check passes, task ends `done` + `verified`;
  - failing check ends `failed` after 3 repair attempts (4 model calls);
  - task without a check command ends `done` + unverified with the summary;
  - approval first-answer-wins and expiry, missed-schedule-runs-once, facts /
    agents / skill suggestions, Telegram pairing/commands/approval, IPC
    status + events.
- Also passing: `test_cli` (42), `test_composer` (24), `test_sidebar` (21),
  `test_threadview` (21), `test_theme` (13), `test_teampage` (5),
  `test_snowtheme` (5).
- `test_settingsdialog`: 45 pass; the same 3 pre-existing environment failures
  (backgrounds folder / generation draft in the sandboxed test profile).
- Not tested: live Telegram network round-trip (connector logic is unit tested
  with scripted updates), live MCP GitHub connection inside a service task,
  and interactive clicking through the new Inbox / Remote / Named agents UI
  beyond the headless screenshot of the Service pill and Inbox row.

## Not done / follow-ups

- Context panel (right side) still shows Files / Diff / Environment rather
  than Plan / Files / Checks / Memory sections from the placement sketch.
- Assistant reply in a still-running service task is not streamed into the
  desktop chat view live; opening it after finish/reopen shows the saved
  conversation.
- Updating MCP servers/agents mid-run applies to the next task (the daemon
  reads settings at startup).
