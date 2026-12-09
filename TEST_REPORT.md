# Test report — LazyCoder 0.6.2

**Test date:** 2026-12-08
**Host:** Linux 6.12.115+deb13.1-amd64, Node.js 22.23.5, Electron 33.0.0, Playwright 1.65.2
**Display:** `:1` (real X display; no xvfb)
**Result:** 129/129 unit tests, 30/30 end-to-end checks, packaged-build smoke test,
extracted `.deb` smoke test and the welcome-screen parity probe — all passing.

## 1. Commands and outcomes

| Command | Result | Notes |
| --- | --- | --- |
| `npm test` | **129 passed, 0 failed** | ~0.3 s |
| `npm run check` | **pass** | 70 files syntax-checked; DOM ids, assets, script targets resolve |
| `npm run test:e2e` | **30 checks passed, 0 console/page errors** | real Electron window + local SSE server |
| `npm run build` | **pass** | `build/LazyCoder`, 18,331,010-byte `app.asar` (code + artwork) |
| `npm run test:packaged` | **pass** | launches `build/LazyCoder/lazycoder` |
| `npm run package:deb` | **pass** | 89,549,896-byte `.deb` |
| `npm run test:deb` | **pass** | launches the payload extracted from the built `.deb` |
| `tests/e2e/probe-auth.mjs` | **pass** | welcome geometry/styles match the running shipped app (section 3) |
| `tests/e2e/capture-docs.mjs` | **pass** | regenerates `docs/screenshots/01…08` from the current build |

## 2. Unit tests

Run with `node --test tests/unit/*.test.js`.

| Suite | Tests | Coverage |
| --- | --- | --- |
| `sse.test.js` | 5 | chunk-split events, `[DONE]`, malformed JSON, comments/heartbeats, unterminated tail, delta extraction |
| `settings.test.js` | 7 | defaults, encrypted key round-trip, plaintext fallback, field validation, persistence and key clearing, encrypted named secrets with name-only exposure |
| `conversations.test.js` | 11 | create/list ordering, auto-title, title cap, message cap, update/rename/remove, corrupt-file recovery, goal lifecycle persistence, no-op rewrite keeps the recorded change |
| `workspace.test.js` | 9 | directory ordering, skip rules, language detection, binary rejection, traversal and symlink escapes, filename search, async git state, turn snapshot diff for engine-side writes/creations/deletions |
| `markdown.test.js` | 10 | HTML escaping, fenced code metadata, headings/lists/quotes/inline styles, http(s)-only links, plain-text extraction |
| `chat.test.js` | 14 | `/models` probe, auth failure, SSE streaming and request shape, JSON fallback, missing-key and HTTP errors, attachment preservation through agent rounds |
| `compaction.test.js` | 5 | context size from provider usage and character fallback, auto-compaction threshold, cut index keeps recent turns, important facts kept verbatim |
| `diff.test.js` | 2 | additions/deletions and the LCS matrix budget fallback |
| `mcp-tools.test.js` | 2 | MCP bridge exposes the app tools and runs calls through the executor, rejects an unknown token |
| `preview.test.js` | 2 | test commands trigger the live preview, addresses default to http and reject other schemes |
| `usage.test.js` | 2 | session usage aggregation, Antigravity candidate roots |
| `acp-agent.test.js` | 7 | ACP text streaming and file/tool handoff, missing CLI, aborted turn, permission option mapping, update pairing |
| `antigravity-usage.test.js` | 2 | protobuf usage decoding against an in-memory SQLite conversation DB, non-conversation DB skip |
| `claude-agent.test.js` | 3 | SDK message normalization (text, deduped tool use, tool results, result usage), permission mapping, injected-query lifecycle |
| `sandbox.test.js` | 6 | project-root masking plan, ancestor/child roots never masked, nested masks collapse, bubblewrap argv order, disabled fallback |
| `antigravity-agent.test.js` | 5 | `agy` stream-json parsing: conversation id, text deltas, tool start/end dedupe, normalized result usage, malformed line and failed result |
| `opencode-agent.test.js` | 3 | nested provider error message, flat error fallbacks, turn ends on CLI exit when a grandchild keeps stdout open |
| `goal-marker.test.js` | 6 | marker line shapes (bold, bullet, full-width colon), gate swallows a split marker and releases the rest, normal first line unchanged, flush without newline, leading-only strip |
| `background.test.js` | 3 | shell tools only, backgrounded commands detected from engine output (`shell ID` kept), running shells listed only after the turn, dedupe |
| `process-tree.test.js` | 7 | descendant walk from a fake `/proc`, namespace PID resolution within the engine tree, host-PID fallback, children-first SIGTERM then SIGKILL escalation, refusal of unsafe targets, background target resolution by host/namespace pid or command tokens with a workspace cwd guard, tree termination |
| `attachments.test.js` | 2 | per-session attachment files (text and image data URL), unique names, nothing to write, old-directory pruning, removal |
| `tokens.test.js` | 1 | token counts scale through k, M, B, T, P and E |
| `update.test.js` | 3 | version ordering with prereleases, per-platform installer selection (deb/AppImage, Windows variants, macOS arch), forced vs postponed policy |
| `updater.test.js` | 6 | manifest check + verified download, bad checksum discarded, critical update installs automatically, dismiss rules, up-to-date and offline states, token-protected multi-part installers |
| `paste.test.js` | 4 | 32 KB byte threshold, paste-as-text and non-attachable bypass, unique `pasted-text` names, Ctrl/Cmd+Shift+V detection |
| `docker.test.js` | 2 | containers matched only by compose working dir or project mounts (no sibling/parent leaks), volumes by label, project name or prefix |

