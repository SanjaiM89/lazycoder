import { spawn } from 'node:child_process';
import fs from 'node:fs';
import { randomUUID } from 'node:crypto';

const MAX_SESSIONS = 4;

export class TerminalManager {
  constructor() {
    this.sessions = new Map();
    this.onData = null;
    this.onExit = null;
  }

  start({ cwd, id } = {}) {
    if (!cwd || !fs.existsSync(cwd)) throw new Error('Open a workspace before starting a terminal');
    if (this.sessions.size >= MAX_SESSIONS) {
      const oldest = [...this.sessions.values()].sort((a, b) => a.startedAt - b.startedAt)[0];
      this.stop(oldest.id);
    }
    const terminalId = id || randomUUID();
    const env = { ...process.env, TERM: 'xterm-256color', COLORTERM: 'truecolor', QODER_TERMINAL: '1' };
    delete env.ELECTRON_RUN_AS_NODE;
    const spawnOpts = { cwd, env, stdio: ['pipe', 'pipe', 'pipe'], detached: process.platform !== 'win32' };
    let child;
    try {
      child = spawn('script', ['-qfec', 'exec /bin/bash --noprofile --norc -i', '/dev/null'], spawnOpts);
    } catch {
      child = spawn('/bin/bash', ['--noprofile', '--norc', '-i'], spawnOpts);
    }
    const session = { id: terminalId, child, cwd, startedAt: Date.now(), buffer: '' };
    this.sessions.set(terminalId, session);
    const forward = (chunk) => {
      const text = chunk.toString('utf8');
      if (session.buffer.length < 200000) session.buffer += text;
      this.onData?.({ id: terminalId, data: text });
    };
    child.stdout.on('data', forward);
    child.stderr.on('data', forward);
    child.on('error', (err) => this.onData?.({ id: terminalId, data: '\r\n[terminal error] ' + err.message + '\r\n' }));
    child.on('exit', (code, signal) => {
      this.sessions.delete(terminalId);
      this.onExit?.({ id: terminalId, code, signal });
    });
    setTimeout(() => {
      if (this.sessions.has(terminalId)) {
        const intro = 'Qoder terminal — ' + cwd + '\r\n';
        this.onData?.({ id: terminalId, data: intro });
      }
    }, 120);
    return { id: terminalId, cwd };
  }

  write(id, data) {
    const session = this.sessions.get(id);
    if (!session) throw new Error('Terminal is not running');
    session.child.stdin.write(String(data));
    return true;
  }

  resize() { return true; }

  stop(id) {
    const session = this.sessions.get(id);
    if (!session) return false;
    this.sessions.delete(id);
    try { session.child.stdin?.end(); } catch { /* already closed */ }
    const killSignal = (sig) => {
      if (process.platform !== 'win32' && session.child.pid) {
        try { process.kill(-session.child.pid, sig); return; } catch { /* fallback below */ }
      }
      try { session.child.kill(sig); } catch { /* already gone */ }
    };
    killSignal('SIGTERM');
    setTimeout(() => killSignal('SIGKILL'), 800).unref?.();
    return true;
  }

  stopAll() {
    for (const id of [...this.sessions.keys()]) this.stop(id);
  }
}
