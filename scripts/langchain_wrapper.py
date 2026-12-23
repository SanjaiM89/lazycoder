#!/usr/bin/env python3
"""LazyHarness JSON-RPC engine for LazyCoder.

Runs the agent loop with streaming, a SQLite checkpointer for conversation
memory, and tools proxied back to the C++ app. The protocol is
newline-delimited JSON-RPC over stdio.

Requests from the app: initialize, run, close.
Notifications from the app: toolCallResult (completes a proxied tool call).
Notifications to the app: textDelta, reasoningDelta, toolCallRequest.
"""
import asyncio
import json
import re
import sys
import threading
import uuid
from pathlib import Path
from typing import Any, Dict, List, Optional

MIN_PYTHON = (3, 10)
IMPORT_ERROR: Optional[str] = None

if sys.version_info < MIN_PYTHON:
    IMPORT_ERROR = (
        "Python 3.10+ required for LazyHarness (found %d.%d). "
        "Install a newer Python, or reinstall LazyCoder to use the bundled runtime."
        % sys.version_info[:2]
    )
else:
    try:
        from langchain_core.messages import AIMessage, HumanMessage, SystemMessage
        from langchain_core.tools import StructuredTool
        try:
            from langchain.agents import create_agent
        except ImportError:  # LazyHarness < 1.0
            from langgraph.prebuilt import create_react_agent as create_agent
        from langgraph.checkpoint.memory import MemorySaver
        from langchain_openai import ChatOpenAI
        from langchain_anthropic import ChatAnthropic
        from langchain_google_genai import ChatGoogleGenerativeAI
        from pydantic import BaseModel, Field, create_model
    except Exception as exc:  # ImportError, or a broken partial install
        IMPORT_ERROR = (
            "The LazyHarness runtime is not installed or is incomplete (%s: %s). "
            "Reinstall LazyCoder (the bundled runtime includes everything), or run "
            "scripts/prepare-langchain-runtime.py in a source checkout."
            % (type(exc).__name__, exc)
        )

_WRITE_LOCK = threading.Lock()
TOOL_TIMEOUT_SECONDS = 600.0


def write_message(message: Dict[str, Any]) -> None:
    with _WRITE_LOCK:
        sys.stdout.write(json.dumps(message) + "\n")
        sys.stdout.flush()