Selected assertions worth noting:

- Context: the chat test asserts the outbound body contains the system prompt,
  the `File: ...` context block and the trimmed conversation history.
- Workspace: `../...`, absolute outside paths and symlinks pointing outside the
  root are all rejected; `src/data.bin` (NUL bytes) is not previewable.
- Settings: the persisted file contains `apiKeyEnc` and not the raw key when the
  encryption adapter is available; reloading decrypts correctly.

## 3. End-to-end tests

`tests/e2e/run-e2e.mjs` launches Electron through Playwright, points the app at
`tests/e2e/mock-server.mjs` (an OpenAI-compatible SSE server), and drives the
real UI. Each check below is a hard assertion; renderer page errors and console
errors also fail the run (`"errors": []` on the last full run).

| # | Check | Evidence |
| --- | --- | --- |
| 1 | Welcome screen → vendor sign-in notice → offline entry | `#onboarding`, `#signin-notice`, `#shell.ready` |
| 2 | Settings: live endpoint test, draft retention across tabs, theme pick, permission switches, save | "Connected · 2 models available", 9 theme swatches, `settings.get()` state |
| 3 | Model picker: search, model list, reasoning levels | `#mp-search`, `.mp-row`, `#mp-reasoning [data-reasoning="high"]`, saved `reasoningEffort: high` |
| 4 | Home chat streams SSE deltas and completes | assistant message without `.streaming`, session and task row |
| 5 | Reasoning block and context rail: streamed reasoning renders, rail reflects usage and opens the compress popover | `.reasoning-block` "Thinking", `#context-rail-fill`, `.popover [data-compress]` |
| 6 | Project chat grouping: collapse/expand, right-click project menu, new chat per project, pin/unpin from header and task menu | `.project-group`, `.pm-row`, `#pinned-list`, menu closes after pinning |
| 7 | Stop a slow stream, then continue the task | `.send-btn.stop`, `.continue-btn`, "Generation stopped", next request contains "Continue from where you left off." |
| 8 | Explorer opens a file, edit + `Ctrl+S` persists | `#context .editor-input`, "Saved" toast, file bytes |
| 9 | Editor follows external file writes (agent or another process) without losing the cursor; clean tabs refresh in place | `.editor-input` updates after `workspace.write` |
| 10 | Paste images with Ctrl+V twice → two distinct attachments with data URLs; sent request contains two `image_url` parts | `.attachment img` count 2, unique names, multimodal request body |
| 11 | Large text paste becomes a `pasted-text.txt` attachment (intercepted), while Ctrl+Shift+V pastes the same text inline; pasted images are written to the attachments directory with an existing path | `.attachment` chip text, empty input, `defaultPrevented` for both cases, stored attachment `path` exists on disk |
| 12 | Agent tool call creates a file, groups tools (collapse/re-expand), shows the changes card and diff pane, then Undo restores it | `.tool-group-head` "Ran 1 tool", `.tool-card.done`, `.tool-group` open state, `#status-changes` "1 change", `.changes-card` "Edited 1 file", `.popover-change`, `.diff-table tr.add`, after Undo `0 changes` and the file is gone |
| 13 | Background terminal above the composer: a shell the engine moved to the background is listed with its command and can be dismissed | `#background-bar .bg-item`, `.bg-kind` "background", bar hidden after dismiss |
| 14 | A task prompt does not set the goal by itself: the goal comes from the agent | no `#goal-bar` after a plain task turn |
| 15 | The agent creates its own goal through tools (the objective is its phrasing, not the prompt) and one continuation round completes it; a plain question creates none | `#goal-bar`, `#goal-objective` "Agent-set objective", session goal `complete` with `roundsStarted: 1` |
| 16 | Environment panel shows the workspace rows and artifact section | `.env-panel` contains "Environment", "No changes", "Commit or push", "Artifact" |
| 17 | Project menu: host row, add a project script, run it in the terminal | `.pm-head`, `[data-pm="script"]`, saved `projectScripts`, `#terminal-output` contains `project-script-ok` |
| 18 | App menus toggle closed: clicking File twice closes it, another menu still opens | `.popover` visible then hidden, Help opens |
| 19 | Usage dashboard: opens, provider rows, range and metric switches, closes | `.usage-figure`, `#usage-range` (4), `#usage-metric` (2), cost metric starts with `$`, overlay hidden after close |
| 20 | Terminal opens, echoes a command | `#terminal-output` contains `e2e-ok` |
| 21 | Command palette filters and closes; quick open finds a file | `#palette-results`, Escape, `.quick-open-results [data-file]` |
| 22 | Automations: create through the editor | `.automation-item` shows "E2E review" |
| 23 | Notifications popover and task list | `.popover` content, `#tasks-panel` |
| 24 | Theme toggle flips `data-theme` | `documentElement.dataset.theme` |
| 25 | Project binding and zoom: a chat from another project switches the workspace; agent tools run there; Ctrl+= / Ctrl+- zoom | `#ws-name`, `workspace.info().root`, tool output, `webContents.getZoomFactor()` |
| 26 | Slash commands: `/` menu filters, `/compact` shrinks the conversation | `.slash-item` count, `[data-menu-id]`, session `messageCount` 3 after compaction |
| 27 | Resumes an interrupted goal after restart: a seeded active goal runs one continuation round on the next launch and completes | seeded session goal `complete`, `roundsStarted: 1`, `goalRound` message |
| 28 | Update popup: a newer manifest shows the version jump and scrollable notes; a normal update can be postponed | `#update-overlay`, `#update-notes`, `#update-sub` 9.9.9, `#update-later`, overlay hidden after Later |
| 29 | Critical update is forced: no Later button, forced styling and an explanation that it installs automatically | `#update-title` "Update required", `#update-severity` Critical, `#update-overlay.forced`, hint text |
| 30 | Parallel tasks and queued messages: a slow turn in task A, a queued follow-up in A, and task B answers to completion while A still streams; A then sends and answers the queued message | task B assistant text, session A reaches 2 user + 2 assistant messages |
| 27 | Resumes an interrupted goal after restart: a seeded active goal runs one continuation round on the next launch and completes | seeded session goal `complete`, `roundsStarted: 1`, `goalRound` message |

