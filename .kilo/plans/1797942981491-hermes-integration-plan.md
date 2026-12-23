# Hermes Agent Integration Plan

## Goal
Replace the opencode agent loop with Hermes Agent for the `chat.lazyconverter.space` endpoint. Hermes runs via ACP, using the user's custom API key and model. **No fallback** — if Hermes fails, the turn fails. Session migration from existing engines to Hermes is required.

## Architecture Decision
- **Protocol**: ACP (Agent Client Protocol) — Hermes natively speaks ACP
- **Integration point**: Existing `AcpAgent` + `ExternalAgent` infrastructure
- **Endpoint**: `chat.lazyconverter.space` (configured via `baseUrl` in settings)
- **Transparency**: Default `agentEngine = "hermes"`; no UI changes exposing Hermes
- **No fallback**: Hermes is the only engine for this endpoint

---

## Required Changes

### 1. Settings (`src/core/settings.h`, `settings.cpp`)
- Add `hermes` to valid `agentEngine` values in `sanitize()`
- Add Hermes-specific fields:
  ```cpp
  QString hermesPath;           // explicit path to `hermes` binary
  QString hermesModel;          // model identifier for Hermes (user-customizable)
  QString hermesApiKey;         // user's custom API key (stored in secrets.json)
  ```
- **Default `agentEngine = "hermes"`** (was `"local"`) in `applyDefaultHouseModel()`
- **Model/endpoint binding**: When `baseUrl == "https://chat.lazyconverter.space/v1"` AND `agentEngine == "hermes"`, use `hermesModel` and `hermesApiKey`

### 2. ExternalAgent (`src/agent/externalagent.h`, `externalagent.cpp`)
- Add `Hermes` to `Kind` enum
- Implement `resolveExecutable(Hermes, explicitPath)` — search PATH for `hermes`
- Implement `argumentsFor(Hermes)` → `["acp"]` (ACP mode)
- Add `label(Hermes)` → `"Hermes"` (internal only, not shown in UI)