class LangChainWrapper:
    def __init__(self) -> None:
        self.config: Dict[str, Any] = {}
        self.agent = None
        self.llm = None
        self.checkpointer = None
        self._checkpointer_cm = None
        self.tool_futures: Dict[str, asyncio.Future] = {}
        self._run_lock: Optional[asyncio.Lock] = None
        self.closed = False
        self.loop = asyncio.new_event_loop()
        self.thread = threading.Thread(target=self.loop.run_forever, daemon=True)
        self.thread.start()

    # ------------------------------------------------------------- LLM setup
    def _create_llm(self, params: Dict[str, Any]):
        provider = (params.get("provider") or "openai-compatible").strip().lower()
        model = params.get("model") or "gpt-4o-mini"
        api_key = (params.get("api_key") or "").strip()
        base_url = (params.get("base_url") or "").strip() or None
        temperature = float(params.get("temperature", 0.7))
        max_tokens = int(params.get("max_tokens", 4096))
        reasoning_effort = (params.get("reasoning_effort") or "").strip().lower()

        if not api_key:
            # Local OpenAI-compatible servers (Ollama, vLLM, LM Studio) do not
            # need a real key, but the SDK still requires a non-empty value.
            api_key = "not-needed"

        o_series = bool(re.match(r"^(o1|o3|o4|gpt-5)", model, re.IGNORECASE))
        if provider == "anthropic":
            return ChatAnthropic(
                model=model,
                api_key=api_key,
                base_url=base_url,
                temperature=temperature,
                max_tokens=max_tokens,
                streaming=True,
            )
        if provider == "google":
            return ChatGoogleGenerativeAI(
                model=model,
                google_api_key=api_key,
                temperature=temperature,
                max_output_tokens=max_tokens,
                streaming=True,
            )
        kwargs: Dict[str, Any] = {
            "model": model,
            "api_key": api_key,
            "base_url": base_url,
            "temperature": temperature,
            "streaming": True,
        }
        if o_series:
            kwargs["max_completion_tokens"] = max_tokens
            if reasoning_effort in ("low", "medium", "high"):
                kwargs["reasoning_effort"] = reasoning_effort
        else:
            kwargs["max_tokens"] = max_tokens
        # "openai" and "openai-compatible" share the same client; the latter
        # only differs by usually having an explicit base_url.
        return ChatOpenAI(**kwargs)

    # ------------------------------------------------------------- tools
    @staticmethod
    def _json_type(prop: Dict[str, Any]):
        kind = prop.get("type")
        if kind == "string":
            return str
        if kind == "integer":
            return int
        if kind == "number":
            return float
        if kind == "boolean":
            return bool
        if kind == "array":
            return List[Any]
        if kind == "object":
            return Dict[str, Any]
        return Any

    def _schema_to_model(self, tool_name: str, schema: Dict[str, Any]):
        properties = schema.get("properties") or {}
        required = set(schema.get("required") or [])
        fields: Dict[str, Any] = {}
        for key, prop in properties.items():
            if not isinstance(prop, dict):
                prop = {}
            description = prop.get("description", "")
            if prop.get("enum"):
                description = (description + " One of: " + ", ".join(map(str, prop["enum"]))).strip()
            field_type = self._json_type(prop)
            if key in required:
                fields[key] = (field_type, Field(..., description=description))
            else:
                fields[key] = (field_type, Field(default=prop.get("default"), description=description))
        model_name = re.sub(r"[^0-9a-zA-Z_]", "_", tool_name) + "_args"
        return create_model(model_name, **fields)

    def _create_tools(self, specs: List[Dict[str, Any]]):
        tools = []
        for spec in specs:
            if not isinstance(spec, dict):
                continue
            name = str(spec.get("name") or "").strip()
            if not name:
                continue
            description = str(spec.get("description") or name)
            schema = spec.get("parameters") if isinstance(spec.get("parameters"), dict) else {}
            args_model = self._schema_to_model(name, schema)

            async def _run(_name: str = name, **kwargs) -> str:
                return await self._call_tool(_name, kwargs)

            tools.append(
                StructuredTool.from_function(
                    coroutine=_run,
                    name=name,
                    description=description,
                    args_schema=args_model,
                )
            )
        return tools

    async def _call_tool(self, tool_name: str, tool_input: Dict[str, Any]) -> str:
        """Ask the app to execute a tool and wait for its result."""
        tool_id = str(uuid.uuid4())
        future = asyncio.get_running_loop().create_future()
        self.tool_futures[tool_id] = future
        write_message(
            {
                "jsonrpc": "2.0",
                "method": "notification",
                "params": {
                    "type": "toolCallRequest",
                    "data": {"id": tool_id, "name": tool_name, "input": tool_input},
                },
            }
        )
        try:
            return await asyncio.wait_for(future, timeout=TOOL_TIMEOUT_SECONDS)
        except asyncio.TimeoutError:
            return "Error: tool %s timed out after %d seconds" % (tool_name, int(TOOL_TIMEOUT_SECONDS))
        finally:
            self.tool_futures.pop(tool_id, None)

    def resolve_tool_result(self, data: Dict[str, Any]) -> None:
        tool_id = str(data.get("id") or "")
        output = data.get("output")
        output = "" if output is None else str(output)
        failed = bool(data.get("failed"))
        if failed:
            error = str(data.get("error") or "").strip()
            output = "Error: " + (error or output or "tool failed")

        def _resolve() -> None:
            future = self.tool_futures.get(tool_id)
            if future is not None and not future.done():
                future.set_result(output)

        self.loop.call_soon_threadsafe(_resolve)

    # ------------------------------------------------------------- lifecycle
    async def initialize(self, params: Dict[str, Any]) -> Dict[str, Any]:
        if IMPORT_ERROR:
            raise RuntimeError(IMPORT_ERROR)
        self.config = params
        workspace = Path(params.get("workspace") or ".").resolve()
        self.config["workspace"] = str(workspace)

        self.llm = self._create_llm(params)

        tool_specs = params.get("tools") or []
        tools = self._create_tools(tool_specs if isinstance(tool_specs, list) else [])

        checkpointer_dir = Path(
            params.get("checkpointer_dir") or (Path.home() / ".lazycoder" / "langchain")
        )
        checkpointer_dir.mkdir(parents=True, exist_ok=True)
        db_path = checkpointer_dir / "checkpoints.sqlite"
        try:
            from langgraph.checkpoint.sqlite.aio import AsyncSqliteSaver

            self._checkpointer_cm = AsyncSqliteSaver.from_conn_string(str(db_path))
            self.checkpointer = await self._checkpointer_cm.__aenter__()
        except Exception:
            # Persistence is best-effort: the engine still works with
            # in-memory checkpoints when the SQLite package is unavailable.
            self.checkpointer = MemorySaver()

        self.agent = create_agent(self.llm, tools, checkpointer=self.checkpointer)
        self._run_lock = asyncio.Lock()
        return {"status": "ok"}

    @staticmethod
    def _extract_chunk(chunk: Any):
        """Return (text, reasoning) for a streamed model chunk."""
        content = getattr(chunk, "content", "")
        text_parts: List[str] = []
        reasoning_parts: List[str] = []
        if isinstance(content, str):
            text_parts.append(content)
        elif isinstance(content, list):
            for block in content:
                if isinstance(block, str):
                    text_parts.append(block)
                    continue
                if not isinstance(block, dict):
                    continue
                block_type = block.get("type")
                if block_type in ("text", "text_delta"):
                    text_parts.append(block.get("text") or "")
                elif block_type in ("thinking", "reasoning"):
                    reasoning_parts.append(block.get("thinking") or block.get("reasoning") or "")
        extra = getattr(chunk, "additional_kwargs", None) or {}
        if isinstance(extra, dict):
            reasoning_parts.append(extra.get("reasoning_content") or "")
            reasoning_parts.append(extra.get("reasoning") or "")
        return "".join(text_parts), "".join(reasoning_parts)

    def _build_messages(self, prompt: str, system_prompt: str,
                        history: List[Dict[str, Any]], has_checkpoint: bool):
        messages = []
        if system_prompt:
            messages.append(SystemMessage(content=system_prompt))
        if not has_checkpoint:
            for entry in history or []:
                if not isinstance(entry, dict):
                    continue
                content = entry.get("content")
                if not isinstance(content, str) or not content:
                    continue
                role = entry.get("role")
                if role == "assistant":
                    messages.append(AIMessage(content=content))
                elif role == "user":
                    messages.append(HumanMessage(content=content))
        messages.append(HumanMessage(content=prompt))
        return messages

    async def run(self, params: Dict[str, Any]) -> Dict[str, Any]:
        if self.agent is None:
            raise RuntimeError("LazyHarness engine is not initialized")
        prompt = params.get("prompt") or ""
        session_id = params.get("session_id") or "default"
        system_prompt = params.get("system_prompt") or self.config.get("system_prompt") or ""
        history = params.get("history") or []
        config = {"configurable": {"thread_id": session_id}}

        async with self._run_lock:
            has_checkpoint = False
            try:
                state = await self.agent.aget_state(config)
                has_checkpoint = bool(state and state.values and state.values.get("messages"))
            except Exception:
                has_checkpoint = False

            messages = self._build_messages(prompt, system_prompt, history, has_checkpoint)
            final_parts: List[str] = []
            async for event in self.agent.astream_events(
                {"messages": messages}, config=config, version="v2"
            ):
                if event.get("event") != "on_chat_model_stream":
                    continue
                chunk = (event.get("data") or {}).get("chunk")
                if chunk is None:
                    continue
                text, reasoning = self._extract_chunk(chunk)
                if text:
                    final_parts.append(text)
                    write_message(
                        {
                            "jsonrpc": "2.0",
                            "method": "notification",
                            "params": {"type": "textDelta", "data": {"delta": text}},
                        }
                    )
                if reasoning:
                    write_message(
                        {
                            "jsonrpc": "2.0",
                            "method": "notification",
                            "params": {"type": "reasoningDelta", "data": {"delta": reasoning}},
                        }
                    )

        return {"final_response": "".join(final_parts), "session_id": session_id}

    async def close(self) -> Dict[str, Any]:
        self.closed = True
        if self._checkpointer_cm is not None:
            try:
                await self._checkpointer_cm.__aexit__(None, None, None)
            except Exception:
                pass
            self._checkpointer_cm = None
        return {"status": "ok"}

    # ------------------------------------------------------------- dispatch
    def submit(self, coroutine, message_id: Any) -> None:
        async def runner() -> None:
            try:
                result = await coroutine
                if message_id is not None:
                    write_message({"jsonrpc": "2.0", "id": message_id, "result": result})
            except Exception as exc:
                if message_id is not None:
                    write_message(
                        {
                            "jsonrpc": "2.0",
                            "id": message_id,
                            "error": {"code": -32000, "message": str(exc)},
                        }
                    )

        asyncio.run_coroutine_threadsafe(runner(), self.loop)

    def handle_notification(self, message: Dict[str, Any]) -> None:
        params = message.get("params") or {}
        if params.get("type") == "toolCallResult":
            data = params.get("data") or {}
            if isinstance(data, dict):
                self.resolve_tool_result(data)

    def process_stdin(self) -> None:
        for line in sys.stdin:
            line = line.strip()
            if not line:
                continue
            try:
                message = json.loads(line)
            except json.JSONDecodeError:
                continue
            if not isinstance(message, dict):
                continue
            method = message.get("method")
            message_id = message.get("id")
            params = message.get("params") or {}
            if not isinstance(params, dict):
                params = {}
            if method == "notification":
                self.handle_notification(message)
                continue
            if method == "initialize":
                self.submit(self.initialize(params), message_id)
            elif method == "run":
                self.submit(self.run(params), message_id)
            elif method == "close":
                self.submit(self.close(), message_id)
            elif message_id is not None:
                write_message(
                    {
                        "jsonrpc": "2.0",
                        "id": message_id,
                        "error": {"code": -32601, "message": "Unknown method: %s" % method},
                    }
                )


def main() -> None:
    LangChainWrapper().process_stdin()


if __name__ == "__main__":
    main()
