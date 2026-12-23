# LangChain Agentic SDK Integration Plan

## Goal
Replace the built-in `ChatClient` with **LangChain Python SDK** as the primary agentic engine for all endpoints/models **except**:
- **OpenCode models** → use existing OpenCode engine (ACP/CLI)
- **Antigravity models** → use existing Antigravity engine (ACP/CLI)

LangChain runs as a Python subprocess via JSON-RPC over stdio, providing ReAct agent with tools, memory, streaming, and flexible LLM provider support.

## Architecture Decision
- **Protocol**: JSON-RPC over stdio (Python wrapper spawns LangChain agent)
- **Integration point**: New `LangChainEngine` class in `src/agent/langchainengine.h/cpp` — replaces `ChatClient` for most cases
- **Engine selection logic**:
  - If model starts with `opencode/` → OpenCode engine
  - If model starts with `antigravity/` or `gemini` → Antigravity engine
  - Otherwise → LangChain engine (default)
- **Transparency**: Default `agentEngine = "langchain"`; no UI exposing LangChain internals
- **No fallback**: LangChain failure = turn failure

## Required Changes

### 1. Python LangChain Wrapper (`scripts/langchain_wrapper.py`)
New Python script that:
- Uses `langchain` + `langgraph` for ReAct agent with streaming
- Accepts JSON commands over stdin, outputs JSON over stdout
- Manages single LangChain agent per workspace
- Methods: `initialize`, `run`, `close`
- **Streaming**: Uses LangChain's `astream_events` / `astream_log` for token-by-token and tool call streaming
- **Tools**: Exposes app's tools via LangChain tool definitions (file read/write, shell, MCP tools)
- **Session**: LangGraph checkpointing for conversation persistence

