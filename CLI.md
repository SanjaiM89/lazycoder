# LazyCode CLI (`lazycode`)

The terminal client for LazyCode: the same agent loop, tools, engines,
vault, settings and sessions as the desktop app, in a full-screen TUI
(Claude Code-style) or a plain line-oriented front-end. It is built from the
shared `lazycoder_cli_core` (the `src/core`, `src/agent` and `src/platform`
sources plus `cli/`) and runs on `QCoreApplication` — no widgets are shown,
though Qt Widgets is linked because the shared `src/core/theme.cpp` includes
`<QApplication>`.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/lazycode --workspace=/path/to/project
```

## First run: deepseek-v4.1-flash free models by default

A profile that has never picked a model defaults exactly like the desktop
app: the deepseek-v4.1-flash engine with its free model
`deepseek-v4.1-flash/muse-ember-1.1-free` (Muse Ember 1.1), against the
default endpoint `https://chat.lazyconverter.space/v1`. The hosted proxy
needs a LazyCode website sign-in token (the endpoint's Bearer key is that
token):

- `/login` opens `lazycode.lazyconverter.space/login` in your browser and
  waits for the loopback callback (`127.0.0.1:<port>/auth/callback`), the
  same flow as the desktop auth window. `/login paste` reads a token with
  hidden input. `/logout` clears it.
- At startup the CLI only starts that flow when the active route cannot
  work without it; users with their own engines (OpenCode / Claude /
  Antigravity binaries, a custom endpoint + `--api-key`) are never blocked.

## Engines and models (`/model`)

| Group | Engine | Notes |
| --- | --- | --- |
| deepseek-v4.1-flash Free Models | deepseek-v4.1-flash | Muse Ember 1.1, SubQ Savant 1.4 — free models from deepseek-v4.1-flash |
| Custom Endpoint | local | Your endpoint's `/models` catalog + recents; Anthropic when the URL says so |
| Claude Agent | Claude CLI | `claude-sonnet-4-5`, `claude-opus-4-5`, `claude-haiku-4-5` presets |
| OpenCode | OpenCode CLI / ACP | Detected live via `opencode models` |
| Antigravity | Antigravity CLI (`agy`) | Detected live via `agy models` |

Selection is the same `selectProviderModel` mapping as the GUI, persisted
to the shared `settings.json` (`agentEngine`, per-engine model fields,
`recentModels`, `modelChosen`). `/model <id>` routes by prefix
(`website:`, `claude:`, `opencode:`, `antigravity:`, `local:`) or by the
current engine. Reasoning effort (`/effort`) follows the same provider
catalogs as the GUI picker: the endpoint `/models` effort fields first,
then models.dev (`reasoning_options`/`variants`), with the deepseek-v4.1-flash
free-model display-name mapping. Effort is clamped per engine inside `ExternalAgent`
exactly as in the desktop app.

ACP hosting follows the shared `hostCliEngine` rule: Antigravity hosts
whenever the ACP toggle is on in settings; OpenCode hosts only with a
stored OpenCode API key; otherwise both run as plain CLI adapters
(`opencode run --format json`, `agy --print --output-format stream-json`,
`claude -p --output-format stream-json`). The generic `cli` engine runs
your configured command template.

## Front-ends

- **TUI** (default on a tty): alternate screen, the same charcoal + amber
  palette as the desktop app (`#161616` canvas, primary `#fcc773` on dark;
  `/theme` toggles the light variant, which uses a deep-amber ink), streaming thread with
  collapsible reasoning and tool cards, multiline composer with history,
  slash autocomplete, and pickers for model/effort/session/permissions.
- **Plain** (`--plain`, or when stdin/stdout is not a tty): line-oriented;
  pickers become numbered lists; approvals/questions/plans are prompts.
- **Print** (`-p "prompt"`): one turn, assistant text only on stdout
  (progress and reasoning on stderr), exit code 0 on success, 1 on
  failure, 130 on cancel. Approvals are denied and questions dismissed so
  the run is deterministic.

