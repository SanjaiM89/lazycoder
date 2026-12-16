# Feature parity

Status of every feature of the Electron LazyCoder build in the native rewrite.
`Done` means implemented and covered by the build or a test, `Partial` means a
real but reduced implementation, `Not yet` means it is not in this build.

## Shell and navigation

| Feature | Status | Notes |
| --- | --- | --- |
| Login card | Done | Ported from `qoder-rebuild` (`src/renderer/index.html` 20-52, `styles.css` 440-506): 690x446 card on `bg-container`, no border, 12px radius, 36/24/24/40 padding, 38px mark, 20/32 title, 13/20 lede, 28px `#4d9c61` pill with a 28px language pill, 12px space-between link row, 352px art column with a 336x414 poster frame, two 28x28 window controls |
| Sign-in notice | Done | "Sign in" and "Can't sign in? Send feedback" both open `#signin-notice`: 480px dialog on `bg-container`, 1px border, 12px radius, 24/24/20 padding, 16/24 title, two 13/20 paragraphs, "Connect a model" primary and "Continue offline" quiet buttons at 30px. Scrim `#0f11104d`, click outside or Escape closes |
| Login actions | Done | "Connect a model" opens the model form (the rebuild opens Settings -> Models); "Continue offline" marks the profile onboarded and enters the shell; "Network settings" opens the model form too, as `#ob-network` does |
| Login language | Done | English only, like the rebuild's `#ob-lang` select (one option) |
| Network settings dialog | Done | Proxy fields live in Settings -> Models extras (system/manual/none, URL, bypass, credentials) applied to Qt Network; the standalone auth-window prompt was dead code and is removed. The login card does not open it, the rebuild has no such link there |
| Dark design tokens | Done | `forest-dark` is the default, as `data-theme` in `index.html`: `#191b1a` page, `#222523` container, `#b3bab4` secondary, `#949d96` tertiary, `#363c37` border, `#4d9c61` primary, `#73cd94` accent, fills `#2d332e` / `#252b26` |
| Window chrome | Done | 40px bar with back/forward arrows, File/Edit/View/Help (28px, 13px, 10px padding), a drag area and three 28x28 controls with 2px gaps and a 4px inset |
| Workbench layout | Done | 40px dock rail (8px/4px margins, radius 20), 244px sidebar on `bg-subtle` with a right border, a plain `bg-layout` main area and a 24px status bar |
| Sign-in gate before the workbench | Done | The app opens on the welcome window until a model endpoint is connected once (`signedIn` in settings). Vendor account login is not reproduced |
| Frameless window, custom titlebar, window controls | Done | Native drag via `startSystemMove`, OS resize edges |
| App dock (tasks / project / automations / palette / avatar) | Done | Natively painted |
| Sidebar: workspaces, pinned and recent tasks | Done | `index.html` order with the Workspaces head + switch in the shared scroll area above every view, Pinned (capped at 6), then Recent tasks grouped by project (current project first, collapse chevrons, hover + for a new chat, All expands the 9-row limit to 100); sections use the uppercase letter-spaced captions; task rows show a pulsing live dot and hover menu; files changed by the agent get a primary dot in the tree |
| Sidebar collapse / resize | Done | Animated collapse and drag-to-resize, width persisted |
| Task context menu (pin, archive, delete) | Done | |
| Status bar (connection, project, branch, changes, context) | Done | Painted widget |
| Command palette (Ctrl+K) | Done | Commands with the `palette.js` groups and shortcuts, plus recent tasks and Go to file |
| Quick open (Ctrl+P) | Done | `app.js` "Go to file" modal: workspace file list, filter, Enter or click opens the file |
| Boot/loading screen | Done | Animated splash, fades out |
| Animations | Done | Global reduced-motion gate (`settings.animations`, `.no-motion` parity): home fade-up stagger (.55–.64s with delays), boot breathe/sweep, panel-in .24s (context/preview), popover-in .15s, palette-in .19s, modal-in .22s (settings), terminal-in .2s, toast spring .22s/.18s, animated sidebar collapse, tool expansion; the task-live pulse and thinking/sidebar animations freeze when off |
| Notifications bell | Done | Structured notices (24 cap): unread bell dot, popover with kind dots, title/detail/relative time and count pill, Clear all. Only `notify()` events (model failures, files changed) land here; plain toasts stay out, and only the first notice also toasts (2.4s, titled) |
| Task menu (rename, pin, archive, delete, copy, export) | Done | |
| Goal editing | Done | Edit objective from the goal bar |
| In-app project switcher | Done | Recent projects in `projects.json` |
| Diff viewer with revert | Done | Click a change in the Environment panel; diffs render as the Electron table (old/new line numbers, sign column, changed rows only, +/− stats, truncated note); the diff tab is the Electron table (old/new line numbers, sign, code rows only, +/− stats, truncated note) |
| Menus (File / Edit / View / Help) | Done | |
| Toasts | Done | 340px cards with a 3px kind accent, icon disc, optional title, wrapped body and close button; spring entrance, timed dismissal |
| Background-process bar | Done | Chips above the composer for shells left running by the agent (moved-to-background notices or live /proc matches inside the workspace) and the terminal session; terminate via the process-tree port (SIGTERM, SIGKILL after 1.2s), dismiss, click scrolls to the tool card |
| Shadows, selection, scrollbars | Done | Theme shadow colours (`--shadow-sm/md/lg` per theme) under popovers and the palette card; `::selection` uses the theme selection colour app-wide; 10px scrollbars with 4px inset thumbs |
| Project & profile menus | Done | Project menu (host + reveal, Open in editor with detected editors, project scripts add/run, branch row, Initialize Git, Close project) and the profile popover (Settings/Usage/Model/Permissions/About) from both the dock avatar and the sidebar profile row |
| Toasts | Done | 340px cards, 3px kind accent, icon disc, optional title, wrapped body, close button, spring entrance; errors from turns toast as "Model error" |
| Background-process bar | Done | Chips above the composer for agent shells left running (moved-to-background notices + PID) and the terminal session: pulse dot, kind pill, terminate/dismiss, click scrolls to the tool card; liveness resolved against /proc inside the workspace, SIGTERM→SIGKILL tree stop |
| Shadows, scrollbars, selection | Done | `--shadow-sm/md/lg` colours per theme (fake layered shadow on popovers/palette), 10px scrollbars with 4px inset thumbs, `::selection` uses the theme selection colour |

