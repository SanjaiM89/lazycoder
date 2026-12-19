# LazyCoder Web

A Claude-style web chat in the LazyCoder **charcoal + violet** theme
(quantum-dark tokens from the desktop app): Next.js front-end +
C++ (Qt 6) backend, PostgreSQL for chats (`lazycoderweb`), Neo4j for
per-user memory, BYO-key endpoints, OpenCode/Antigravity CLI engines,
skills, MCP connectors, and document creation/editing
(PDF · XLSX · DOCX · CSV · Markdown · text · HTML).

```
web/
  frontend/   Next.js (app router): chat shell, artifacts pane, settings page
  backend/    C++ HTTP API: chat proxy (+MCP tool loop), storage, documents
  docker-compose.yml   postgres + neo4j + backend + frontend
  REA_NOTES.md         how claude.ai was (and was not) reverse-engineered
```

## Run it (Docker, recommended)

```bash
cd web && cp .env.example .env   # change the passwords
docker compose up --build        # http://localhost:3000
```

Postgres (`lazycoderweb`) and Neo4j (`neo4j/<password>`) start alongside;
the backend image installs the QPSQL driver.

The free-model engine runs the OpenCode CLI, so the compose file mounts the
host install (`~/.opencode`, override with `OPENCODE_HOME`) into the backend
read-only and keeps the CLI's data in the `opencode-data` volume. If the free
tier asks you to sign in, run once:

```bash
docker compose exec backend /opt/opencode/bin/opencode auth login
```

## Run it (host binaries)

Backend (Qt 6 dev + zlib; for Postgres also the QPSQL driver
(`libqt6sql6-psql` on Debian/Ubuntu), otherwise it falls back to a local
SQLite file and says so in `/api/health`):

```bash
cmake -S web/backend -B build-web-backend -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-web-backend -j
LAZYCODER_WEB_PG="host=localhost port=5432 dbname=lazycoderweb user=lazycoder password=…" \
LAZYCODER_WEB_NEO4J_URL=http://localhost:7474 \
LAZYCODER_WEB_NEO4J_AUTH=neo4j:password \
  ./build-web-backend/lazycoder-web-backend        # :8788
```

Frontend:

```bash
cd web/frontend && npm install && npm run dev      # http://localhost:3000
```

`next.config.mjs` proxies `/api/*` to the backend
(`LAZYCODER_WEB_BACKEND` overrides the URL).

No database handy? The backend still runs (SQLite file
`lazycoderweb.sqlite`, or in-memory), and the UI caches chats in the
browser — but configure Postgres so chats survive restarts.

## Features

- **Chat shell** like claude.ai: sidebar (New chat, Ctrl+K search,
  Projects, Starred/Today/Previous/Older groups, per-chat
  rename/star/export/delete), greeting + suggestions, user bubbles,
  hover Copy/Edit/Retry, collapsible Thinking, MCP activity rows.
- **Model picker = the desktop one** (rail · search · grouped list with
  `current`, `∞`, Ctrl+N · REASONING pane · "Model settings" footer):
  LazyCoder models (Muse Ember 1.1, SubQ Savant 1.4 — via our proxy),
  Custom Endpoint (your key), OpenCode, Antigravity.
- **Free-model rotation:** the OpenCode free tier meters each model
  separately (429 `FreeUsageLimitError` with a retry window). When the
  selected free model is out of quota or retired, the backend retries the
  same prompt on the next free model from the picker list, so the turn
  still answers; if every model is metered, the error includes the retry
  time.
- **Bring your own key**: Settings → Models & keys stores endpoints
  (name, base URL, API key, model) **only in your browser**; keys are
  sent per request as headers and never saved server-side. “Fetch
  models” lists `/models` on your endpoint.
- **Documents & artifacts**: ask for a file and the reply carries an
  `artifact` block that opens in the right-hand pane — preview, edit
  (spreadsheet cells or document sections), version history, download a
  real `.pdf/.xlsx/.docx/.csv/.md/.txt/.html`. Attach a PDF/Excel/Word/
  CSV file and it opens in the editor too, so you can fix values and
  download the edited file. PDFs produced by this backend round-trip
  their text through the embedded ToUnicode CMap.
- **Skills**: add/edit/delete your own SKILL.md-style skills in
  Settings, import a pasted SKILL.md, toggle them from the composer ＋
  menu or `/skill-name` slash command; selected skills enter the
  model context (same model as Claude Code skills).