```python
#!/usr/bin/env python3
import sys
import json
import os
import uuid
import asyncio
import queue
import threading
from pathlib import Path
from typing import AsyncGenerator

# LangChain imports
from langchain_core.messages import HumanMessage, AIMessage, SystemMessage, ToolMessage
from langchain_core.tools import BaseTool, tool
from langchain_core.runnables import RunnableConfig
from langgraph.prebuilt import create_react_agent
from langgraph.checkpoint.memory import MemorySaver
from langchain_openai import ChatOpenAI
from langchain_anthropic import ChatAnthropic
from langchain_google_genai import ChatGoogleGenerativeAI

class LangChainWrapper:
    def __init__(self):
        self.agent = None
        self.config = None
        self.checkpointer = MemorySaver()
        self.running = False
        self.loop = None
        self.thread = None
        self.notification_queue = queue.Queue()

    def _create_llm(self, params):
        provider = params.get("provider", "openai")
        model = params.get("model", "gpt-4o-mini")
        api_key = params.get("api_key")
        base_url = params.get("base_url")
        temperature = params.get("temperature", 0.7)
        max_tokens = params.get("max_tokens", 4096)
        
        if provider == "openai":
            return ChatOpenAI(
                model=model,
                api_key=api_key,
                base_url=base_url,
                temperature=temperature,
                max_tokens=max_tokens,
                streaming=True,
            )
        elif provider == "anthropic":
            return ChatAnthropic(
                model=model,
                api_key=api_key,
                base_url=base_url,
                temperature=temperature,
                max_tokens=max_tokens,
                streaming=True,
            )
        elif provider == "google":
            return ChatGoogleGenerativeAI(
                model=model,
                google_api_key=api_key,
                temperature=temperature,
                max_output_tokens=max_tokens,
                streaming=True,
            )
        else:
            # Default to OpenAI-compatible
            return ChatOpenAI(
                model=model,
                api_key=api_key,
                base_url=base_url,
                temperature=temperature,
                max_tokens=max_tokens,
                streaming=True,
            )

    def _create_tools(self, params):
        """Create LangChain tools that proxy to app's tool system."""
        # Tools will be called via JSON-RPC back to C++ app
        # For now, define tool schemas; actual execution happens in C++
        from langchain_core.tools import StructuredTool
        from pydantic import BaseModel, Field
        
        class ReadFileInput(BaseModel):
            path: str = Field(description="File path to read")
        
        class WriteFileInput(BaseModel):
            path: str = Field(description="File path to write")
            content: str = Field(description="Content to write")
        
        class RunCommandInput(BaseModel):
            command: str = Field(description="Shell command to run")
            cwd: str = Field(default="", description="Working directory")
        
        # These tools send tool calls back to C++ via notifications
        # Actual execution happens in AgentLoop
        tools = [
            StructuredTool.from_function(
                func=lambda path: self._proxy_tool_call("read_file", {"path": path}),
                name="read_file",
                description="Read a file from the workspace",
                args_schema=ReadFileInput,
            ),
            StructuredTool.from_function(
                func=lambda path, content: self._proxy_tool_call("write_file", {"path": path, "content": content}),
                name="write_file",
                description="Write a file to the workspace",
                args_schema=WriteFileInput,
            ),
            StructuredTool.from_function(
                func=lambda command, cwd="": self._proxy_tool_call("run_command", {"command": command, "cwd": cwd}),
                name="run_command",
                description="Run a shell command in the workspace",
                args_schema=RunCommandInput,
            ),
        ]
        return tools

    def _proxy_tool_call(self, tool_name, tool_input):
        """Emit tool call notification for C++ to execute."""
        tool_id = str(uuid.uuid4())
        notification = {
            "jsonrpc": "2.0",
            "method": "notification",
            "params": {"type": "toolCallRequest", "data": {"id": tool_id, "name": tool_name, "input": tool_input}}
        }
        print(json.dumps(notification), flush=True)
        
        # Wait for tool result from C++ (blocking)
        # In practice, we'd use async/await with a future
        # For simplicity, this is a placeholder
        return f"Tool {tool_name} queued for execution"

    def initialize(self, params):
        self.config = params
        workspace = Path(params["workspace"]).resolve()
        
        # Set up LLM
        llm = self._create_llm(params)
        
        # Create tools
        tools = self._create_tools(params)
        
        # Create ReAct agent with LangGraph
        self.agent = create_react_agent(
            model=llm,
            tools=tools,
            checkpointer=self.checkpointer,
        )
        
        self.running = True
        return {"status": "ok"}

    def run(self, params):
        prompt = params["prompt"]
        session_id = params.get("session_id", str(uuid.uuid4()))
        
        # Run agent with streaming
        config = RunnableConfig(configurable={"thread_id": session_id})
        
        # Use astream_events for streaming
        async def run_stream():
            final_response = ""
            async for event in self.agent.astream_events(
                {"messages": [HumanMessage(content=prompt)]},
                config=config,
                version="v1",
            ):
                kind = event["event"]
                
                if kind == "on_chat_model_stream":
                    # Token streaming
                    chunk = event["data"]["chunk"]
                    if hasattr(chunk, "content") and chunk.content:
                        delta = chunk.content
                        final_response += delta
                        self._emit_notification("textDelta", {"delta": delta})
                
                elif kind == "on_tool_start":
                    # Tool started
                    tool_name = event["name"]
                    tool_input = event["data"].get("input", {})
                    tool_id = str(uuid.uuid4())
                    self._emit_notification("toolStarted", {"id": tool_id, "name": tool_name, "input": tool_input})
                
                elif kind == "on_tool_end":
                    # Tool finished
                    tool_name = event["name"]
                    tool_output = event["data"].get("output", "")
                    tool_id = str(uuid.uuid4())  # Would need to track from start
                    self._emit_notification("toolFinished", {"id": tool_id, "output": str(tool_output), "failed": False, "extra": {}})
                
                elif kind == "on_chain_end" and event["name"] == "agent":
                    # Agent finished
                    break
            
            return {"final_response": final_response, "session_id": session_id}
        
        # Run async in thread
        return asyncio.run(run_stream())

    def _emit_notification(self, event_type, data):
        notification = {
            "jsonrpc": "2.0",
            "method": "notification",
            "params": {"type": event_type, "data": data}
        }
        print(json.dumps(notification), flush=True)

    def close(self):
        self.running = False
        return {"status": "ok"}

def main():
    wrapper = LangChainWrapper()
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

### 2. LangChainEngine C++ Class (`src/agent/langchainengine.h`, `langchainengine.cpp`)
New Qt class that:
- Spawns `python3 scripts/langchain_wrapper.py` as QProcess
- Communicates via newline-delimited JSON-RPC
- **Streaming**: Parses custom `notification` method for `textDelta`, `reasoningDelta`, `toolCallRequest`, `toolStarted`, `toolUpdated`, `toolFinished`
- Emits signals matching `ChatClient`/`AcpAgent`
- Handles tool execution requests from Python (proxies to app's tool system via MCP bridge)

### 3. Settings (`src/core/settings.h`, `settings.cpp`)
- Add `langchain` to valid `agentEngine` values in `sanitize()`
- Add LangChain-specific fields:
  ```cpp
  QString langchainProvider;       // "openai", "anthropic", "google", "openai-compatible"
  QString langchainModel;          // Model name
  QString langchainApiKey;         // API key (secrets.json)
  QString langchainBaseUrl;        // Base URL override
  double langchainTemperature = 0.7;
  int langchainMaxTokens = 4096;
  ```
- Update `applyDefaultHouseModel()`: default `agentEngine = "langchain"` for non-opencode/antigravity models
- Persist `langchainApiKey` to secrets.json

### 4. Engine Selection Logic (`src/agent/agentloop.cpp`)
In `beginTurn()`:
```cpp
const QString model = turn->model.model;
if (model.startsWith("opencode/")) {
    settings_->agentEngine = "opencode";
    runExternalEngine(turn, *session);
} else if (model.startsWith("antigravity/") || model.startsWith("gemini")) {
    settings_->agentEngine = "antigravity";
    runExternalEngine(turn, *session);
} else {
    settings_->agentEngine = "langchain";
    runLangChainEngine(turn, *session);
}
```

### 5. AgentLoop - runLangChainEngine (`src/agent/agentloop.cpp`)
- Creates `LangChainEngine` with config from settings
- Connects streaming signals (textDelta, reasoningDelta, toolStarted/Updated/Finished)
- Handles `toolCallRequest` notifications by executing tools via MCP bridge/app tool system
- On `finished`: `finalizeTurn(turn)`
- On `failed`: `failTurn(turn, message, aborted)`
- **NO FALLBACK**

### 6. Session Migration (`src/core/conversationstore.cpp`)
- On load: migrate sessions from old engines to appropriate engine based on model
- Preserve messages/workspace/extra

### 7. Tool Execution Bridge
- When Python wrapper emits `toolCallRequest`, C++ executes tool via existing `executeBridgeTool` / `ToolRegistry`
- Returns result back to Python via stdin (requires bidirectional communication)

### 8. UI (`src/ui/settingsdialog.cpp`)
- Add `langchain` to engine cards (shown as default)
- Show LangChain fields when engine is langchain (provider, model, API key, temperature, max tokens, base URL)
- Hide engine selector for opencode/antigravity models (they force their engines)

### 9. CMakeLists.txt
- Add Python 3.10+ requirement
- Install `scripts/langchain_wrapper.py` to share/lazycoder/

## Key Differences from DSH Plan

| Aspect | DSH | LangChain |
|--------|-----|-----------|
| **Agent Framework** | DeepSeek Harness (fixed) | LangChain + LangGraph (flexible) |
| **LLM Providers** | DeepSeek only | OpenAI, Anthropic, Google, OpenAI-compatible, local |
| **Tools** | DSH profile tools | App's tools via proxy |
| **Memory** | DSH Bash state | LangGraph checkpointer (SQLite/Memory) |
| **Streaming** | `session.event` | `astream_events` (standard LangChain) |

## Edge Cases & Failure Modes (NO FALLBACK)

| Scenario | Handling |
|----------|----------|
| `langchain`/`langgraph` not installed | `failTurn()`: "LangChain not installed. Run `pip install langchain langgraph langchain-openai langchain-anthropic langchain-google-genai`." |
| Python 3.10+ not found | `failTurn()`: "Python 3.10+ required for LangChain." |
| Wrapper subprocess crashes | `LangChainEngine::failed` → `failTurn()` |
| JSON-RPC parse error | `failTurn()` with parse error |
| Missing `langchainApiKey` | `failTurn()`: "API key required. Set in Settings → Engines." |
| Tool execution fails | Tool result with `failed=true` sent back to Python |

## Rollout / Migration

1. **New installs**: Default to `langchain` engine (except opencode/antigravity models)
2. **Existing users**: Auto-migrate sessions on first launch
3. **Settings migration**: `sanitize()` accepts `"langchain"` without reset

## Validation Plan

1. **Unit tests**:
   - `LangChainEngine` starts wrapper, sends initialize, receives OK
   - `sanitize()` accepts `"langchain"` as valid engine
   - Engine selection logic routes correctly

2. **Integration tests** (require `pip install langchain langgraph ...`):
   - Initialize → run prompt → receive final_response
   - **Streaming**: textDelta emitted incrementally
   - **Tool calls**: toolCallRequest → C++ executes → result returned
   - OpenCode model → uses OpenCode engine
   - Antigravity model → uses Antigravity engine
   - Other models → uses LangChain engine

3. **Manual verification**:
   - Start app with OpenAI model → LangChain responds with streaming
   - Switch to OpenCode model → OpenCode engine used
   - Switch to Antigravity model → Antigravity engine used
   - Tool calls (file read/write, shell) work end-to-end
   - Kill Python wrapper mid-turn → turn fails (no fallback)

## Out of Scope

- Custom LangChain agent configurations (use ReAct via LangGraph only)
- Advanced memory (vector stores, custom checkpointers)
- Telemetry/usage reporting for LangChain
- Multi-agent LangGraph workflows (swarm handled separately)
- App-level sandbox for LangChain tools (tools run via app's existing system)

## File Change Summary

| File | Changes |
|------|---------|
| `scripts/langchain_wrapper.py` | **NEW** — Python JSON-RPC wrapper for LangChain |
| `src/agent/langchainengine.h` | **NEW** — C++ QProcess + JSON-RPC client |
| `src/agent/langchainengine.cpp` | **NEW** — Implementation |
| `src/core/settings.h` | +6 LangChain fields |
| `src/core/settings.cpp` | sanitize, save, applyDefaultHouseModel |
| `src/agent/agentloop.cpp` | engine selection, runLangChainEngine, NO FALLBACK |
| `src/core/conversationstore.cpp` | session migration logic |
| `src/ui/settingsdialog.h/.cpp` | LangChain fields, engine selector logic |
| `CMakeLists.txt` | find Python, install wrapper script |

## Open Questions (Resolved with Recommended Defaults)

1. **Bidirectional tool execution**: Python emits `toolCallRequest` → C++ executes → return result via **JSON-RPC response on same connection**
   - Python wrapper uses `asyncio.Queue` per tool call ID; C++ sends result back as JSON-RPC response to the notification's implicit request ID
   - Simpler alternative: Python makes a blocking JSON-RPC request `tool/execute` instead of notification; C++ responds with result

2. **Memory/checkpointing**: ✅ **Use `SqliteSaver`** (persistent) at `~/.lazycoder/langchain/checkpoints.sqlite`
   - Survives restarts, enables conversation history across sessions
   - `MemorySaver` only for ephemeral/incognito modes

3. **Provider defaults**: ✅ **Default to "openai-compatible"** for maximum flexibility
   - Works with OpenAI, DeepSeek, Groq, Together, OpenRouter, Ollama, vLLM, LM Studio
   - Users can override to "anthropic" or "google" in Settings

4. **System prompt injection**: ✅ **Pass via `initialize()` params** → prepend as `SystemMessage` in agent's message history
   - App already builds system prompt in `systemPrompt()` / `btwContextPreamble()`
   - Include AGENTS.md, workspace rules, tool descriptions

5. **Reasoning effort**: ✅ **Map to provider-specific params**:
   - OpenAI: `max_completion_tokens` + `reasoning_effort` (o1 models)
   - Anthropic: `thinking` budget tokens
   - Others: map to `max_tokens` (high=larger, low=smaller) + temperature adjustment