## Home and tasks

| Feature | Status | Notes |
| --- | --- | --- |
| Welcome screen: hero title, composer, suggestions, project/model row | Done | Wallpaper art is masked and drawn at 16% like the original |
| Task header (project, files, attach, goal, pin, Docker, preview, right panel) | Done | Live preview opens the native viewer panel; web pages still go to the system browser |
| Thread rendering: user bubbles, assistant markdown | Done | Ordered parts (text/reasoning/retry/tool) rendered interleaved like thread.js; user copy action, error card, continue button, changes card and per-turn usage pill with popover |
| Markdown alerts, task-list boxes and remote images | Done | GitHub alerts with tinted title/body, ☐/☑ task items, remote images load async into the document, plus reference links, autolinks, escapes, setext headings and balanced-paren link destinations |
| Agent engine: Claude Code | Done | Runs the installed `claude` CLI in stream-json print mode with `--resume` session ids. The three access switches map to `--disallowedTools`; text, thinking, tool calls and cost stream into the task. A write tool records a before/after change |
| Agent engine: OpenCode | Done | Runs `opencode run --format json` with `--session` and `--auto`; text, reasoning, tool calls, diffs, exit codes and token usage are normalized |
| Agent engine: Antigravity | Done | Runs `agy --print ... --output-format stream-json` with `--conversation`; text, tool calls and token usage are normalized |
| Hosted ACP engines (OpenCode API key) | Done | Native ACP client with session/load replay suppression, app-side fs/terminal/permission handlers, sandbox + change tracking, and legacy CLI fallback; Claude runs via the installed CLI in stream-json mode |
| Streaming text and reasoning | Yes | Deltas routed per request id |
| Thinking panel with keyed tool steps | Done | Steps update in place - no rebuild on new events. Reasoning is collapsed under a "Thought" head and tool calls share one "Ran N tools" head, as in `thread.js` |
| Tool card bodies: diff, terminal output, file output | Done | Expand animated with `QPropertyAnimation` |
| "Working for X" / "Worked for X" | Done | `workedMs` is stored on the message |
| Retry / continue after a failed turn | Done | Store is truncated to the last user message |
| Queue messages while a turn runs | Done | Sent automatically when the turn ends |
| Parallel tasks in different projects | Done | `AgentLoop` keeps one turn per task |
| Goal bar and goal rounds | Done | Pause/resume and clear; rounds run to `maxRounds` |
| Context compaction | Done | Persistent note like main.js: model summary (temp 0.2, 1200 tok) when a key is set, verbatim `importantFacts` (40/4000 caps), auto-compact at 150k estimated tokens before a turn, manual `/compact`, collapsible summary card in the thread |
| Attachments | Done | Text files inlined; images sent as vision content (OpenAI `image_url`, Anthropic image blocks) |
| Slash commands | Done | All 15 `composer.js` commands: `/model`, `/agent`, `/ask`, `/compact`, `/clear`, `/new`, `/goal`, `/pin`, `/rename`, `/files`, `/terminal`, `/settings`, `/theme`, `/usage`, `/help`. The menu filters as you type |
| Composer access chip | Done | Shield with Read / Read & write / Full access, a popover with the three permission switches and "All settings…"; changes save to `settings.json` |
| Composer model picker | Done | Provider rail (All/Endpoint/Claude/OpenCode/Antigravity), search, grouped models with current badge + Ctrl+1-9, reasoning side panel (endpoint only), detected CLI models and endpoint /models fetch on open, Model settings footer |
| Paste and drop | Done | A clipboard image becomes an image attachment, a plain-text paste of 32 KiB or more becomes `pasted-text.txt`, and dropped files attach like the file dialog |
| Context rail | Done | Vertical rail at the right edge (16px wide, min(46%, 320px) tall) with danger fill at ≥90% of 200k; popover shows the window breakdown with Compress |

