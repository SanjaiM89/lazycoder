#!/usr/bin/env python3
"""Streamable HTTP / legacy HTTP+SSE MCP mock server for Phase 2 tests.

Prints the listening port on stdout. Routes:
  /modern   - stateless 2026-07-28 JSON and streaming POST SSE
  /legacy   - legacy initialize (2025-06-18) with Mcp-Session-Id + GET stream
  /sse      - legacy HTTP+SSE transport (GET endpoint event + POST 202 responses
              delivered over the SSE stream)
  /sse/messages - POST endpoint for /sse
"""
import json
import queue
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PNG_BYTES = bytes.fromhex("89504e470d0a1a0a")
LOCK = threading.Lock()
STATE = {
    "modern_initialize": 0,
    "modern_missing_meta": 0,
    "legacy_get": 0,
    "sse_queues": [],
}


def new_queue():
    q = queue.Queue()
    with LOCK:
        STATE["sse_queues"].append(q)
    return q


def broadcast(obj):
    with LOCK:
        queues = list(STATE["sse_queues"])
    for q in queues:
        q.put(obj)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        pass

    def send_json(self, status, obj, extra_headers=None):
        body = json.dumps(obj, separators=(",", ":")).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        for key, value in (extra_headers or {}).items():
            self.send_header(key, value)
        self.end_headers()
        self.wfile.write(body)
        self.wfile.flush()

    def send_empty(self, status):
        self.send_response(status)
        self.send_header("Content-Length", "0")
        self.end_headers()
        self.wfile.flush()

    def read_body(self):
        length = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(length) if length > 0 else b""
        try:
            return json.loads(raw.decode("utf-8") or "{}")
        except Exception:
            return {}

    def result(self, req_id, value):
        return {"jsonrpc": "2.0", "id": req_id, "result": value}

    def error(self, req_id, code, message):
        return {"jsonrpc": "2.0", "id": req_id, "error": {"code": code, "message": message}}

    # ------------------------------------------------------------------ GET
    def do_GET(self):
        path = self.path.split("?", 1)[0]
        if path == "/sse":
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-cache")
            self.send_header("Connection", "keep-alive")
            self.end_headers()
            q = new_queue()
            try:
                self.wfile.write(b"event: endpoint\ndata: /sse/messages\n\n")
                self.wfile.flush()
                while True:
                    item = q.get()
                    if item is None:
                        break
                    payload = json.dumps(item, separators=(",", ":")).encode("utf-8")
                    self.wfile.write(b"event: message\ndata: " + payload + b"\n\n")
                    self.wfile.flush()
            except (BrokenPipeError, ConnectionResetError, OSError):
                pass
            finally:
                with LOCK:
                    if q in STATE["sse_queues"]:
                        STATE["sse_queues"].remove(q)
            return
        if path == "/legacy":
            with LOCK:
                STATE["legacy_get"] += 1
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.flush()
            return
        self.send_json(404, {"error": "not found"})

    # ----------------------------------------------------------------- POST
    def do_POST(self):
        path = self.path.split("?", 1)[0]
        msg = self.read_body()
        if path == "/sse/messages":
            self.handle_sse_post(msg)
            return
        if path == "/modern":
            self.handle_modern(msg)
            return
        if path == "/legacy":
            self.handle_legacy(msg)
            return
        self.send_json(404, {"error": "not found"})

    def handle_sse_post(self, msg):
        method = msg.get("method")
        req_id = msg.get("id")
        if method == "initialize":
            broadcast(self.result(req_id, {
                "protocolVersion": "2025-11-25",
                "capabilities": {"tools": {}, "resources": {}, "prompts": {}},
                "serverInfo": {"name": "mock-sse", "version": "1"},
            }))
        elif method is None:
            pass  # response/notification from client
        elif method == "tools/list":
            broadcast(self.result(req_id, {"tools": [{
                "name": "sse_echo", "description": "SSE echo",
                "inputSchema": {"type": "object",
                                "properties": {"text": {"type": "string"}}}}]}))
        elif method == "tools/call":
            args = msg.get("params", {}).get("arguments") or {}
            content = [{"type": "text", "text": "sse-pong:" + str(args.get("text", ""))}]
            broadcast(self.result(req_id, {"content": content}))
        elif method == "resources/list":
            broadcast(self.result(req_id, {"resources": [{"uri": "sse://r", "name": "r"}]}))
        elif method == "resources/templates/list":
            broadcast(self.result(req_id, {"resourceTemplates": []}))
        elif method == "prompts/list":
            broadcast(self.result(req_id, {"prompts": [{"name": "sse_prompt"}]}))
        elif req_id is not None:
            broadcast(self.error(req_id, -32601, "Method not found"))
        self.send_empty(202)

    def handle_modern(self, msg):
        method = msg.get("method")
        req_id = msg.get("id")
        params = msg.get("params") or {}
        meta = params.get("_meta") or {}
        if method == "initialize":
            with LOCK:
                STATE["modern_initialize"] += 1
        if method and method != "server/discover":
            if meta.get("io.modelcontextprotocol/protocolVersion") != "2026-07-28":
                with LOCK:
                    STATE["modern_missing_meta"] += 1
        if method == "server/discover":
            self.send_json(200, self.result(req_id, {
                "protocolVersion": "2026-07-28",
                "capabilities": {"tools": {}, "resources": {}, "prompts": {}},
                "serverInfo": {"name": "mock-http-modern", "version": "1"},
            }))
        elif method == "tools/list":
            self.send_json(200, self.result(req_id, {"tools": [
                {"name": "headers", "description": "Return request headers",
                 "inputSchema": {"type": "object", "properties": {}}},
                {"name": "sse", "description": "Stream progress and result",
                 "inputSchema": {"type": "object", "properties": {}}},
                {"name": "echo", "description": "Echo",
                 "inputSchema": {"type": "object",
                                 "properties": {"text": {"type": "string"}}}},
            ]}))
        elif method == "resources/list":
            self.send_json(200, self.result(req_id, {"resources": []}))
        elif method == "resources/templates/list":
            self.send_json(200, self.result(req_id, {"resourceTemplates": []}))
        elif method == "prompts/list":
            self.send_json(200, self.result(req_id, {"prompts": []}))
        elif method == "subscriptions/listen":
            self.send_json(200, self.result(req_id, {}))
        elif method == "tools/call":
            tool = params.get("name")
            if tool == "headers":
                info = {
                    "mcpMethod": self.headers.get("Mcp-Method", ""),
                    "mcpName": self.headers.get("Mcp-Name", ""),
                    "protocol": self.headers.get("MCP-Protocol-Version", ""),
                    "metaVersion": meta.get("io.modelcontextprotocol/protocolVersion", ""),
                    "session": self.headers.get("Mcp-Session-Id", ""),
                    "initializeSeen": STATE["modern_initialize"],
                    "missingMeta": STATE["modern_missing_meta"],
                    "authorization": self.headers.get("Authorization", ""),
                    "xExtra": self.headers.get("X-Extra", ""),
                }
                self.send_json(200, self.result(req_id, {
                    "content": [{"type": "text", "text": json.dumps(info, separators=(",", ":"))}],
                }))
            elif tool == "sse":
                token = meta.get("progressToken")
                progress = {
                    "jsonrpc": "2.0",
                    "method": "notifications/progress",
                    "params": {"progressToken": token, "progress": 5, "total": 10,
                               "message": "stream"},
                }
                final = self.result(req_id, {
                    "content": [
                        {"type": "text", "text": "sse-pong"},
                        {"type": "image", "mimeType": "image/png",
                         "data": __import__("base64").b64encode(PNG_BYTES).decode("ascii")},
                    ],
                    "structuredContent": {"streamed": True},
                })
                body = ("event: message\ndata: "
                        + json.dumps(progress, separators=(",", ":"))
                        + "\n\ndata: "
                        + json.dumps(final, separators=(",", ":"))
                        + "\n\n").encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream")
                self.send_header("Content-Length", str(len(body)))
                self.send_header("Connection", "close")
                self.end_headers()
                self.wfile.write(body)
                self.wfile.flush()
            else:
                args = params.get("arguments") or {}
                self.send_json(200, self.result(req_id, {
                    "content": [{"type": "text", "text": "http-pong:" + str(args.get("text", ""))}],
                }))
        elif method is None:
            self.send_empty(202)
        else:
            self.send_json(200, self.error(req_id, -32601, "Method not found"))

    def handle_legacy(self, msg):
        method = msg.get("method")
        req_id = msg.get("id")
        session = self.headers.get("Mcp-Session-Id", "")
        if method == "server/discover":
            self.send_json(404, self.error(req_id, -32601, "Method not found"))
            return
        if method == "initialize":
            self.send_json(200, self.result(req_id, {
                "protocolVersion": "2025-06-18",
                "capabilities": {"tools": {}},
                "serverInfo": {"name": "mock-http-legacy", "version": "1"},
            }), {"Mcp-Session-Id": "sess-abc"})
            return
        if method == "notifications/initialized":
            self.send_empty(202)
            return
        if method == "tools/list":
            if session != "sess-abc":
                self.send_json(400, self.error(req_id, -32000, "Missing session"))
                return
            self.send_json(200, self.result(req_id, {"tools": [{
                "name": "legacy_http", "description": "Legacy HTTP tool",
                "inputSchema": {"type": "object",
                                "properties": {"text": {"type": "string"}}}}]}))
            return
        if method == "tools/call":
            if session != "sess-abc":
                self.send_json(400, self.error(req_id, -32000, "Missing session"))
                return
            args = (msg.get("params") or {}).get("arguments") or {}
            text = "http-pong:%s:session=%s:get=%s" % (
                args.get("text", ""), session, STATE["legacy_get"])
            self.send_json(200, self.result(req_id, {
                "content": [{"type": "text", "text": text}]}))
            return
        if req_id is None:
            self.send_empty(202)
            return
        self.send_json(200, self.error(req_id, -32601, "Method not found"))


def main():
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    server.daemon_threads = True
    print(server.server_address[1], flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
