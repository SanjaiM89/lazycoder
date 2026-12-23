# DeepSeek Harness SDK Integration Plan

## Goal
Replace the built-in `ChatClient` + external engine infrastructure with **DeepSeek Harness Python SDK** for the `chat.lazyconverter.space` endpoint. The SDK runs a `dsh` subprocess via JSON-RPC over stdio, managing its own agent loop, tools, sandbox, and session persistence.

## Architecture Decision
- **Protocol**: JSON-RPC over stdio (SDK spawns `dsh --profile sdk-minimal` subprocess)
- **Integration point**: New `DshEngine` class in `src/agent/dshengine.h/cpp` — replaces `ChatClient`/`AcpAgent`/`ExternalAgent` for this endpoint
- **Endpoint**: `chat.lazyconverter.space` → maps to DeepSeek provider
- **Transparency**: Default `agentEngine = "dsh"` when `baseUrl == "https://chat.lazyconverter.space/v1"`; no UI exposing DSH internals
- **No fallback**: DSH is the only engine for this endpoint
- **DSH Home**: `~/.lazycoder/dsh` (app-specific, avoids conflicts with user's global `~/.dsh`)
- **Profile**: `sdk-minimal` (built-in minimal profile; `sdk-preset` available if user installs presets)
- **Session**: New `session_id` generated per turn (DSH session persists Bash state; app session is separate)
- **Streaming**: **YES** — Protocol supports `session.event`/`session.status` notifications for incremental text/reasoning/tool deltas. Wrapper will forward these as streaming events.

---

## Required Changes

### 1. Python SDK Wrapper (`scripts/dsh_wrapper.py`)
New Python script that:
- Uses `deepseek_harness` lower-level JSON-RPC client (not high-level `DeepSeekHarness.run()`) for streaming
- Accepts JSON commands over stdin, outputs JSON over stdout
- Manages single `dsh` subprocess per workspace/home via JSON-RPC
- Methods: `initialize`, `run`, `close`
- **Streaming**: Listens for `session.event` (text/reasoning deltas) and `session.status` (tool updates) notifications, forwards as JSON-RPC notifications
- **Session**: Generates new `session_id` per `run()` call (UUID)

```python
#!/usr/bin/env python3
import sys
import json
import os
import uuid
import subprocess
import threading
import queue
import time
from pathlib import Path

class DshWrapper:
    def __init__(self):
        self.process = None
        self.config = None
        self.request_id = 0
        self.pending = {}
        self.notification_queue = queue.Queue()
        self.reader_thread = None
        self.running = False

    def _send(self, method, params):
        self.request_id += 1
        msg = {
            "jsonrpc": "2.0",
            "id": self.request_id,
            "method": method,
            "params": params
        }
        self.process.stdin.write(json.dumps(msg) + "\n")
        self.process.stdin.flush()
        return self.request_id

    def _read_loop(self):
        for line in self.process.stdout:
            line = line.strip()
            if not line:
                continue
            try:
                msg = json.loads(line)
                if "id" in msg and msg["id"] in self.pending:
                    # Response to our request
                    req_id = msg["id"]
                    future = self.pending.pop(req_id)
                    future.put(msg)
                elif "method" in msg:
                    # Notification from server (streaming events)
                    self.notification_queue.put(msg)
            except json.JSONDecodeError:
                pass

    def initialize(self, params):
        self.config = params
        workspace = Path(params["workspace"]).resolve()
        dsh_home = Path(params["dsh_home"]).resolve()
        dsh_home.mkdir(parents=True, exist_ok=True)
        
        # Set env vars for API key/base URL
        env = os.environ.copy()
        if params.get("api_key"):
            env["DEEPSEEK_API_KEY"] = params["api_key"]
        if params.get("base_url"):
            env["DEEPSEEK_BASE_URL"] = params["base_url"]
        
        # Launch dsh subprocess with JSON-RPC server profile
        cmd = [
            "python3", "-m", "deepseek_harness.cli",
            "--profile", "sdk-minimal",
            "--dsh-home", str(dsh_home),
            "--cwd", str(workspace),
            "--provider", params.get("provider", "deepseek-official"),
            "--model", params.get("model", "deepseek-v4-flash"),
            "--max-tokens", str(params.get("max_tokens", 49152)),
            "--reasoning-effort", params.get("reasoning_effort", "max"),
        ]
        
        self.process = subprocess.Popen(
            cmd,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            env=env,
            bufsize=1,
        )
        
        self.running = True
        self.reader_thread = threading.Thread(target=self._read_loop, daemon=True)
        self.reader_thread.start()
        
        # Initialize JSON-RPC connection
        req_id = self._send("initialize", {
            "clientInfo": {"name": "lazycoder", "version": "1.0"},
            "capabilities": {}
        })
        
        # Wait for initialize response
        import queue as q
        future = q.Queue()
        self.pending[req_id] = future
        response = future.get(timeout=30)
        
        if "error" in response:
            raise Exception(f"Initialize failed: {response['error']}")
        
        return {"status": "ok"}

    def run(self, params):
        # Generate new session_id for this turn
        turn_session_id = str(uuid.uuid4())
        prompt = params["prompt"]
        
        # Send session/prompt request
        req_id = self._send("session/prompt", {
            "sessionId": turn_session_id,
            "prompt": prompt
        })
        
        # Wait for prompt acknowledgment (returns messageId)
        import queue as q
        future = q.Queue()
        self.pending[req_id] = future
        response = future.get(timeout=30)
        
        if "error" in response:
            raise Exception(f"Prompt failed: {response['error']}")
        
        message_id = response.get("result", {}).get("messageId")
        
        # Stream events until completion
        final_response = ""
        tool_calls = {}
        
        while self.running:
            try:
                # Check for notifications (streaming events)
                notification = self.notification_queue.get(timeout=0.1)
                method = notification.get("method")
                params = notification.get("params", {})
                
                if method == "session.event":
                    # Text/reasoning deltas
                    event_type = params.get("type")
                    delta = params.get("delta", "")
                    if event_type == "text":
                        final_response += delta
                        self._emit_notification("textDelta", {"delta": delta})
                    elif event_type == "reasoning":
                        self._emit_notification("reasoningDelta", {"delta": delta})
                
                elif method == "session.status":
                    # Tool call updates
                    status = params.get("status")
                    tool_id = params.get("toolId")
                    tool_name = params.get("toolName")
                    tool_input = params.get("toolInput", {})
                    tool_output = params.get("toolOutput", "")
                    
                    if status == "started":
                        tool_calls[tool_id] = {"name": tool_name, "input": tool_input}
                        self._emit_notification("toolStarted", {"id": tool_id, "name": tool_name, "input": tool_input})
                    elif status == "updated":
                        self._emit_notification("toolUpdated", {"id": tool_id, "input": tool_input, "outputDelta": tool_output})
                    elif status == "finished":
                        failed = params.get("failed", False)
                        self._emit_notification("toolFinished", {"id": tool_id, "output": tool_output, "failed": failed, "extra": {}})
                        if tool_id in tool_calls:
                            del tool_calls[tool_id]
                
                elif method == "session.completed":
                    # Turn completed
                    break
                    
            except queue.Empty:
                continue
        
        # Wait for the prompt response (final)
        try:
            response = future.get(timeout=60)
        except q.Empty:
            pass
        
        return {
            "final_response": final_response,
            "session_id": turn_session_id,
        }

    def _emit_notification(self, event_type, data):
        # Send notification to stdout for C++ to parse
        # Using a special format that DshEngine recognizes
        notification = {
            "jsonrpc": "2.0",
            "method": "notification",
            "params": {"type": event_type, "data": data}
        }
        print(json.dumps(notification), flush=True)

    def close(self):
        self.running = False
        if self.process:
            try:
                self._send("shutdown", {})
                self.process.wait(timeout=5)
            except:
                self.process.terminate()
                self.process.wait(timeout=2)
            self.process = None
        return {"status": "ok"}

def main():
    wrapper = DshWrapper()
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            msg = json.loads(line)
            method = msg.get("method")
            params = msg.get("params", {})
            msg_id = msg.get("id")
            
            if method == "initialize":
                res = wrapper.initialize(params)
            elif method == "run":
                res = wrapper.run(params)
            elif method == "close":
                res = wrapper.close()
            else:
                res = {"error": f"Unknown method: {method}"}
            
            out = {"id": msg_id, "result": res}
        except Exception as e:
            out = {"id": msg.get("id"), "error": str(e)}
        
        print(json.dumps(out), flush=True)

if __name__ == "__main__":
    main()
```

### 2. DshEngine C++ Class (`src/agent/dshengine.h`, `dshengine.cpp`)
New Qt class that:
- Spawns `python3 scripts/dsh_wrapper.py` as QProcess
- Communicates via newline-delimited JSON-RPC
- **Streaming**: Parses JSON-RPC responses for `run()` result; parses custom `notification` method for streaming events (`textDelta`, `reasoningDelta`, `toolStarted`, `toolUpdated`, `toolFinished`)
- Emits signals matching `ChatClient`/`AcpAgent`: `textDelta`, `reasoningDelta`, `toolStarted`, `toolUpdated`, `toolFinished`, `finished`, `failed`
- Manages session: generates new UUID per turn internally (wrapper handles this)
- Handles initialization with workspace, dsh_home, API key, model

```cpp
// dshengine.h
class DshEngine : public QObject {
    Q_OBJECT
public:
    struct Config {
        QString workspace;
        QString dshHome;
        QString provider;
        QString model;
        QString apiKey;
        QString baseUrl;
        int maxTokens = 49152;
        QString reasoningEffort = "max";
    };
    explicit DshEngine(QObject* parent = nullptr);
    ~DshEngine();
    void start(const Config& config, const QString& prompt);
    void abort();
    bool running() const;

signals:
    void textDelta(const QString& delta);
    void reasoningDelta(const QString& delta);
    void toolStarted(const QString& id, const QString& name, const QJsonObject& input);
    void toolUpdated(const QString& id, const QJsonObject& input, const QString& outputDelta);
    void toolFinished(const QString& id, const QString& output, bool failed, const QJsonObject& extra);
    void finished(const QString& finalResponse);
    void failed(const QString& message, bool aborted);
};
```

### 3. Settings (`src/core/settings.h`, `settings.cpp`)
- Add `dsh` to valid `agentEngine` values in `sanitize()`
- Add DSH-specific fields:
  ```cpp
  QString dshHome;           // Harness home directory (default: ~/.lazycoder/dsh)
  QString dshProvider;       // "deepseek-official" (default)
  QString dshModel;          // "deepseek-v4-flash" (default)
  QString dshApiKey;         // API key (secrets.json)
  QString dshBaseUrl;        // Override base URL (optional)
  int dshMaxTokens = 49152;
  QString dshReasoningEffort = "max";
  ```
- Update `applyDefaultHouseModel()`: when `baseUrl == "https://chat.lazyconverter.space/v1"`, default `agentEngine = "dsh"` and `dshHome = "~/.lazycoder/dsh"`
- Persist `dshApiKey` to secrets.json

### 4. AgentLoop (`src/agent/agentloop.cpp`)
- In `beginTurn()`: add `"dsh"` branch that calls `runDshEngine(turn, session)`
- Implement `runDshEngine()`:
  - Creates `DshEngine` with config from settings
  - **Does NOT pass `turn->sessionId`** — new session generated per turn by wrapper
  - Connects signals to emit deltas/tools (streaming via `textDelta`, `reasoningDelta`, `toolStarted/Updated/Finished`)
  - On `finished`: `finalizeTurn(turn)`
  - On `failed`: `failTurn(turn, message, aborted)`
- **NO FALLBACK**: DSH failure = turn failure

### 5. Session Migration (`src/core/conversationstore.cpp`)
- On load: for sessions with `baseUrl == "https://chat.lazyconverter.space/v1"` and `agentEngine != "dsh"`:
  - Set `agentEngine = "dsh"`
  - Clear old engine session IDs (`claudeSessionId`, `opencodeSessionId`, `antigravitySessionId`, `opencodeAcpSessionId`, `antigravityAcpSessionId`)
  - Preserve messages/workspace/extra
- **No DSH session ID stored** — new one generated per turn

### 6. Sandbox / Permissions
- DSH manages its own sandbox via profile (`sdk-minimal` uses `danger-full-access`)
- App sandbox settings (`permissionRead/Write/Commands`, `sandbox`, `sandboxMasks`) **do not apply** to DSH
- If user needs sandbox control, they must configure DSH profile separately (out of scope)

### 7. UI (`src/ui/settingsdialog.cpp`)
- Add `dsh` to engine cards
- When `baseUrl == chat.lazyconverter.space`: hide engine selector, show DSH fields (model, API key, max tokens, reasoning effort, dsh_home)
- Add `dshHome`, `dshProvider`, `dshModel`, `dshMaxTokens`, `dshReasoningEffort`, `dshApiKey`, `dshBaseUrl` to `applyTo()`

### 8. CMakeLists.txt
- Add Python 3.10+ requirement (find_package)
- Install `scripts/dsh_wrapper.py` to share/lazycoder/

---

## Key Differences from Hermes Plan

| Aspect | Hermes (ACP) | DeepSeek Harness (JSON-RPC) |
|--------|--------------|----------------------------|
| **Protocol** | ACP over stdio | JSON-RPC over stdio |
| **Process** | `hermes acp` (long-lived) | `dsh --profile sdk-minimal` (SDK-managed lifecycle) |
| **Sandbox** | App-controlled via `AcpAgent` handlers | DSH profile-controlled (`sdk-minimal` = full access) |
| **Tools** | App exposes tools via MCP bridge | DSH bundles tools in profile |
| **Session** | ACP session ID | DSH session_id (persists Bash state); new per turn |
| **Streaming** | ACP text/reasoning/tool deltas | **YES** — `session.event`/`session.status` notifications |
| **Fallback** | Explicitly disabled | Explicitly disabled |

---

## Edge Cases & Failure Modes (NO FALLBACK)

| Scenario | Handling |
|----------|----------|
| `deepseek-harness-sdk` not installed | `failTurn()`: "DeepSeek Harness SDK not installed. Run `pip install deepseek-harness-sdk`." |
| Python 3.10+ not found | `failTurn()`: "Python 3.10+ required for DeepSeek Harness." |
| `dsh` subprocess crashes | `DshEngine::failed` → `failTurn()` |
| JSON-RPC parse error | `failTurn()` with parse error |
| Missing `dshApiKey` | `failTurn()`: "DeepSeek API key required. Set in Settings → Engines." |
| Workspace/dsh_home not writable | `failTurn()` with OS error |

---

## Rollout / Migration

1. **New installs**: Default to `dsh` engine when `baseUrl == "https://chat.lazyconverter.space/v1"`
2. **Existing users**: Auto-migrate sessions on first launch with this endpoint
3. **Settings migration**: `sanitize()` accepts `"dsh"` without reset

---

## Validation Plan

1. **Unit tests**:
   - `DshEngine` starts wrapper, sends initialize, receives OK
   - `sanitize()` accepts `"dsh"` as valid engine
   - Session migration converts old engine sessions

2. **Integration tests** (require `pip install deepseek-harness-sdk`):
   - Initialize → run prompt → receive final_response
   - **Streaming**: textDelta/reasoningDelta emitted incrementally during run
   - **Tool streaming**: toolStarted/toolUpdated/toolFinished emitted during tool execution
   - Session persistence: DSH session (Bash state) persists across turns; app session generates new UUID per turn
   - No fallback on DSH failure

3. **Manual verification**:
   - Start app with `chat.lazyconverter.space` → send prompt → DSH responds with streaming text
   - Observe reasoningDelta stream if model outputs reasoning
   - Observe toolStarted/toolUpdated/toolFinished during file/shell operations
   - Toggle DSH model/API key in Settings → takes effect
   - Kill Python wrapper mid-turn → turn fails (no fallback)
   - Existing opencode session → auto-migrated to DSH on load

---

## Out of Scope

- Custom DSH profile configuration (use `sdk-minimal` / `sdk-preset` only)
- Multi-workspace DSH home sharing
- Telemetry/usage reporting for DSH
- Support for endpoints other than `chat.lazyconverter.space`
- App-level sandbox/permission enforcement for DSH tools

---

## File Change Summary

| File | Changes |
|------|---------|
| `scripts/dsh_wrapper.py` | **NEW** — Python JSON-RPC wrapper for DeepSeekHarness |
| `src/agent/dshengine.h` | **NEW** — C++ QProcess + JSON-RPC client |
| `src/agent/dshengine.cpp` | **NEW** — Implementation |
| `src/core/settings.h` | +7 DSH fields |
| `src/core/settings.cpp` | sanitize, save, applyDefaultHouseModel (default dsh for lazyconverter) |
| `src/agent/agentloop.cpp` | engine selection, runDshEngine, NO FALLBACK |
| `src/core/conversationstore.cpp` | session migration logic on load |
| `src/ui/settingsdialog.h/.cpp` | hide engine selector for lazyconverter, DSH fields |
| `CMakeLists.txt` | find Python, install wrapper script |

---

## Open Questions (Decide Before Implementation)

1. **DSH Home default**: ✅ `~/.lazycoder/dsh` (app-specific, avoids conflicts)
2. **Profile**: ✅ `sdk-minimal` (built-in); `sdk-preset` available if user installs presets
3. **Session persistence**: ✅ New UUID per turn (DSH session independent)
4. **Streaming**: ✅ **ACHIEVABLE** — Protocol supports `session.event` (text/reasoning deltas) and `session.status` (tool updates). Wrapper must forward these as JSON-RPC notifications; `DshEngine` parses and emits signals.
5. **Tool streaming**: ✅ **ACHIEVABLE** — `session.status` notifications include tool call updates; wrapper forwards to `DshEngine` which emits `toolUpdated`.