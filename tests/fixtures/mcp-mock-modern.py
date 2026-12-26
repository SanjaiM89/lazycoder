#!/usr/bin/env python3
"""MCP stdio mock server for Phase 2 tests.

Modes:
  modern  - stateless 2026-07-28: server/discover, _meta on every request,
            paginated tools/resources/templates/prompts, structured content,
            multi-image results, progress, logging, list changes, legacy
            elicitation, multi-round-trip input_required, cancellation.
  legacy  - rejects server/discover, rejects 2025-11-25 and 2025-06-18 during
            initialize, accepts 2025-03-26 and checks notifications/initialized.
"""
import base64
import json
import sys

MODE = sys.argv[1] if len(sys.argv) > 1 else "modern"

PNG_BYTES = bytes.fromhex("89504e470d0a1a0a")
JPG_BYTES = b"\xff\xd8\xff\xe0mockjpeg"

proto = {
    "initialize_seen": False,
    "initialize_offered": [],
    "discover_seen": False,
    "missing_meta": 0,
    "initialized_count": 0,
}
state = {
    "awaiting_elicitation": None,  # pending tools/call id
    "slow_id": None,
    "cancelled": [],
    "pending": {},
}


def send(obj):
    sys.stdout.write(json.dumps(obj, separators=(",", ":")) + "\n")
    sys.stdout.flush()


def result(req_id, value):
    send({"jsonrpc": "2.0", "id": req_id, "result": value})


def error(req_id, code, message):
    send({"jsonrpc": "2.0", "id": req_id, "error": {"code": code, "message": message}})


def text_result(req_id, text):
    result(req_id, {"content": [{"type": "text", "text": text}]})


def tool_list(cursor):
    first = [
        {"name": "echo", "title": "Echo", "description": "Echo text",
         "inputSchema": {"type": "object", "properties": {"text": {"type": "string"}}}},
        {"name": "foo.bar", "description": "Dotted name tool",
         "inputSchema": {"type": "object", "properties": {}}},
    ]
    second = [
        {"name": "foo_bar", "description": "Underscore name tool",
         "inputSchema": {"type": "object", "properties": {}}},
        {"name": "notify_changed", "description": "Emit tools list changed",
         "inputSchema": {"type": "object", "properties": {}}},
        {"name": "log", "description": "Emit a log message",
         "inputSchema": {"type": "object", "properties": {}}},
        {"name": "progress", "description": "Report progress",
         "inputSchema": {"type": "object", "properties": {}}},
        {"name": "ask", "description": "Ask via elicitation",
         "inputSchema": {"type": "object", "properties": {}}},
        {"name": "mrtr", "description": "Multi-round-trip input",
         "inputSchema": {"type": "object", "properties": {}}},
        {"name": "slow", "description": "Wait until cancelled",
         "inputSchema": {"type": "object", "properties": {}}},
        {"name": "was_cancelled", "description": "Report cancellation state",
         "inputSchema": {"type": "object", "properties": {}}},
        {"name": "protocol_info", "description": "Report protocol details",
         "inputSchema": {"type": "object", "properties": {}}},
    ]
    if cursor == "p2":
        return second, ""
    return first, "p2"


