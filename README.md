# LazyCoder

An independent, runnable reconstruction of the **Qoder 0.6.2** Linux desktop
workspace client, built from evidence recovered out of the shipped
`Qoder-linux-amd64.deb`. The application is a fresh codebase: it does not ship,
bundle or copy the original executable or its recovered JavaScript.

![LazyCoder chat view](docs/screenshots/03-chat.png)

## What this is

The original package is a 304 MB Electron application containing a 190 MB
`app.asar` (622 script bundles, 6,263 recovered modules), a native Electron
runtime and eleven bundled extensions. The reconstruction keeps the product's
visible shape — frameless window, activity bar, chat sessions, workspace
explorer, file viewer, settings, command palette, status bar — and implements
that surface as small, auditable modules.

It is **not** the original source. No TypeScript, source maps or comments were
shipped, and the recovered bundles contain minified and renamed symbols. See
[docs/RECONSTRUCTION_MAP.md](docs/RECONSTRUCTION_MAP.md) for the evidence trail,
what maps where, the measured welcome-screen parity and the deliberate
differences; [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the process and
module design; and [TEST_REPORT.md](TEST_REPORT.md) for what was actually
exercised.

## Features

| Area | Implemented |
| --- | --- |
| Welcome | Signed-out splash matching the shipped build: illustrated video panel, sign-in button, language pill, footer links; vendor sign-in is replaced by an explicit notice that offers "Connect a model" or "Continue offline" |
| Chat | Streaming chat against any OpenAI-compatible `/chat/completions` endpoint, stop generation, markdown + fenced code rendering with text and tool calls interleaved in the order the agent produced them (incremental DOM updates, no full re-render per tool event), copy buttons; images can be attached with Ctrl+V (repeatedly), drag-and-drop or the file picker; a plain-text paste over 32 KB becomes a `pasted-text.txt` attachment instead of flooding the input (Ctrl+Shift+V always pastes inline), and every attachment is also written to the session attachments directory so file-reading engines get a real path |
| Agent tools | Permission-gated file reads/writes and shell commands, collapsible "Ran N tool" groups with animated expand/collapse and hover states, inline diff previews on file writes, streamed reasoning blocks, change tracking per task, "Edited N files" card with Undo and Review, side-by-side diff pane, per-turn token usage |
| Goals | The agent decides and sets the goal itself - through goal tools where the engine has them, or a leading `GOAL:` line the app captures and hides where it does not - and keeps taking continuation rounds (bounded by a configurable round limit) until it completes the goal, the limit blocks it, or a round makes no progress; pause, resume, edit, clear from the goal bar; an interrupted goal resumes once after a restart; finished turns show "Worked for …" instead of a live timer |
| Background terminals | Shell commands an engine leaves running (a dev server it moved to the background) and the app terminal are listed above the composer after the response, with the command, a Details jump to the tool card, and dismiss/stop |
| Updates | Checks the update manifest on the app host at startup and every 6 hours, shows the version jump and scrollable release notes in a popup, downloads the installer for this platform/arch (deb, AppImage, tar.gz, rpm; Windows 7/10/11; macOS arm64/x64), verifies its SHA-256 and installs it; critical updates (or ones ignored for a week / below the supported floor) are forced, install automatically and restart the app |
| Usage | Dashboard over this app's sessions plus locally installed agents (Claude Code, OpenCode, Antigravity): time ranges, cost/token metric, provider totals, hourly chart, token types, per-model breakdown |
| Agent engines | Built-in local engine for any OpenAI-compatible endpoint, the Claude Agent SDK engine (Claude Code runtime, sandbox and permission mapping, explore/review subagents), an OpenCode engine that drives the installed `opencode` CLI, and an Antigravity engine that drives the installed `agy` CLI. Both CLIs can run as ACP agents (`opencode acp`, `agy acp`) so the turn is hosted here, and OpenCode is hosted that way once an OpenCode API key is stored — without a key the installed CLI keeps its own loop so its free usage still applies: permission requests follow the Access permissions, their file and terminal calls run through the workspace, change tracker and project sandbox, and every tool they may call — including the goal tools — is executed by this app through an MCP bridge. The older JSON-output adapters remain as a fallback for CLIs without `acp`. |
| Project menu | Machine name, open the project in a detected editor, saved project scripts that run in the integrated terminal, one-click git init |
| Home / tasks | "What can Qoder help you build in <project>?" home with suggestion cards, chats grouped under their project (collapsible, with a new-chat button per project), pinned list, per-task status, working-change indicator |
| Terminal | Integrated terminal panel with a real shell in the workspace, capped output |
| Context compaction | The transcript is summarised before it outgrows the window: once the last turn's usage (or a character estimate) crosses 75% of 200,000 tokens, older turns are replaced by a model-written summary and a card shows the compaction result in the thread. `/compact`, the context popover and the same card cover the manual case. |
| Live preview | Chromium preview docked on the right (`<webview>`, sandboxed, no Node or preload) with an address bar, back/forward/reload, and open-in-browser. The guest process exists only while the panel is open: test commands run by the agent open it, and finishing the test tears the browser down again. Address defaults to `http://localhost:3000` and the last address is remembered. |
| Automations | Create, edit, run and delete reusable prompts |
| Sessions | Create, open, delete, auto-title, persistent history (200 chats / 1000 messages, trimmed in whole turns) |
| Workspace | Folder picker, lazy file tree, filename search, file viewer with line numbers, "Ask about this file" context attachment |
| Token accounting | Per-turn usage pill with duration and tok/s, composer stats line (output speed, total tokens, cache-hit share, session total; click for a full input/cache/output breakdown), session token meter, provider/model aggregation in the usage dashboard; usage is captured from OpenAI-compatible responses and the Claude/Antigravity CLI results |
| Settings | Base URL, model, API key, temperature, font size, theme; live endpoint test against `/models`; agent engine (local, Claude, OpenCode, Antigravity), Claude key/model, OpenCode key and model, Antigravity model, tool-round and goal-round limits, sandbox, subagent and ACP host switches; named secrets (passwords, tokens, links) kept encrypted and injected into agent processes as environment variables, never into the conversation |
| Project sandbox | Agent processes and shell tools run under bubblewrap when available: the chat's workspace is writable, other known project roots are masked, `/tmp` is private to the tool. The terminal panel stays an unsandboxed user shell. |
| Security | Renderer has no Node access; `contextIsolation` on; typed IPC allow-list; workspace path traversal guards; API key encrypted with Electron `safeStorage` when available |
| Desktop | Frameless window, in-window File/Edit/View/Help menus with back/forward navigation, window controls, window-state persistence, single-instance lock, light/dark themes |
| UX | Command palette (Ctrl+K), slash commands in the composer (including `/compact`), keyboard shortcuts, environment panel, session token meter, context-window rail with a compress action, usage dashboard, toasts, resizable sidebar, status bar |

## Quick start

Requirements: Linux x64, Node.js 20+ and npm. A graphical session is required
(Electron); the test suite uses `DISPLAY`.

~~~bash
npm install
npm start -- --workspace=/path/to/a/project
~~~

Then open **Settings** (gear icon or Ctrl+,) and set:

- **Base URL** — e.g. `https://api.openai.com/v1`, or any compatible gateway
- **Model** — e.g. `gpt-4o-mini`
- **API key** — stored on this machine (see [Security](#security))

Use **Test connection** to verify the endpoint before saving. The assistant
only talks to the endpoint you configure; this project has no vendor backend,
login, telemetry or marketplace.

## Commands

| Command | Purpose |
| --- | --- |
| `npm start` | Run from source |
| `npm test` | 90 unit tests (SSE, settings, sessions, workspace, markdown, chat, ACP host, MCP bridge, live preview, compaction) |
| `npm run check` | Syntax, DOM-id, asset and script-target checks |
| `npm run test:e2e` | 21 end-to-end checks in a real Electron window with a mock SSE model |
| `npm run build` | Package `build/LazyCoder/` (Electron runtime + `app.asar`) |
| `npm run test:packaged` | Launch the packaged build and verify it renders |
| `npm run package:deb` | Produce `dist/lazycoder_0.6.2_amd64.deb` |
| `npm run test:deb` | Launch the payload extracted from the built `.deb` |

The E2E suite starts a local OpenAI-compatible server, configures the app
through its UI, streams a reply, opens files, attaches context, switches theme,
restarts the app and checks persistence. Screenshots are written to
`docs/screenshots/`.

## Project layout

~~~
lazycoder/
├── src/
│   ├── main/                 Electron main process
│   │   ├── main.js           window, menu, IPC wiring, chat orchestration
│   │   └── services/         settings, conversations, workspace, chat, SSE parser
│   ├── preload/preload.cjs   contextBridge API (window.qoder)
│   ├── renderer/             index.html, styles.css and ES modules
│   └── shared/channels.cjs   IPC channel constants
├── assets/
│   ├── icon.png              application icon (from the original package)
│   └── ui/                   brand artwork referenced by the renderer
├── scripts/                  build.mjs, package-deb.sh
├── tests/
│   ├── unit/                 node:test suites
│   ├── e2e/                  Playwright Electron suite + mock model server
│   └── fixtures/workspace/   deterministic workspace fixture
├── build/                    generated runtime (not committed)
├── dist/                     generated .deb (not committed)
├── docs/                     architecture, screenshots, evidence
├── README.md
└── TEST_REPORT.md
~~~

## Security

- The renderer runs with `contextIsolation: true`, `nodeIntegration: false` and
  a restrictive CSP. It can only call the methods exposed by
  `src/preload/preload.cjs`.
- Workspace paths are resolved, `realpath`-checked and constrained to the opened
  folder; previews are capped at 1 MB and binary files are rejected.
- API keys are encrypted with Electron `safeStorage` when the platform provides
  a secret store. On Linux without a keyring, Electron may report encryption as
  unavailable; in that case the key is stored as plain JSON in the app's user
  data directory. The UI states which case applies, and the key is only sent to
  the configured endpoint as a bearer token.
- Conversations are stored as plain JSON in the user data directory. Do not put
  secrets in chat messages.
- No telemetry and no network calls except the configured model endpoint and
  explicit "open external" actions.

Data locations (Electron user data):

- Linux: `~/.config/LazyCoder/` (or `LAZYCODER_USER_DATA` if set)
- `settings.json`, `conversations.json`, `window-state.json`

## Scope and non-goals

Out of scope, and intentionally not faked: the vendor cloud agent, account and
license flow, extension host, marketplace, remote indexing, MCP tooling, and the
native `qoder` helper. The reconstruction is a local workspace chat client, not
a drop-in replacement for the vendor service. See the fidelity matrix in
[docs/RECONSTRUCTION_MAP.md](docs/RECONSTRUCTION_MAP.md).

## Provenance

- Original artifact: `Qoder-linux-amd64.deb`, 318,451,792 bytes,
  SHA-256 `29fb6bebafd9a0688ef8867e49184a8cd5118844e02dbd1020824310e61d6812`
  (kept untouched outside this folder).
- No original application code is included. Only product artwork is copied
  from the original package: the icon and the brand images under `assets/ui/`
  (logo, welcome video and poster, onboarding wallpaper, empty-state
  illustration); their provenance is listed in
  [docs/RECONSTRUCTION_MAP.md](docs/RECONSTRUCTION_MAP.md).
- `Qoder` is a trademark of its owner. This project is independent and not
  affiliated with or endorsed by Qoder.

## License

MIT — see [LICENSE](LICENSE).