`tests/e2e/probe-auth.mjs` additionally measures the welcome screen against the
running shipped build: card 690x446 with 12 px radius and `#222523`, 338 px copy
column, 38 px logo, 20/32 title, 218x40 description, 216x28 sign-in pill
`#4d9c61`, 54x28 language pill, 352 px artwork column with a 336x414 poster
frame and a 336x382 video overlay, plus the 480 px reconstructed sign-in notice.
The full measured table lives in `docs/RECONSTRUCTION_MAP.md`.

### Reference capture of the shipped app

The welcome reference was captured from the real binary, not from a screenshot
guess. `decompiled/deb/opt/Qoder/qoder` was started on `DISPLAY=:1` with a
temporary profile (`HOME`/`XDG_CONFIG_HOME` under `/tmp`) and
`--remote-debugging-port`; Playwright connected over CDP and read DOM boxes and
computed styles. No account was signed in and no network flow was used. The
rebuild was then probed at 1360x864 and its card-relative values compared with
the reference; all rows in the parity table agree to the pixel.



- `docs/screenshots/01-welcome.png`
- `docs/screenshots/02-settings.png`
- `docs/screenshots/03-chat.png`
- `docs/screenshots/04-file-viewer.png`
- `docs/screenshots/05-review.png`
- `docs/screenshots/06-palette.png`
- `docs/screenshots/07-light-theme.png`
- `docs/screenshots/08-restored.png`
- `docs/screenshots/09-packaged.png` (written by the packaged smoke test)

## 4. Packaging verification

### Build

`build/BUILD_INFO.json`:

- product `LazyCoder`, version `0.6.2`, Electron `33.0.0`
- `app.asar` SHA-256 `5a1ba004c16821061c04721b872153639625210e906cc6810c978d36b0f271a8`
- packaged runtime `build/LazyCoder` (280 MB)