## Right panel

| Feature | Status | Notes |
| --- | --- | --- |
| Environment view (workspace, git, changes, recent files) | Done | |
| Docker view: project containers and volumes | Done | Filtered by compose working dir, mounts and labels only |
| Docker actions: start/stop/restart/remove | Done | Runs off the UI thread |
| Docker logs | Done | |
| File editor | Done | 46px gutter, Electron `highlightSource` syntax colours (keywords/strings/numbers/comments/functions/tags, Python/shell + HTML/XML/SVG modes), tab strip with dirty dots, middle-click/× close and discard confirmation, Ctrl+S, saved edits recorded as changes, clean tabs reload on external writes preserving cursor/scroll |
| File preview | Done | Markdown, text/code, images and local HTML render natively; http(s) pages open in the system browser (no WebEngine by design) |
| Split editor | Done | Electron `split()` semantics: file tab ↔ its working-diff tab (before = saved, after = current buffer) |

## Agent and engines

| Feature | Status | Notes |
| --- | --- | --- |
| Local OpenAI-compatible engine | Done | Streaming, tool calls, abort, stall watchdog, fetch retries with backoff, usage capture, reasoning_effort, non-SSE JSON fallback, context-overflow retry, truncated-tool refusal, doom-loop protection |
| Anthropic Messages engine | Done | Native protocol implementation, not the Node SDK |
| opencode / antigravity ACP host mode | Done | Native ACP client (acpagent.cpp): JSON-RPC over stdio, fs/terminal/permission handlers executed app-side with sandbox + change tracking, session/load replay suppression, model config option, legacy fallback on acp_unavailable. Claude runs via the installed CLI in stream-json mode |
| MCP tool bridge for ACP engines | Done | Loopback TCP bridge + `--mcp-bridge` stdio client exposing the app's tools (incl. goal/preview) to hosted agents with per-session tokens |
| Subagents (Claude) | Done | The explore/reviewer definitions from `main.js` are passed as `--agents` JSON to the Claude CLI when the `subagents` setting is on (default); omission matches the Electron `=== false` check |
| MCP client (stdio) | Done | Tools of configured MCP servers are offered to the agent and called over JSON-RPC; integration test with a mock server |
| Skills | Not yet | No skill discovery in the shipped build either |
| Tool loop | Done | Up to `maxToolRounds` model calls per turn |
| Tools: read/write/edit/list/glob/search/run_command | Done | Electron contract (list_files/read_file/search_files/write_file/run_command with Electron formats and limits) confined via canonical paths; native edit_file/glob_files/docker_* kept as extras; preview_* tools operate the native panel; goal tools create/get/update/complete |
| Tools: Docker list/action/logs | Done | Project scoped |
| Tools: set_goal / update_goal | Done | |
| Permissions (read / write / commands) | Done | Enforced per tool |
| OS sandbox (bwrap) | Done | Workspace writable, rest read-only, other projects masked, network optional; falls back with a clear error if bwrap is missing |

