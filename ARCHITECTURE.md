# Architecture

LazyCoder is one Qt Widgets process. The `lazycoder_core` static library holds
every component; `src/main.cpp` is a thin entry point.

## Layers

```
            +-----------------------------------------------+
            |                    UI (Qt Widgets)           |
            |  MainWindow -> HomeView / ThreadView /        |
            |  Sidebar + Dock / ContextPanel / Settings      |
            +-----------------------+-----------------------+
                                    | signals and slots
            +-----------------------v-----------------------+
            |               AgentLoop (per task)            |
            |  turn -> ChatClient -> tool execution -> ...   |
            +----------+------------------------+-----------+
                       |                        |
              +--------v--------+      +--------v---------+
              |   ChatClient    |      |   ToolRegistry   |
              | OpenAI-style or |      | files, search,   |
              | Anthropic SSE   |      | commands, docker |
              +--------+--------+      +--------+---------+
                       |                        |
              +--------v--------+      +--------v---------+
              |  Qt Network     |      | QProcess / QFile |
              +-----------------+      +------------------+

  ConversationStore (JSON, Electron-compatible)  AppSettings (JSON)  SecretStore
```

## Threading

- The UI thread owns the widgets, the store and the `AgentLoop` objects.
- Network I/O is asynchronous through `QNetworkAccessManager`; streaming
  deltas are delivered as signals.
- Tool execution (file I/O, shell commands, Docker) runs on the global thread
  pool through `QtConcurrent::run`, and results are applied back on the UI
  thread by the `QFutureWatcher` in `AgentLoop`. A long `run_command` never
  blocks the window.
- Cancellation is cooperative: a shared `std::atomic_bool` is checked by the
  command loop and by file walks; the HTTP reply is aborted directly.

## Modules

### core/
- `theme` - the measured design tokens (light/dark) and app palette.
- `paths` - user-data locations, shared with the Electron profile.
- `settings` - `settings.json` load/save preserving unknown keys, plus an
  owner-only secrets file.
- `conversationstore` - sessions, messages, tool calls, changes and goals,
  stored in the same `conversations.json` schema as the Electron app.
- `logger` - rotating file log under `<userData>/logs`.

### agent/
- `sse` - incremental Server-Sent Events parser.
- `chatclient` - OpenAI-compatible and Anthropic streaming, tool-call
  assembly, stall watchdog, abort.
- `tools` - JSON-schema tool definitions and confined execution:
  `read_file`, `write_file`, `edit_file`, `list_directory`, `glob_files`,
  `search_files`, `run_command`, `set_goal`, `update_goal`, `docker_list`,
  `docker_action`, `docker_logs`.
- `context` - prompt size estimation and compaction that keeps recent turns
  and preserves links, credentials and paths verbatim.
- `goal` - agent-decided `GOAL:` marker parsing and the streaming gate.
- `agentloop` - one running turn per task, many tasks in parallel. Handles
  rounds, tool batches, retry without a stuck engine session, goal rounds and
  persistence.

### platform/
- `docker` - project-scoped Docker discovery and control.
- `workspace` - git branch/status and confined file access.

### ui/
- `icons` - every icon drawn natively with QPainter paths.
- `widgets` - shared themed controls, spinner, slim scrollbar, toasts.
- `markdown` - Markdown to `QTextDocument` through `QTextCursor` (no HTML).
- `thinkingpanel` - keyed, in-place reconciliation of reasoning and tool steps.
- `threadview` - messages, streaming assistant updates, worked-for footer.
- `composer`, `homeview`, `sidebar`, `titlebar`, `contextpanel`,
  `settingsdialog`, `mainwindow`.

## Visual system

Every colour comes from `core/theme`. The default is `forest-dark`, the theme
`qoder-rebuild/src/renderer/index.html` sets on the root element: `#191b1a`
page, `#222523` container, `#080807` text, `#fdfdfd` on dark, `#b3bab4`
secondary, `#949d96` tertiary, `#363c37` border, `#4d9c61` primary, `#73cd94`
accent, fills `#2d332e` / `#252b26`. `forest-light`, `system`, and the bee,
mint and parchment variants remain available from Settings -> Appearance.

Shell metrics live in `ui/widgets.h` (`metrics::`) and follow
`qoder-rebuild/src/renderer/styles.css`: a 40px title bar, a 40px dock rail
with 8px/4px margins and a 20px radius, a 244px sidebar with a right border, a
plain main area (no card) and a 24px status bar carrying connection, project,
branch, changes, the bell and the context meter.

## Login window

`ui/authwindow` is a port of the welcome window of `qoder-rebuild`:
`index.html` lines 20-63 and `styles.css` lines 440-514. The card, the notice
dialog, the window controls and every string come from those files.

Behaviour matches `app.js` lines 217-224: "Sign in" (`#ob-signin`) and "Can't
sign in? Send feedback" (`#ob-feedback`) both open `#signin-notice`; "Network
settings" (`#ob-network`) opens the model settings; "Connect a model" closes
the notice and opens the model form; "Continue offline" closes it and finishes
onboarding. A click on the scrim or Escape closes the notice.

The rebuild replaced the vendor's browser OAuth with that notice, because the
qoder.com account service is outside this reconstruction, so there is no
browser wait, spinner or copy-link step to port.

`applyProxy()` in `core/settings.cpp` installs the saved proxy as the
application proxy (with a bypass-list factory), so every request follows it.

## Data flow of a turn

1. `MainWindow` validates the model endpoint and calls
   `AgentLoop::start(Request)`.
2. `AgentLoop` appends the user message and a streaming assistant message to
   the store, then asks `ChatClient` to stream the reply.
3. Text/reasoning deltas are forwarded to the active `ThreadView`; tool calls
   are executed on the thread pool and their outputs recorded on the message.
4. The loop repeats with the tool results until the model stops or the tool
   round limit is reached, then finalises the message and starts a goal round
   if an active goal has rounds left.

## Persistence

- `~/.config/LazyCoder/settings.json` - settings (Electron schema compatible).
- `~/.config/LazyCoder/conversations.json` - sessions (Electron schema compatible).
- `~/.config/LazyCoder/secrets.json` - API key, mode 0600.
- `~/.config/LazyCoder/window-state.json` - window geometry.
- `~/.config/LazyCoder/logs/lazycoder.log` - rotating log (2 MB).
