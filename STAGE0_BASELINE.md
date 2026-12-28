# Stage 0 baseline — build and test results

Recorded on 28 December 2026 (macOS arm64, Qt 6.12.1 from Homebrew).

## Builds

| Target | Command | Result |
| --- | --- | --- |
| Desktop app + CLI + all Qt tests | `cmake --build build -j8` | OK (493 targets, `lazycoder`, `lazycoder-cli`) |
| Web backend | `cmake -S web/backend -B web/backend/build -G Ninja -DCMAKE_PREFIX_PATH=/opt/homebrew/opt/qt -DCMAKE_BUILD_TYPE=Release && cmake --build web/backend/build -j8` | OK (`lazycoder-web-backend`) |
| Web frontend | `npm ci && npx next build` in `web/frontend` | OK (Next.js production build) |

## Desktop tests

`ctest --test-dir build -j8 --timeout 120` — **73 of 89 passed, 16 failed**
(pre-existing failures; none caused by Stage 0).

Failed suites:

- `test_acp` — ACP agent-loop adoption check
- `test_agentloop` — 5 s timeout too short on this machine
- `test_appcontrol` — expects Linux `/proc` and env isolation behaviour
- `test_externalagent` — several 5 s timeouts too short
- `test_fileviewer` — SIGTRAP crash
- `test_instructions` — cannot create `.git` marker in temp dir
- `test_mcp` — 5–8 s timeouts too short, local approval check
- `test_performance` — scroll timing threshold on this machine
- `test_processtree` — expects Linux process tree
- `test_sandbox` — path masking check
- `test_settingsdialog` — cannot create backgrounds folder in the sandboxed test run; generation draft checks
- `test_skillrequirements` — missing LibreOffice package mapping
- `test_swarm` — git init in temp dir fails; symlink canonical path check
- `test_terminalpanel` — interactive echo prompt check
- `test_thinkingpanel` — `liveRowGrowsInAndLightsAsItLands` arrival-glow check (also fails on unmodified HEAD)
- `test_tools` — post-edit format/diagnostics check

Stage 0 changed tests that pass: `test_composer`, `test_cli`, `test_theme`, `test_snowtheme`, `test_sidebar`, `test_threadview`, `test_teampage`.

## What Stage 0 changed

- deepseek-v4.1-flash free models are labelled as deepseek-v4.1-flash's in the desktop model
  picker, usage overlay, CLI picker, CLI toasts and CLI help; "LazyCode" and "Unlimited"
  branding and the `∞` markers were removed.
- The web backend no longer advertises or serves free deepseek-v4.1-flash models:
  the house catalog, the free-model default and the free-model retry rotation are gone,
  and free deepseek-v4.1-flash requests are rejected with a clear message.
- The web frontend model picker and Settings no longer list LazyCoder/OpenCode free models;
  it offers Custom Endpoint (BYOK) and Antigravity.