## Data, settings and extras

| Feature | Status | Notes |
| --- | --- | --- |
| Session store compatible with `conversations.json` | Done | Unknown fields preserved |
| Settings compatible with `settings.json` | Done | Unknown fields preserved |
| API key storage | Partial | Stored in an owner-only `secrets.json`; encrypted Electron keys cannot be decrypted and must be re-entered |
| Settings dialog: General / Models & provider / Permissions / Secrets / About | Done | 5 Electron tabs (+ native MCP servers tab): provider presets, key reveal/clear/state, Test connection with endpoint model chips, engine cards with extras (keys/models/ACP/sandbox/subagents switches), generation sliders, permission rows with switch widgets, secrets rows with stored/unsaved tags, About environment + reset. Engine CLI paths live in the Models extras |
| Themes | Done | All original themes: forest, bee, mint and parchment in light/dark, plus system |
| Usage dashboard | Done | Real data via UsageService: own per-message usage (recorded by every engine now), Claude Code transcripts, OpenCode `stats`; Antigravity's SQLite store is not read yet. Layout matches usage.js |
| Automations | Done | Same `automations.json`; run now, enable/disable, delete, scheduler for `every Nm` / `daily HH:MM` |
| Terminal panel | Done | Ctrl+`, real commands in the workspace, history, stop |
| Live preview | Done | Tabs, address bar with history, native viewer for markdown/text/code/images/HTML; web pages open in the system browser |
| Update checker | Done | Full lifecycle: `update-state.json` persistence (first-seen per version, 24h postpone, last check), 6h rechecks, cache-busted manifest fetch, auto-download for forced/non-postponed updates, auto-install when forced, Electron overlay texts/states (severity chip, hints, progress), Later postpones 24h, relaunch after a successful install; token-protected multi-part download, SHA-256 verify, pkexec install |
| Secrets management UI | Done | Settings → Secrets, injected into agent command environments |
| Project files explorer | Done | Lazy tree in the sidebar; context menu with Open, Reveal in file manager, Rename… and Move to trash; opens in the editor |
| Window state persistence | Done | `window-state.json` |
| Logging | Done | Rotating log file |

## Terminal CLI (`lazycoder-cli`)

Beyond the Electron parity scope above: a C++ terminal client over the same
agent loop (`CLI.md`). Default route is the LazyChat house model through
the OpenCode engine, like the GUI's never-chosen default.

| Feature | Status | Notes |
| --- | --- | --- |
| Full-screen TUI | Done | Alternate screen, quantum violet palette, streaming thread with reasoning/tool cards, multiline composer with history, slash autocomplete |
| Plain + `-p` print front-ends | Done | `--plain` line mode; `-p` one-shot with stdout-pure text and 0/1/130 exit codes; approvals auto-denied, questions dismissed in print mode |
| Engines: local / Claude / OpenCode / Antigravity / CLI / ACP | Done | Same `AgentLoop` dispatch as the GUI; ACP hosting gate and `--mcp-bridge` self-client included |
| Model + effort pickers | Done | LazyChat house models, endpoint catalog, Claude presets, live-detected OpenCode/Antigravity models; endpoint + models.dev effort catalogs (`test_cli`) |
| LazyChat sign-in | Done | Loopback browser flow + hidden paste (`/login`, `/login paste`, `/logout`); never blocks own-engine routes |
| Approval / question / plan panels | Done | Inline in the TUI (and line prompts in plain mode); background-session pauses are kept until their session is opened |
| Slash commands | Done | `/model /effort /engine /mode /new /resume /continue /compact /uncompact /goal /diff /status /cost /usage /tools /mcp /doctor /login /permissions /theme /files /settings /review /retry /pin /rename /skill: /exit` |
| Shared profile | Done | Same `~/.config/LazyCoder` settings, conversations, vault and model-limits cache as the GUI; sessions are interchangeable |
| Preview tools, Docker/terminal panels, editor | Not yet | GUI-only surfaces; the registry's preview handler is unset in the CLI (tools fail cleanly), Docker tools still work via `docker_*` |
| Mouse selection / image paste | Not yet | Wheel scrolling works; clipboard image paste and text selection are terminal-emulator territory |
