# Architecture

## Process model

~~~
┌──────────────────────────── main process (ESM) ────────────────────────────┐
│ main.js                                                                    │
│  ├─ BrowserWindow (frameless, 1360×860, preload.cjs)                       │
│  ├─ Menu + accelerators + single-instance lock                             │
│  ├─ ipcMain handlers ───────────────────────────────────────────────┐      │
│  └─ services: SettingsService, ConversationStore, WorkspaceService, │      │
│               ChatService (fetch + SSE)                             │      │
└──────────────────────────────────────────────────────────────────────┼──────┘
                                                                       │ IPC
┌──────────────────────────── preload (CJS) ──────────────────────────┼──────┐
│ contextBridge.exposeInMainWorld('qoder', { app, settings, workspace, │      │
│   sessions, chat, window, menu })                                    │      │
│ ipcRenderer.invoke for calls; ipcRenderer.on for stream events       │      │
└──────────────────────────────────────────────────────────────────────┼──────┘
                                                                       │
┌──────────────────────────── renderer (ES modules) ──────────────────┼──────┐
│ app.js  state, routing between chat/file views, keyboard shortcuts   │      │
│ chat.js / markdown.js   message rendering, safe markdown subset      │      │
│ explorer.js             lazy tree + filename search                  │      │
│ settings.js, palette.js, toasts.js, icons.js                         │      │
│ index.html + styles.css (CSS variables, dark/light themes)           │      │
└──────────────────────────────────────────────────────────────────────────────┘
~~~

No renderer module imports Node APIs. All privileged work crosses the typed
channel allow-list in `src/shared/channels.cjs`.

## Modules

| File | Responsibility |
| --- | --- |
| `src/main/main.js` | App lifecycle, window state, menu, IPC registration, chat request lifecycle, abort handling, workspace dialog |
| `src/main/services/settings.js` | Defaults, validation, atomic JSON persistence, optional `safeStorage` encryption |
| `src/main/services/conversations.js` | Session CRUD, title generation, message caps, atomic JSON persistence |
| `src/main/services/workspace.js` | Root resolution, traversal/symlink guards, directory listing, text preview, filename search |
| `src/main/services/chat.js` | OpenAI-compatible `/models` probe and streaming `/chat/completions` client |
| `src/main/services/sse.js` | Incremental SSE parser and delta extraction |
| `src/preload/preload.cjs` | Minimal, frozen bridge (`window.qoder`) |
| `src/renderer/app.js` | UI state machine, session list, send/stream, file view, settings and palette wiring |
| `src/renderer/chat.js` | Message DOM, streaming caret, welcome suggestions |
| `src/renderer/markdown.js` | Escape-first markdown renderer; fenced code shells; http(s)-only links |
| `src/renderer/explorer.js` | Lazy directory loading, filter/search, active file |
| `src/renderer/settings.js` | Settings modal, validation feedback, test connection |
| `src/renderer/palette.js` | Filterable command list with keyboard navigation |
| `src/renderer/icons.js` | Inline SVG icon set |
| `src/renderer/toasts.js` | Transient notifications |
| `src/shared/channels.cjs` | Single source of truth for IPC names |

## Chat request lifecycle

1. Renderer appends a local user message and an empty assistant message, then
   generates a `requestId` and invokes `chat:send` with session id, text and
   optional attached-file context (up to 20,000 characters in the main process).
   Images pasted with Ctrl+V are converted to data URLs in the composer (or read
   from the native clipboard via `app:paste-image` when the paste event does not
   expose them), kept under 5 MB, and forwarded as multimodal `image_url` parts.
2. Main validates the session and message, appends both messages to the store,
   creates an `AbortController` and calls `ChatService.send`.
3. `ChatService` trims history to 40 messages, prepends a system prompt and
   optional file context, POSTs with `stream: true` and parses SSE blocks.
4. Each delta is sent to the originating renderer via `chat:chunk`; the main
   process accumulates the full assistant text.
