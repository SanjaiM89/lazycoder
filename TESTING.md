# Testing

## Automated suites

Run everything with:

```bash
cd build && ctest --output-on-failure
```

| Suite | Covers |
| --- | --- |
| `test_theme` | Design tokens of both themes, the forest-dark default and the forest-light values of `styles.css`, fallback and `system` resolution, ThemeManager, alpha helper, font availability |
| `test_store` | Session creation/persistence, title derivation, unknown-field preservation, interrupted-turn repair, history trimming in whole turns, goals, change de-duplication, ordering |
| `test_sse` | SSE events split across chunks, CRLF, comments, named events, multi-line data |
| `test_context` | Token estimation and compaction: recent turns kept, cut never splits a turn, URLs/paths/credentials preserved |
| `test_goal` | `GOAL:` marker variants, gate swallowing the marker line, flush behaviour |
| `test_tools` | Path confinement, read/write/edit, permission gates, glob/search, command execution in the workspace, cancellation |
| `test_docker` | Project scoping: no sibling or parent leaks, volume matching, invalid actions |
| `test_markdown` | Paragraphs, headings, lists, fenced code, inline formats, partial streaming input |

## UI smoke test

The app can render itself to a PNG without a display, which is handy in CI:

```bash
LAZYCODER_USER_DATA=$(mktemp -d) LAZYCODER_SCREENSHOT=/tmp/ui.png \
  QT_QPA_PLATFORM=offscreen ./build/lazycoder --workspace=/path/to/project
```

A successful run writes a 1360×860 PNG and exits 0. A launch test with a
timeout (exit code 124 = still running) verifies that the window builds and the
event loop starts. `LAZYCODER_AUTH_SCREENSHOT` does the same for the welcome
window; add `LAZYCODER_AUTH_STATE=notice` to render the sign-in notice.
`LAZYCODER_SCREENSHOT_TAB=general|models|permissions|secrets|about` opens the
settings overlay first, `LAZYCODER_SCREENSHOT_SESSION=<id>` opens a stored
task, and `LAZYCODER_SCREENSHOT_USAGE=1` opens the usage dashboard, so these
screens can be captured without a display.

The reference is the Electron build in `../qoder-rebuild`: its
`docs/screenshots/01-welcome.png` (1700x1078, i.e. 1360x860 at 1.25) and
`tests/e2e/probe-home.png`. Compare geometry by pixel scan at 1:1.

Measured in the current build at 1360x860: the welcome page is `#191b1a`, the
card `#222523` spans x 335-1025 and y 207-653 (690x446), the sign-in pill is
`#4d9c61`, the second window control sits at x 1316. In the shell the dock
column is 48px wide, the sidebar border sits at x 292 (244px sidebar) and the
status bar occupies the last 24px.

## Manual checklist

1. Launch with a project: the sidebar lists its tasks and the home screen shows
   the project name and model.
2. Send a message with a configured endpoint: text streams, tool steps animate,
   the turn ends with "Worked for …".
3. Start a second task while the first runs: both keep streaming, each sidebar
   entry shows a running dot.
4. Send a follow-up while a turn runs: it is queued and sent when the turn ends.
5. Open the Docker panel on a project with containers: only that project's
   containers and volumes are listed; stop/start/logs work.
6. Switch theme in Settings: the window rebuilds in the other theme.
7. Close and reopen: window geometry, tasks and settings are restored.

## What is not automated yet

Widget-level interaction tests (clicking, typing) are not implemented; the UI
is covered by the smoke render plus the manual checklist. The agent loop is
exercised indirectly through the tool, context and store suites.