- **Connectors (MCP)**: a directory modelled on Claude's — **built-in
  tools** implemented in the C++ backend (web search/fetch, workspace
  files, read-only git, read-only Postgres/SQLite, Neo4j memory,
  calculator/datetime; toggle + test each in Settings), one-click
  official MCP servers (Filesystem, Memory, Fetch, Git, Time, Brave
  Search, GitHub, Playwright, DBHub…), vendor remote endpoints
  (Zapier, Atlassian, Sentry, Supabase, Stripe, Notion, Linear, Exa),
  and templates for Claude-hosted OAuth connectors (Google Drive,
  Gmail, Slack, Figma…) where you paste the vendor's own MCP endpoint.
  During endpoint/house chats the backend runs the tool-calling loop
  (max 5 rounds) and streams tool activity into the reply.
- **Memory**: “remember that …”, “my name is …”, “I prefer …” facts are
  saved per account to Neo4j (`User)-[:REMEMBERS]->(Fact)`) — or SQL when
  Neo4j is not configured — and injected into later chats. Manage or
  clear them in Settings → Memory.
- **Accounts**: register/login (salted iterated SHA-256, bearer tokens
  hashed at rest — dev-grade auth, put it behind your own auth for
  production). Guests keep working in a local scope.
- **Data controls**: export all chats (JSON) or delete them, in
  Settings → Data controls.

## Backend API (C++)

| Endpoint | Purpose |
| --- | --- |
| `GET /api/health` | liveness + storage driver/Neo4j status |
| `POST /api/auth/register\|login\|logout`, `GET /api/auth/me` | accounts |
| `GET /api/models` | house models, engines, document kinds |
| `POST /api/endpoint/models` | list models on a BYO endpoint |
| `POST /api/chat` | streamed chat (SSE); persists user+assistant exactly once |
| `GET|POST /api/sessions`, `GET|PATCH|DELETE /api/sessions/:id` | chats (`?project=&search=`) |
| `GET|POST /api/projects`, `DELETE /api/projects/:id` | projects (chats detach on delete) |
| `GET|POST|DELETE /api/skills` | per-user skills |
| `GET|POST|DELETE /api/mcp/servers`, `GET /api/mcp/tools` | MCP configs + tools |
| `GET /api/mcp/builtins`, `POST /api/mcp/builtins/call` | built-in tools list + test call |
| `GET|POST|DELETE /api/artifacts` | saved artifacts |
| `POST /api/files`, `GET /api/files` | upload (base64) → stored + extracted text |
| `GET|POST|DELETE /api/memory` | memory facts (Neo4j/SQL) |
| `POST /api/documents` | JSON spec → real file |
| `POST /api/documents/parse` | uploaded file → editable JSON |

## Docker sandbox (per-user Python tasks)

Each user gets their own workspace folder
(`LAZYCODER_WEB_SANDBOX_ROOT`, default `<workspace>/sandbox/<user>`). Python
code runs in a fresh Docker container (`docker run --rm`) that is created for
one task and removed right after it, so no sandbox container stays around.
Limits: no network, 512 MB memory, 1 CPU, 128 pids, read-only root, only the
user's workspace mounted at `/workspace`. Installed: reportlab, openpyxl,
python-docx, python-pptx, pillow, matplotlib, pandas.

```bash
docker build -t lazycoder-sandbox:latest web/sandbox   # once
```

- OpenAI-compatible endpoints: tool `lazy__sandbox_run` (Connectors group
  "Docker sandbox").
- OpenCode CLI: `python3` / `python` are routed into the sandbox with the
  user's workspace as `/workspace`.

Env: `LAZYCODER_SANDBOX_IMAGE` (default `lazycoder-sandbox:latest`),
`LAZYCODER_SANDBOX_DOCKER`, `LAZYCODER_WEB_SANDBOX_ROOT`.

Env: `LAZYCODER_WEB_PORT`, `LAZYCODER_WEB_PG` (conn string or
`postgres://` URL, db `lazycoderweb`), `LAZYCODER_WEB_SQLITE`,
`LAZYCODER_WEB_NEO4J_URL/_AUTH` (or `_USER/_PASSWORD`),
`LAZYCODER_WEB_BASE_URL/_API_KEY/_ENGINE/_MODEL`, `LAZYCODER_WEB_CLI_PATH`,
`LAZYCODER_WEB_WORKSPACE` (built-in files/git/sqlite tools' confined root,
default `./lazycoder-workspace`).

Per-request BYO headers: `x-lazycoder-base-url`, `x-lazycoder-api-key`,
`x-lazycoder-engine`, `x-lazycoder-model`, `x-lazycoder-session-id`,
`x-lazycoder-user-token`.
