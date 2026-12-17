#!/usr/bin/env python3
"""E2E smoke: lazycoder-cli TUI + local engine against a mock OpenAI SSE
server. Verifies ChatClient tool-call assembly, the write-permission
approval pause, tool execution in the workspace, and the follow-up round."""
import json, os, pty, re, select, subprocess, sys, tempfile, time, fcntl, termios, struct
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import threading

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
requests = []

def sse(chunks):
    out = b""
    for c in chunks:
        out += b"data: " + json.dumps(c).encode() + b"\n\n"
    out += b"data: [DONE]\n\n"
    return out

class Handler(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass
    def do_GET(self):
        body = json.dumps({"data": []}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
    def do_POST(self):
        length = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(length)
        body = json.loads(raw.decode())
        requests.append(body)
        if len(requests) == 1:
            payload = sse([
                {"choices": [{"delta": {"role": "assistant", "content": ""}}]},
                {"choices": [{"delta": {"tool_calls": [
                    {"index": 0, "id": "call_1", "type": "function",
                     "function": {"name": "write_file", "arguments": ""}}]}}]},
                {"choices": [{"delta": {"tool_calls": [
                    {"index": 0, "function": {"arguments": "{\"path\": \"out.txt\", \"content\": \"hello-mock\\n\"}"}}]}}]},
                {"choices": [{"delta": {}, "finish_reason": "tool_calls"}]},
                {"choices": [], "usage": {"prompt_tokens": 20, "completion_tokens": 8, "total_tokens": 28}},
            ])
        else:
            payload = sse([
                {"choices": [{"delta": {"content": "Done: file written."}}]},
                {"choices": [{"delta": {}, "finish_reason": "stop"}]},
                {"choices": [], "usage": {"prompt_tokens": 40, "completion_tokens": 6, "total_tokens": 46}},
            ])
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
port = server.server_address[1]
threading.Thread(target=server.serve_forever, daemon=True).start()
print("mock server port", port)

userdata = tempfile.mkdtemp(prefix="lzcli-mock-")
ws = tempfile.mkdtemp(prefix="lzcli-ws-")
env = dict(os.environ)
env["LAZYCODER_USER_DATA"] = userdata
env["TERM"] = "xterm-256color"

master, slave = pty.openpty()
fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 30, 110, 0, 0))
proc = subprocess.Popen(
    ["./build/lazycoder-cli", "--workspace=" + ws, "--engine=local",
     "--base-url=http://127.0.0.1:%d/v1" % port, "--api-key=test-key", "--model=mock-1"],
    cwd=REPO, env=env, stdin=slave, stdout=slave, stderr=slave, close_fds=True)
os.close(slave)

buf = b""
def drain(secs):
    global buf
    end = time.time() + secs
    hard_end = end + secs * 3
    while time.time() < end and time.time() < hard_end:
        r, _, _ = select.select([master], [], [], 0.25)
        if master in r:
            try:
                data = os.read(master, 65536)
            except OSError:
                break
            if not data:
                break
            buf += data
            end = time.time() + max(0.6, end - time.time())

ANSI_RE = re.compile(rb"\x1b\[[0-9;?]*[A-Za-z]")
def wait_for(needle, timeout=30):
    end = time.time() + timeout
    while time.time() < end:
        if needle.encode() in ANSI_RE.sub(b"", buf):
            return True
        drain(1.5)
    return needle.encode() in ANSI_RE.sub(b"", buf)

def send(s):
    os.write(master, s.encode() if isinstance(s, str) else s)
    time.sleep(0.3)

ok = True
def check(name, cond):
    global ok
    print(("PASS " if cond else "FAIL ") + name)
    ok = ok and cond

try:
    drain(2)
    check("banner", wait_for("Ask LazyCoder anything", 10))
    buf = b""
    send("Write a file out.txt containing hello-mock\r")
    check("approval panel", wait_for("Permission required", 30))
    send("y")  # allow once
    check("tool executed -> final text", wait_for("Done: file written.", 30))
    check("back to idle", wait_for("● read", 20))
    outfile = os.path.join(ws, "out.txt")
    content = open(outfile).read() if os.path.exists(outfile) else ""
    check("out.txt written in workspace", content == "hello-mock\n")
    check("two model requests", len(requests) == 2)
    if len(requests) == 2:
        msgs = requests[1].get("messages", [])
        has_tool = any(m.get("role") == "tool" for m in msgs)
        print("round2 roles:", [m.get("role") for m in msgs]); check("tool result in round 2", has_tool)
    # Regression guard: after the turn settles, several idle render ticks
    # pass in which a cache bug used to overwrite each block's first line
    # with a lone spinner glyph (replies visibly vanished at turn end).
    # Force a full redraw via resize and require the reply text in it.
    drain(2)
    fcntl.ioctl(master, termios.TIOCSWINSZ, struct.pack("HHHH", 30, 109, 0, 0))
    drain(2)
    last_home = buf.rfind(b"\x1b[H")
    tail = buf[last_home:] if last_home >= 0 else buf
    stripped = ANSI_RE.sub(b"", tail).decode("utf-8", "replace")
    check("reply still on screen after turn settles", "Done: file written." in stripped)
    open(os.path.join(tempfile.gettempdir(), "cli-mock-final-frame.txt"), "w").write(stripped)
    print("final frame saved")
    send("/exit\r")
    try:
        rc = proc.wait(timeout=10)
        check("exit 0", rc == 0)
    except subprocess.TimeoutExpired:
        check("exit 0", False)
        proc.kill()
finally:
    import re
    stripped = re.sub(rb"\x1b\[[0-9;?]*[A-Za-z]", b"", buf).decode("utf-8", "replace")
    frame_path = os.path.join(tempfile.gettempdir(), "cli-mock-frame.txt")
    open(frame_path, "w").write(stripped)
    print("frame:", frame_path)
    server.shutdown()
    try:
        os.close(master)
    except OSError:
        pass
    if proc.poll() is None:
        proc.kill()

print("RESULT " + ("OK" if ok else "FAILED"))
sys.exit(0 if ok else 1)
