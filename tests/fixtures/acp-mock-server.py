#!/usr/bin/env python3
"""Mock ACP agent for tests: speaks just enough JSON-RPC to drive AcpAgent.

Flow: initialize -> session/new -> session/prompt, during which the mock
asks the client to read a file, write a file, grant a permission, and run a
terminal command, then streams text/thinking/tool updates and settles.
"""
import json
import sys


def send(obj):
    sys.stdout.write(json.dumps(obj) + "\n")
    sys.stdout.flush()


def read_line():
    line = sys.stdin.readline()
    if not line:
        sys.exit(0)
    return json.loads(line)


def main():
    import os
    workspace = os.environ.get("MOCK_ACP_WORKSPACE") or "/tmp"
    record_env = os.environ.get("MOCK_ACP_RECORD_ENV")
    if record_env:
        with open(record_env, "w") as handle:
            handle.write(os.environ.get("OPENCODE_CONFIG_CONTENT", ""))
    next_id = 100

    def client_request(method, params):
        nonlocal next_id
        next_id += 1
        send({"jsonrpc": "2.0", "id": next_id, "method": method, "params": params})
        while True:
            msg = read_line()
            if "method" not in msg and "result" in msg:
                return msg.get("result") or {}
            if "method" not in msg and "error" in msg:
                raise RuntimeError(str(msg["error"]))

    while True:
        msg = read_line()
        method = msg.get("method")
        mid = msg.get("id")
        if method == "initialize":
            send({"jsonrpc": "2.0", "id": mid, "result": {
                "protocolVersion": 1,
                "agentInfo": {"name": "mock-acp", "version": "1.0"},
            }})
        elif method == "session/load":
            if os.environ.get("MOCK_ACP_LOAD_FAIL"):
                send({"jsonrpc": "2.0", "id": mid,
                      "error": {"code": -32000, "message": "session not found"}})
            else:
                send({"jsonrpc": "2.0", "id": mid, "result": {}})
        elif method == "session/new":
            send({"jsonrpc": "2.0", "id": mid, "result": {
                "sessionId": "sess-1",
                "configOptions": [{"id": "model", "name": "Model", "currentValue": "mock/model"}],
            }})
        elif method == "session/set_config_option":
            send({"jsonrpc": "2.0", "id": mid, "result": {}})
        elif method == "session/prompt":
            sid = msg["params"]["sessionId"]

            def notify(update):
                send({"jsonrpc": "2.0", "method": "session/update",
                      "params": {"sessionId": sid, "update": update}})

            prompt_items = msg["params"].get("prompt") or []
            prompt_text = "".join(item.get("text", "") for item in prompt_items
                                  if isinstance(item, dict))
            if prompt_text.strip() == "/compact":
                notify({"sessionUpdate": "session_info_update",
                        "_meta": {"opencode/compaction": {"status": "completed", "summary": "condensed"}}})
                send({"jsonrpc": "2.0", "id": mid, "result": {"stopReason": "end_turn"}})
                continue
            if os.environ.get("MOCK_ACP_BG_TERMINAL"):
                # Leave a terminal running after the prompt settles (background
                # bash parity): the host must keep it alive after the turn.
                client_request("terminal/create", {
                    "command": "/bin/sh",
                    "args": ["-c", "echo bg-line; sleep 30"],
                    "cwd": workspace,
                })
            # fs/read_text_file round-trip
            read_result = client_request("fs/read_text_file", {"path": workspace + "/hello.txt"})
            assert read_result.get("content", "").startswith("hello"), read_result
            # fs/write_text_file round-trip
            client_request("fs/write_text_file", {
                "path": workspace + "/written.txt",
                "content": "written by mock\n",
            })
            # permission round-trip
            tool_call = {"toolCallId": "call_write", "title": "Write file", "kind": "edit"}
            if os.environ.get("MOCK_ACP_PERMISSION_DIFF"):
                tool_call["rawInput"] = {"filePath": workspace + "/written.txt",
                                         "content": "written by mock\n"}
                tool_call["content"] = [{"type": "diff", "path": workspace + "/written.txt",
                                         "oldText": "", "newText": "written by mock\n"}]
            perm = client_request("session/request_permission", {
                "sessionId": sid,
                "toolCall": tool_call,
                "options": [
                    {"optionId": "reject-once", "kind": "reject_once", "name": "Reject"},
                    {"optionId": "allow-once", "kind": "allow_once", "name": "Allow once"},
                ],
            })
            assert perm.get("outcome", {}).get("outcome") == "selected", perm
            assert perm.get("outcome", {}).get("optionId") == "allow-once", perm
            if os.environ.get("MOCK_ACP_PERMISSION_DIFF"):
                # OpenCode's write tool finishes with text only; the diff was
                # only present on the permission ask.
                notify({"sessionUpdate": "tool_call_update", "toolCallId": "call_write",
                        "title": "Write file", "kind": "edit", "status": "completed",
                        "content": [{"type": "content",
                                     "content": {"type": "text", "text": "Wrote file"}}]})
            # terminal round-trip
            term = client_request("terminal/create", {
                "command": "echo",
                "args": ["from-terminal"],
                "cwd": workspace,
            })
            terminal_id = term["terminalId"]
            exits = client_request("terminal/wait_for_exit", {"terminalId": terminal_id})
            assert exits.get("exitCode") == 0, exits
            out = client_request("terminal/output", {"terminalId": terminal_id})
            assert "from-terminal" in out.get("output", ""), out
            client_request("terminal/release", {"terminalId": terminal_id})

            notify({"sessionUpdate": "agent_thought_chunk",
                    "content": {"type": "text", "text": "thinking aloud "}})
            notify({"sessionUpdate": "tool_call", "toolCallId": "call_1",
                    "title": "Read file", "kind": "read", "status": "pending",
                    "rawInput": {"path": "hello.txt"}})
            notify({"sessionUpdate": "tool_call", "toolCallId": "call_1",
                    "title": "Read file", "kind": "read", "status": "completed",
                    "rawInput": {"path": "hello.txt"},
                    "rawOutput": {"output": "hello from file\n"}})
            if os.environ.get("MOCK_ACP_MCP_TOOL"):
                notify({"sessionUpdate": "tool_call", "toolCallId": "call_lazycoder",
                        "name": "lazycoder_preview_screenshot",
                        "title": "lazycoder_preview_screenshot", "kind": "other",
                        "status": "pending", "rawInput": {}})
                notify({"sessionUpdate": "tool_call_update", "toolCallId": "call_lazycoder",
                        "status": "completed", "content": [
                            {"type": "content", "content": {
                                "type": "text",
                                "text": "{\"screenshotPath\": \"/tmp/shot.png\", \"width\": 10}"}},
                            {"type": "content", "content": {
                                "type": "image", "mimeType": "image/png", "data": ""}},
                        ]})
            notify({"sessionUpdate": "retry", "attempt": 2, "message": "HTTP 429", "delayMs": 1200})
            notify({"sessionUpdate": "agent_message_chunk",
                    "content": {"type": "text", "text": "Hello "}})
            notify({"sessionUpdate": "agent_message_chunk",
                    "content": {"type": "text", "text": "world"}})
            send({"jsonrpc": "2.0", "id": mid, "result": {"stopReason": "end_turn"}})
        elif method == "session/cancel":
            pass
        else:
            send({"jsonrpc": "2.0", "id": mid,
                  "error": {"code": -32601, "message": f"mock: unhandled {method}"}})


if __name__ == "__main__":
    main()