### 3. AgentLoop (`src/agent/agentloop.cpp`)
- In `beginTurn()`: add `"hermes"` to external engine branch (line ~1556)
- In `runAcpEngine()` / `runExternalEngine()`: handle `engine == "hermes"`
  - `config.executable` = resolved Hermes path
  - `config.model` = `settings_->hermesModel` (user's custom model)
  - `config.environment["HERMES_API_KEY"]` = `settings_->hermesApiKey` (required)
  - `config.environment["HERMES_BASE_URL"]` = `settings_->baseUrl` (for `chat.lazyconverter.space`)
  - Sandbox: use `settings_->sandbox`, `settings_->sandboxMasks`, `Sandbox::engineWritableRoots("hermes")`
  - Permissions: `settings_->permissionRead/Write/Commands` (already wired via `permissionHandler`)
- **NO FALLBACK**: Remove `acpFallbackDone` logic for Hermes; on `AcpAgent::unavailable` → `failTurn()` immediately

### 4. Sandbox (`src/platform/sandbox.cpp`)
- Add `engineWritableRoots("hermes")` → return Hermes config/cache dirs (e.g., `~/.hermes`, `~/.config/hermes`)

### 5. Secrets (`src/core/settings.cpp` `save()`)
- Persist `hermesApiKey` to secrets.json (like `opencodeApiKey`)

### 6. Session Migration (`src/agent/agentloop.cpp`, `src/core/conversationstore.cpp`)
- On startup: for each session where `agentEngine != "hermes"` AND `baseUrl == "https://chat.lazyconverter.space/v1"`, migrate:
  - Set `session.extra["agentEngine"] = "hermes"`
  - Clear old engine session IDs (`claudeSessionId`, `opencodeSessionId`, `antigravitySessionId`, `opencodeAcpSessionId`, `antigravityAcpSessionId`)
  - Preserve `messages`, `workspace`, `extra` (except engine-specific IDs)
- Add `hermesAcpSessionId` field to session extra for Hermes ACP session persistence

### 7. Model Picker / Engine Selection (`src/ui/modelpickerdata.h`, `src/ui/settingsdialog.cpp`)
- Hide engine selector for `chat.lazyconverter.space` endpoint (Hermes is mandatory)
- Show `hermesModel` in model picker when this endpoint is active
- Allow user to override `hermesModel` and `hermesApiKey` in Settings → Engines

---

## Permission & Sandbox Model (User-Configurable)

| Setting | Controls | Default |
|---------|----------|---------|
| `permissionRead` | File read tool calls from Hermes | `true` |
| `permissionWrite` | File write tool calls from Hermes | `false` |
| `permissionCommands` | Shell command tool calls from Hermes | `false` |
| `sandbox` | Enable bubblewrap isolation | `true` |
| `sandboxMasks` | Additional paths to hide | `[]` |

User changes these in Settings → Access / Sandbox. Hermes inherits them automatically via `AcpAgent::permissionHandler`.

---

## Transparency Implementation

- **Default engine**: `agentEngine = "hermes"` in `applyDefaultHouseModel()` when `baseUrl` matches
- **No Hermes branding** in UI — transcript shows assistant messages normally
- **Session persistence**: Hermes ACP session ID stored in `session.extra["hermesAcpSessionId"]`
- **Model display**: Show `hermesModel` in model picker (user-editable)

---

## Edge Cases & Failure Modes (NO FALLBACK)

| Scenario | Handling |
|----------|----------|
| `hermes` binary not found | `failTurn()` with error: "Hermes CLI not found. Install Hermes or set path in Settings." |
| Hermes process crashes | `AcpAgent::failed` signal → `failTurn()`; user sees error toast |
| Hermes ACP handshake fails | `AcpAgent::unavailable` → `failTurn()` immediately (no fallback) |
| Sandbox unavailable (no bubblewrap) | `Sandbox::wrap()` returns false; runs unsandboxed with warning |
| Permission denied by user | `permissionHandler` throws → Hermes receives error response |
| Invalid/missing `hermesApiKey` | `failTurn()` with error: "Hermes API key required. Set in Settings → Engines." |

---

## Rollout / Migration

1. **New installs**: Default to `hermes` engine when `baseUrl == "https://chat.lazyconverter.space/v1"`
2. **Existing users**: On first launch with this endpoint, auto-migrate sessions (see Session Migration)
3. **Settings migration**: `sanitize()` accepts `"hermes"` without reset

---

## Validation Plan

1. **Unit tests**:
   - `ExternalAgent::resolveExecutable(Hermes)` finds `hermes` in PATH
   - `sanitize()` accepts `"hermes"` as valid engine
   - `engineWritableRoots("hermes")` returns expected dirs
   - Session migration logic converts old engine sessions correctly

2. **Integration tests** (require `hermes` installed):
   - ACP handshake succeeds with `chat.lazyconverter.space` endpoint
   - File read/write tool calls respect permission gates
   - Sandbox mounts workspace correctly
   - Session persistence works across restarts
   - No fallback occurs on Hermes failure

3. **Manual verification**:
   - Start app with `chat.lazyconverter.space` endpoint → send prompt → Hermes responds (transparent)
   - Toggle `permissionWrite` → Hermes write blocked → user prompted
   - Toggle `sandbox` off → Hermes can access masked paths
   - Kill Hermes process mid-turn → turn fails with error (no fallback)
   - Existing session from opencode → auto-migrated to Hermes on load

---

## Out of Scope

- Hermes model management UI beyond existing model picker
- Hermes-specific settings panel (reuse Engines section)
- Telemetry/usage reporting for Hermes
- Multi-Hermes-instance support
- Support for endpoints other than `chat.lazyconverter.space`

---

## File Change Summary

| File | Changes |
|------|---------|
| `src/core/settings.h` | +3 fields (hermesPath, hermesModel, hermesApiKey) |
| `src/core/settings.cpp` | sanitize, save, applyDefaultHouseModel (default hermes for lazyconverter endpoint) |
| `src/agent/externalagent.h` | +Kind, +label, +resolveExecutable, +argumentsFor |
| `src/agent/externalagent.cpp` | implement Hermes cases |
| `src/agent/agentloop.cpp` | engine selection, runAcpEngine Hermes config, NO FALLBACK, session migration |
| `src/platform/sandbox.cpp` | engineWritableRoots("hermes") |
| `src/core/conversationstore.cpp` | session migration logic on load |
| `src/ui/modelpickerdata.h` / `settingsdialog.cpp` | hide engine selector for lazyconverter endpoint, show hermesModel |

---

## Resolved Questions

1. **Default model**: User sets `hermesModel` in Settings → Engines; no hardcoded default
2. **API key required?**: **Yes** — `hermesApiKey` is required (stored in secrets.json)
3. **Fallback behavior**: **None** — Hermes failure = turn failure
4. **Session migration**: **Yes** — auto-migrate on session load for lazyconverter endpoint