def handle_modern(msg):
    method = msg.get("method")
    req_id = msg.get("id")
    params = msg.get("params") or {}
    meta = params.get("_meta") or {}
    if method == "notifications/initialized":
        proto["initialized_count"] += 1
        return
    if method == "initialize":
        proto["initialize_seen"] = True
    if method == "notifications/cancelled":
        cancelled_id = params.get("requestId")
        state["cancelled"].append(cancelled_id)
        if state["pending"].get(cancelled_id) == "slow":
            state["slow_id"] = None
        return
    if method is None:
        # Response to a server-initiated legacy request (elicitation/create).
        if req_id == 77 and state["awaiting_elicitation"] is not None:
            pending_id = state["awaiting_elicitation"]
            state["awaiting_elicitation"] = None
            if "error" in msg:
                text_result(pending_id, "elicitation-error")
            else:
                action = (msg.get("result") or {}).get("action", "")
                content = (msg.get("result") or {}).get("content") or {}
                text_result(pending_id, "action=%s name=%s" % (action, content.get("name", "")))
        return
    if req_id is None:
        return
    if method != "server/discover":
        # Modern stateless requests must carry the protocol version in _meta.
        if meta.get("io.modelcontextprotocol/protocolVersion") != "2026-07-28":
            proto["missing_meta"] += 1
    if method == "server/discover":
        proto["discover_seen"] = True
        result(req_id, {
            "protocolVersion": "2026-07-28",
            "capabilities": {"tools": {}, "resources": {}, "prompts": {}},
            "serverInfo": {"name": "mock-modern", "version": "1"},
        })
    elif method == "tools/list":
        tools, next_cursor = tool_list(params.get("cursor", ""))
        payload = {"tools": tools}
        if next_cursor:
            payload["nextCursor"] = next_cursor
        result(req_id, payload)
    elif method == "resources/list":
        if params.get("cursor") == "r2":
            result(req_id, {"resources": [
                {"uri": "file:///c", "name": "c", "mimeType": "text/plain"}]})
        else:
            result(req_id, {"resources": [
                {"uri": "file:///a", "name": "a", "title": "A", "mimeType": "text/plain"},
                {"uri": "file:///b", "name": "b"}], "nextCursor": "r2"})
    elif method == "resources/templates/list":
        if params.get("cursor") == "t2":
            result(req_id, {"resourceTemplates": [
                {"uriTemplate": "db://{table}", "name": "db"}]})
        else:
            result(req_id, {"resourceTemplates": [
                {"uriTemplate": "file:///{path}", "name": "files", "mimeType": "text/plain"}],
                "nextCursor": "t2"})
    elif method == "resources/read":
        uri = params.get("uri", "")
        if uri == "file:///a":
            result(req_id, {"contents": [
                {"uri": uri, "mimeType": "text/plain", "text": "alpha"},
                {"uri": uri, "blob": base64.b64encode(b"bin").decode("ascii")}]})
        else:
            result(req_id, {"contents": [
                {"uri": uri, "mimeType": "application/octet-stream",
                 "blob": base64.b64encode(b"blob-data").decode("ascii")}]})
    elif method == "prompts/list":
        if params.get("cursor") == "rp2":
            result(req_id, {"prompts": [{"name": "greet", "description": "Greet"}]})
        else:
            result(req_id, {"prompts": [
                {"name": "summarize", "description": "Summarize text",
                 "arguments": [{"name": "text", "required": True,
                                "description": "Text to summarize"}]}],
                "nextCursor": "rp2"})
    elif method == "prompts/get":
        name = params.get("name", "")
        args = params.get("arguments") or {}
        result(req_id, {
            "description": "Prompt " + name,
            "messages": [{"role": "user",
                          "content": {"type": "text", "text": str(args.get("text", ""))}}],
        })
    elif method == "subscriptions/listen":
        result(req_id, {})
    elif method == "tools/call":
        tool = params.get("name")
        args = params.get("arguments") or {}
        if tool == "echo":
            if args.get("progress"):
                token = meta.get("progressToken")
                send({"jsonrpc": "2.0", "method": "notifications/progress",
                      "params": {"progressToken": token, "progress": 50, "total": 100,
                                 "message": "half"}})
            result(req_id, {
                "content": [
                    {"type": "text", "text": "pong"},
                    {"type": "image", "mimeType": "image/png",
                     "data": base64.b64encode(PNG_BYTES).decode("ascii")},
                    {"type": "image", "mimeType": "image/jpeg",
                     "data": base64.b64encode(JPG_BYTES).decode("ascii")},
                    {"type": "resource", "resource": {
                        "uri": "file:///r", "mimeType": "text/plain", "text": "res-text"}},
                    {"type": "resource_link", "uri": "https://example.test/x",
                     "name": "doc", "title": "Doc"},
                ],
                "structuredContent": {"echoed": args.get("text", ""), "count": 42},
            })
        elif tool == "protocol_info":
            text_result(req_id, json.dumps({
                "initializeSeen": proto["initialize_seen"],
                "discoverSeen": proto["discover_seen"],
                "missingMeta": proto["missing_meta"],
                "initializedCount": proto["initialized_count"],
            }, separators=(",", ":")))
        elif tool == "notify_changed":
            send({"jsonrpc": "2.0",
                  "method": "notifications/tools/list_changed"})
            text_result(req_id, "notified")
        elif tool == "log":
            send({"jsonrpc": "2.0", "method": "notifications/message",
                  "params": {"level": "info", "data": "hello-log"}})
            text_result(req_id, "logged")
        elif tool == "progress":
            token = meta.get("progressToken")
            send({"jsonrpc": "2.0", "method": "notifications/progress",
                  "params": {"progressToken": token, "progress": 25, "total": 100,
                             "message": "quarter"}})
            text_result(req_id, "progressed")
        elif tool == "resource_updated":
            send({"jsonrpc": "2.0", "method": "notifications/resources/updated",
                  "params": {"uri": "file:///a"}})
            text_result(req_id, "updated")
        elif tool == "ask":
            state["awaiting_elicitation"] = req_id
            send({"jsonrpc": "2.0", "id": 77, "method": "elicitation/create",
                  "params": {"message": "Confirm?",
                             "requestedSchema": {"type": "object",
                                                 "properties": {"name": {"type": "string"}}}}})
        elif tool == "mrtr":
            if "inputResponses" in params:
                text_result(req_id, "mrtr:" + json.dumps(
                    params.get("inputResponses"), sort_keys=True, separators=(",", ":"))
                    + ":" + str(params.get("requestState")))
            else:
                result(req_id, {
                    "resultType": "input_required",
                    "inputRequests": {"q1": {
                        "method": "elicitation/create",
                        "params": {"message": "Name?",
                                   "requestedSchema": {
                                       "type": "object",
                                       "properties": {"name": {"type": "string"}}}}}},
                    "requestState": "state-1",
                })
        elif tool == "slow":
            state["pending"][req_id] = "slow"
            state["slow_id"] = req_id
        elif tool == "was_cancelled":
            text_result(req_id, "cancelled:%s:%s" % (
                "true" if state["cancelled"] else "false",
                ",".join(str(x) for x in state["cancelled"])))
        else:
            text_result(req_id, "tool:" + str(tool))
    else:
        error(req_id, -32601, "Method not found: %s" % method)