## Keys (TUI)

| Key | Action |
| --- | --- |
| Enter | Send (or steer/queue while running) |
| Shift+Enter, Ctrl+J | Newline (Ctrl+J sends when `sendKey=mod-enter`) |
| Ctrl+C | Stop the turn; when idle, clear the draft (twice quickly exits) |
| Ctrl+D | Exit when the editor is empty, else delete char |
| Ctrl+R / Ctrl+O | Toggle reasoning / expand tool output |
| Tab (empty editor) | Cycle mode Agent → Plan → Ask |
| PgUp/PgDn, mouse wheel | Scroll the thread |
| Ctrl+V | Attach an image from the system clipboard (shown as `[imageN]`; backspacing the marker drops it) |
| Ctrl+G | Release the mouse so the terminal can select/copy thread text; press again to recapture (Shift+drag also bypasses mouse capture in most terminals) |
| /btw + drag | With the btw split open, drag its border (⇔) with the mouse to resize; click either composer to focus it |
| Esc | Close picker/help; dismiss question; reject plan; deny approval; cancel turn |

While a turn runs: typing and pressing Enter steers the local loop at the
next tool boundary, or queues the message for external engines — the same
policy as the desktop composer.

## Slash commands

`/help /model /effort /engine /mode /agent /ask /plan /new /clear /resume
/continue /sessions /compact /uncompact /goal /diff /changes /status /cost
/usage /tools /mcp /doctor /login /logout /permissions /theme /files
/settings /review /retry /pin /rename /skill:<name> /exit` — see `/help`
in-app for details. `/review [staged|branch|commit]` runs a read-only
review turn in Ask mode, like the GUI. In the TUI, a known slash command
alone on the last line of a multi-line draft runs after the preceding
lines are sent, so a draft ending in `/exit` leaves instead of sending
`/exit` to the model as chat text.

`@path` mentions attach workspace files: text files are inlined (200 KiB
cap) and images are sent as attachments, mirroring the desktop composer.

## Shared profile

The CLI reads and writes the same `~/.config/LazyCoder/` profile as the
desktop app (`settings.json`, `conversations.json`, the encrypted
`keychain.vault` + legacy secret files, `model-limits.json`), so tasks,
models, permissions, MCP servers and sign-in carry over between the two
front-ends. `LAZYCODER_USER_DATA` overrides the profile directory (and, as
in the GUI, skips the mandatory vault prompt — used by tests).

## Install

Linux (extracts the CLI and its bundled Qt runtime from the latest release):

```bash
curl -fsSL https://lazycode.lazyconverter.space/install-cli.sh | bash
```

Windows 10/11 (PowerShell; runs the branded installer silently - it ships
the desktop app and `lazycode`):

```powershell
irm https://lazycode.lazyconverter.space/install-cli.ps1 | iex
```

Both scripts also live in `scripts/` and read the public update manifest, so
they always install the latest release.

## Options

```
-w, --workspace <path>   Project folder (default: last project or cwd)
    --engine <name>      local | claude | opencode | antigravity | cli
    --model <id>         Model id for the engine/endpoint
    --effort <level>     auto | minimal | low | medium | high | xhigh | max
    --base-url <url>     Model endpoint (default: LazyCode proxy)
    --api-key <key>      API key for a custom endpoint (stored in the vault)
-p, --print <prompt>     Run one prompt, print the reply, exit
-c, --continue           Resume the last session in this workspace
    --resume [id]        Resume a session (picker when id omitted)
    --plain              Line-oriented front-end instead of the TUI
    --doctor             Print engine/endpoint/vault diagnostics, exit
-V, --version / -h, --help
```

`--mcp-bridge` is handled internally, exactly like the GUI binary, so ACP
engines hosted by the CLI can call back into its tool registry.

Build option: `-DLAZYCODER_BUILD_CLI=OFF` drops the CLI targets.