5. On completion, the assistant message is persisted, `chat:done` is emitted and
   the renderer re-renders the final message and refreshes the session list.
6. On failure or abort, `chat:error` carries the partial text and a code
   (`aborted`, `not_configured`, `http_error`, `error`). Partial output is
   persisted when non-empty.
7. `chat:abort` aborts the controller in the main process; generation stops
   without deleting the partial reply.

## IPC surface

| Namespace | Channels |
| --- | --- |
| settings | `get`, `update`, `test-connection` |
| workspace | `info`, `open`, `close`, `list`, `read`, `search`, `revert-changes`, `git`, `git-init` |
| chat-session | `list`, `create`, `get`, `delete`, `rename` |
| chat | `send`, `abort` (invoke); `chunk`, `done`, `error` (main → renderer) |
| window | `minimize`, `maximize`, `close`, `maximized-state` |
| app | `info`, `open-external`, `open-in-editor`, `paste`, `paste-image` |
| goal | `set`, `update`, `clear` (invoke); `changed` (main → renderer) |
| usage | `summary` (invoke) |
| app | `detected-models` (invoke) |
| menu | `action` (main → renderer) |
| workspace | `changed` (main → renderer) |

All invoke handlers validate their input in the main process. There is no
`ipcRenderer.send` surface exposed to the renderer; events are subscribed by
explicit methods.

## Persistence

All files live in the Electron `userData` directory, overridable with
`LAZYCODER_USER_DATA` (used by the test suite).

| File | Shape | Notes |
| --- | --- | --- |
| `settings.json` | `{ theme, baseUrl, model, temperature, fontSize, sidebarWidth, apiKeyEnc?/apiKeyPlain? }` | Atomic write via temp file + rename; key never leaves main process |
| `conversations.json` | `{ sessions: [{ id, title, createdAt, updatedAt, workspace, messages }] }` | Newest first; 100-session cap; 400-message cap per session |
| `window-state.json` | `{ width, height, x, y, maximized }` | Restored on launch and saved on close |
| Chromium storage | — | Renderer localStorage is not used for app data |

## Security boundaries

- `nodeIntegration: false`, `contextIsolation: true`, `sandbox: true`, no
  `webview`, no remote content. CSP allows only local scripts/styles/images and
  inline styles required by the UI.
- Workspace reads resolve `realpath` and reject paths outside the opened root;
  hidden entries and heavy folders (`.git`, `node_modules`, build outputs, virtual
  environments) are skipped; 1 MB preview limit; NUL-byte binary check.
- The model endpoint URL must be http(s); request bodies are built in the main
  process; API key is attached only to configured endpoint calls.
- External links open through `shell.openExternal` only for http(s) URLs.
- Markdown is escaped before formatting; raw HTML in model output is rendered as
  text. Links are limited to `http(s)` schemes.

## Build and packaging

`scripts/build.mjs` writes a minimal runtime `package.json`, copies `src` and
assets into `build/app`, packs `build/app.asar` with `@electron/asar`, copies the
Electron 33.0.0 runtime to `build/LazyCoder`, installs the asar at
`resources/app.asar`, removes `default_app.asar` and renames the binary to
`lazycoder`. `scripts/package-deb.sh` stages the runtime under
`/opt/lazycoder` with a `/usr/bin` symlink, desktop entry and icon, then
builds the package with `dpkg-deb --root-owner-group`.

## Design constraints

- ESM in main and renderer; the preload is CommonJS because Electron preload
  scripts do not support ESM with context isolation in this configuration.
- The renderer deliberately uses no framework and no bundler: files load
  directly from `file://`, keeping the reconstruction readable and independent
  of the original React bundle graph.
- The SSE parser accepts CRLF and LF, multiple `data:` lines per event, comments
  and a final unterminated block.
- The app is single-instance; a second launch forwards its `--workspace`
  argument to the running window.
