#!/usr/bin/env python3
"""PTY smoke test for lazycoder-cli TUI: spawn, /help, /model picker, send a
prompt (real opencode turn), Ctrl+C cancel, /exit."""
import os, pty, re, select, subprocess, sys, tempfile, time, fcntl, termios, struct, signal

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
userdata = tempfile.mkdtemp(prefix="lzcli-pty-")
env = dict(os.environ)
env["LAZYCODER_USER_DATA"] = userdata
env["TERM"] = "xterm-256color"

master, slave = pty.openpty()
# winsize 30 rows x 110 cols
fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 30, 110, 0, 0))
proc = subprocess.Popen(
    ["./build/lazycoder-cli", "--workspace=" + REPO],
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
            end = time.time() + max(0.6, end - time.time())  # extend a bit on data

ANSI_RE = re.compile(rb"\x1b\[[0-9;?]*[A-Za-z]")
def wait_for(needle, timeout=20):
    global buf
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
    drain(3)
    check("banner LazyCoder", wait_for("LazyCoder", 10))
    check("composer Message box", b"Message" in buf)
    check("Ready status", b"Ready" in buf)
    buf = b""
    send("/help\r")
    check("/help overlay", wait_for("Commands", 10))
    send("\x1b")
    drain(1)
    buf = b""
    send("/model\r")
    check("model picker", wait_for("Select model", 10))
    check("LazyChat group", b"LAZYCHAT MODELS" in buf)
    import re
    stripped = re.sub(rb"\x1b\[[0-9;?]*[A-Za-z]", b"", buf).decode("utf-8", "replace")
    open(os.path.join(tempfile.gettempdir(), "cli-frame.txt"), "w").write(stripped)
    check("Muse Ember item", b"Muse Ember 1.1" in buf)
    send("\x1b")
    drain(1)
    buf = b""
    send("Say hello and stop.\r")
    if wait_for("Working", 15):
        check("working spinner", True)
    else:
        # No opencode binary on this machine (e.g. CI): the CLI must refuse
        # cleanly with the missing-engine error instead of hanging.
        check("working spinner or missing-engine error", wait_for("not found", 5))
    send("\x03")  # Ctrl+C cancel (or clear when idle)
    check("cancelled -> Ready", wait_for("Ready", 15))
    buf = b""
    send("/exit\r")
    try:
        rc = proc.wait(timeout=10)
        check("/exit exit code 0", rc == 0)
    except subprocess.TimeoutExpired:
        check("/exit exit code 0", False)
        proc.kill()
finally:
    try:
        os.close(master)
    except OSError:
        pass
    if proc.poll() is None:
        proc.kill()

print("USERDATA=" + userdata)
print("RESULT " + ("OK" if ok else "FAILED"))
sys.exit(0 if ok else 1)