def handle_legacy(msg):
    method = msg.get("method")
    req_id = msg.get("id")
    params = msg.get("params") or {}
    if method == "server/discover":
        error(req_id, -32601, "Method not found")
        return
    if method == "notifications/initialized":
        proto["initialized_count"] += 1
        return
    if method == "notifications/cancelled":
        return
    if req_id is None:
        return
    if method == "initialize":
        proto["initialize_seen"] = True
        offered = params.get("protocolVersion", "")
        proto["initialize_offered"].append(offered)
        if offered != "2025-03-26":
            error(req_id, -32602, "Unsupported protocol version: " + offered)
            return
        result(req_id, {
            "protocolVersion": "2025-03-26",
            "capabilities": {"tools": {}, "resources": {}, "prompts": {}},
            "serverInfo": {"name": "mock-legacy", "version": "1"},
        })
    elif method == "tools/list":
        result(req_id, {"tools": [{
            "name": "legacy_echo", "description": "Legacy echo",
            "inputSchema": {"type": "object",
                            "properties": {"text": {"type": "string"}}}}]})
    elif method == "tools/call":
        args = params.get("arguments") or {}
        info = json.dumps({"offered": proto["initialize_offered"],
                           "initialized": proto["initialized_count"],
                           "initializeSeen": proto["initialize_seen"]},
                          separators=(",", ":"))
        text_result(req_id, "legacy-pong:" + str(args.get("text", "")) + ":" + info)
    elif method == "resources/list":
        result(req_id, {"resources": [{"uri": "legacy://r", "name": "r"}]})
    elif method == "resources/templates/list":
        result(req_id, {"resourceTemplates": []})
    elif method == "prompts/list":
        result(req_id, {"prompts": [{"name": "legacy_prompt"}]})
    else:
        error(req_id, -32601, "Method not found")


def main():
    if MODE == "legacy":
        handler = handle_legacy
    else:
        handler = handle_modern
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            msg = json.loads(line)
        except Exception:
            continue
        handler(msg)


if __name__ == "__main__":
    main()