The build now mirrors the whole `assets/` tree into the asar. An earlier build
copied only `assets/icon.png`, so the packaged screenshot showed a broken
window icon and the onboarding video/poster failed to resolve; the packaged and
`.deb` smoke tests now wait for the rendered home screen to catch that class of
regression.

### Debian package

`dist/lazycoder_0.6.2_amd64.deb`:

- size 89,557,200 bytes
- SHA-256 `f79d5b4af6beec29242098bf1d13dc609c941908adaa5fd1d35101ded2493c26`
- control: `lazycoder` `0.6.2` amd64, installed size 286,184 KB
- layout: `/opt/lazycoder` runtime, `/usr/bin/lazycoder` symlink,
  desktop entry and 512×512 icon
- `dpkg-deb -c` verified; the package was extracted to `/tmp/qoder-deb-extract`
  and launched successfully (see `tests/e2e/smoke-deb.mjs`)

### Original artifact untouched

`Qoder-linux-amd64.deb` still hashes to
`29fb6bebafd9a0688ef8867e49184a8cd5118844e02dbd1020824310e61d6812`
(318,451,792 bytes) after the whole chain was re-run.

### AppImage

Not produced. This host has no `appimagetool` or `mksquashfs`, so the optional
AppImage step was skipped rather than shipping an untested image. The `.deb` and
the portable `build/LazyCoder` directory are the tested artifacts.

## 5. Coverage gaps and limitations

- Window minimize/maximize/close are wired and visually present, but the E2E
  suite does not click minimize/close (it would end the session under test).
  Maximize state handling is exercised indirectly by window creation.
- The mock server implements the OpenAI-compatible subset used by the app. No
  vendor endpoint, account or license flow was contacted.
- `safeStorage` availability is host-dependent. Unit tests cover both the
  encrypted and plaintext fallback adapters; the E2E host may use either.
- Extensions, marketplace, cloud agent, remote indexing and auto-update are
  absent by design and are not tested.
- The Claude Agent engine is covered by unit tests of its message
  normalization, permission mapping and injected-query lifecycle
  (`tests/unit/claude-agent.test.js`). No live Claude request was made in the
  test suite: it would consume the account's credits and needs an API key. The
  engine requires Claude Code to be installed on the host.
- The project sandbox is unit-tested as a planner and exercised end-to-end by
  the shell tool. On this host bubblewrap works with unprivileged user
  namespaces; where bwrap is unavailable the app falls back to running the
  engine directly. The Claude Agent SDK spawns its own executable, so it is not
  wrapped by this sandbox; the terminal panel is deliberately not sandboxed.
- The Antigravity engine adapter is unit-tested against event lines captured
  from `agy` 1.5.25 and was exercised once against the real CLI
  (`gemini-4-hydrogen-low`) outside the automated suite: it streamed text and
  reported usage. The automation suite does not make live Antigravity calls, so
  quota or account errors are not covered there.
- Antigravity usage is decoded from its SQLite conversation databases with
  `sql.js` (WASM SQLite, bundled because Electron 33 has no `node:sqlite`) and a
  protobuf field decoder; on this machine 11 databases produced 2,873 usage
  records with no read errors. The field mapping is a reconstruction and may
  miss future Antigravity schema changes - errors are reported per database
  instead of being hidden.
- Visual checks combine screenshot review with the measured welcome-screen
  table; there is no automated pixel-diff baseline for post-login surfaces.
- Chat motion (tool-group expand/collapse, waiting dots, changes-card entry)
  uses the shipped design tokens and transition curve
  (`cubic-bezier(.4,0,.2,1)`, 150-200 ms) but was not frame-captured from the
  vendor app, so exact animation durations beyond the measured welcome screen
  are an approximation.
- The original application was run only up to its signed-out welcome screen to
  capture reference pixels. No post-login original state was observed and no
  account, licence or auth check was bypassed; those screens are reconstructed
  from recovered code and CSS.

## 6. Re-running

```bash
npm install
npm test
npm run check
npm run test:e2e
npm run build
npm run test:packaged
npm run package:deb
dpkg-deb -x dist/lazycoder_0.6.2_amd64.deb /tmp/qoder-deb-extract
npm run test:deb
DISPLAY=:1 node tests/e2e/capture-docs.mjs   # refresh docs screenshots
```

The E2E and smoke tests require a working `DISPLAY`. If `ELECTRON_RUN_AS_NODE`
is set in the environment, unset it before launching Electron, or the binary
will behave as Node instead of starting the app (every test script already
deletes it).
