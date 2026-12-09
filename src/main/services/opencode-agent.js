// OpenCode engine: drives the locally installed `opencode` CLI in JSON mode.
// The CLI owns its own agent loop; this adapter normalizes its JSONL events
// into the Qoder shell's event contract.
import fs from 'node:fs';
import { spawn } from 'node:child_process';
import path from 'node:path';
import { normalizeUsage } from '../../shared/tokens.js';
import { sandboxCommand } from './sandbox.js';
import { resolveNamespacePid } from './process-tree.js';

/**
 * Build a readable message from an OpenCode `error` event. The CLI nests the
 * provider message under `error.data.message`, while other versions report a
 * flat `error.message`, a top-level `message`, or only an error name. Falling
 * back to a generic label hides why the turn failed (for example a rate limit).
 */
export function openCodeErrorMessage(event = {}) {
  const part = event.part || {};
  const error = event.error;
  const data = error && typeof error === 'object' ? error.data : null;
  if (typeof error === 'string' && error.trim()) return error.trim().slice(0, 500);
  const firstText = (...values) => {
    for (const value of values) {
      if (typeof value === 'string' && value.trim()) return value.trim();
    }
    return '';
  };
  const detail = firstText(
    typeof data === 'string' ? data : '',
    data?.message,
    data?.responseBody,
    error?.message,
    event.message,
    part.message,
    part.state?.error && typeof part.state.error === 'object' ? part.state.error.message : part.state?.error
  );
  if (detail) return detail.slice(0, 500);
  const name = firstText(error?.name, error?.type);
  const status = Number(data?.statusCode ?? error?.statusCode);
  if (name) return (name + (Number.isFinite(status) ? ' (HTTP ' + status + ')' : '')).slice(0, 500);
  return 'OpenCode reported an error without details';
}

/** Parse one JSONL line from `opencode run --format json`. Exported for tests. */
export function parseOpenCodeEvent(line, state = { text: new Map(), tools: new Map() }) {
  let event;
  try { event = JSON.parse(line); } catch { return []; }
  if (!event || typeof event !== 'object') return [];
  const part = event.part || {};
  const events = [];
  if (event.sessionID) events.push({ type: 'session', sessionId: String(event.sessionID) });
  if (event.type === 'text' && typeof part.text === 'string') {
    const id = String(part.id || 'text');
    const previous = state.text.get(id) || '';
    const next = part.text;
    const delta = next.startsWith(previous) ? next.slice(previous.length) : next;
    state.text.set(id, next);
    if (delta) events.push({ type: 'text', delta });
  } else if (event.type === 'reasoning' && typeof part.text === 'string') {
    const id = 'reasoning:' + String(part.id || 'text');
    const previous = state.text.get(id) || '';
    const next = part.text;
    const delta = next.startsWith(previous) ? next.slice(previous.length) : next;
    state.text.set(id, next);
    if (delta) events.push({ type: 'thinking', delta });
  } else if (event.type === 'tool_use' || part.type === 'tool' || part.type === 'tool_use') {
    const id = String(part.callID || part.id || 'tool');
    const name = String(part.tool || part.name || 'tool');
    const input = part.state?.input || part.input || {};
    const status = part.state?.status || '';
    if (!state.tools.has(id)) {
      state.tools.set(id, { status: 'running' });
      events.push({ type: 'tool-start', id, name, input });
    }
    if (status && status !== 'running' && status !== 'pending') {
      const output = typeof part.state?.output === 'string' ? part.state.output : JSON.stringify(part.state?.output ?? '');
      state.tools.delete(id);
      events.push({ type: 'tool-end', id, output: output.slice(0, 4000), isError: Boolean(part.state?.error) || status === 'error' });
    }
  } else if (event.type === 'tool_result' || (part.type === 'tool' && part.state?.status && part.state.status !== 'running')) {
    const id = String(part.callID || part.id || 'tool');
    const output = typeof part.state?.output === 'string' ? part.state.output : JSON.stringify(part.state?.output ?? part.output ?? '');
    state.tools.delete(id);
    events.push({ type: 'tool-end', id, output: output.slice(0, 4000), isError: Boolean(part.state?.error) });
  } else if (event.type === 'step_finish') {
    const tokens = part.tokens || {};
    const usage = normalizeUsage({
      input_tokens: tokens.input, output_tokens: tokens.output,
      reasoning_tokens: tokens.reasoning,
      cache_read_input_tokens: tokens.cache?.read,
      cache_creation_input_tokens: tokens.cache?.write,
      cost_usd: part.cost
    });
    if (usage) events.push({ type: 'usage', usage });
  } else if (event.type === 'error') {
    events.push({ type: 'error', message: openCodeErrorMessage(event) });
  }
  return events;
}

export function resolveOpenCodeExecutable(explicit) {
  const candidates = [explicit, process.env.OPENCODE_BIN, path.join(process.env.HOME || '', '.opencode', 'bin', 'opencode')];
  for (const dir of String(process.env.PATH || '').split(path.delimiter)) {
    if (dir) candidates.push(path.join(dir, 'opencode'));
  }
  for (const candidate of candidates.filter(Boolean)) {
    try { if (fs.existsSync(candidate)) return candidate; } catch { /* keep looking */ }
  }
  return null;
}

export class OpenCodeAgent {
  constructor({ spawnFn = spawn } = {}) {
    this.spawnFn = spawnFn;
  }

  /**
   * Run one OpenCode turn. Yields normalized events. `signal` aborts the CLI.
   */
  async *run({ prompt, cwd, model, sessionId = null, autoApprove = false, sandbox = null, sandboxEnabled = true, signal, executable = null, env = {} }) {
    const binary = executable || resolveOpenCodeExecutable();
    if (!binary) throw new Error('OpenCode CLI not found. Install it or set OPENCODE_BIN.');
    if (!model) throw new Error('Choose an OpenCode model first.');
    if (signal?.aborted) {
      const stop = new Error('Generation stopped');
      stop.name = 'AbortError';
      throw stop;
    }
    const args = ['run', '--format', 'json', '--model', model, '--archived'];
    if (sessionId) args.push('--session', sessionId);
    if (autoApprove) args.push('--auto');
    args.push(prompt);
    const wrapped = sandboxCommand(binary, args, sandbox, { enabled: sandboxEnabled });
    const child = this.spawnFn(wrapped.command, wrapped.args, { cwd, env: { ...process.env, ...env }, stdio: ['ignore', 'pipe', 'pipe'] });
    const queue = [];
    let done = false;
    let error = null;
    let aborted = false;
    let buffer = '';
    let skipLine = false;
    let killTimer = null;
    let wakeup = null;
    const notify = () => { const fn = wakeup; wakeup = null; fn?.(); };
    const state = { text: new Map(), tools: new Map() };
    const push = (event) => { queue.push(event); notify(); };
    // A command moved to the background reports the PID the engine sees. Under
    // the bubblewrap sandbox that is a namespace PID, so resolve it to the host
    // PID within this CLI's process tree while the tree is still alive.
    const enrich = (event) => {
      if (event.type === 'tool-end' && child.pid) {
        const reported = /^PID:\s*(\d+)\s*$/m.exec(String(event.output || ''));
        if (reported) {
          const hostPid = resolveNamespacePid(Number(reported[1]), child.pid);
          if (hostPid) event.hostPid = hostPid;
        }
      }
      return event;
    };
    const pushLine = (line) => { for (const event of parseOpenCodeEvent(line, state)) push(enrich(event)); };
    const killChild = () => {
      try { child.kill('SIGTERM'); } catch { /* ignore */ }
      if (!killTimer) {
        killTimer = setTimeout(() => {
          killTimer = null;
          try { child.kill('SIGKILL'); } catch { /* ignore */ }
        }, 800);
        killTimer.unref?.();
      }
    };
    child.stdout?.setEncoding?.('utf8');
    child.stdout?.on?.('data', (chunk) => {
      buffer += String(chunk);
      if (skipLine) {
        const nl = buffer.indexOf('\n');
        if (nl === -1) { buffer = ''; return; }
        buffer = buffer.slice(nl + 1);
        skipLine = false;
      }
      // A CLI that emits one huge line must not grow the buffer without bound.
      if (buffer.length > 8 * 1024 * 1024) {
        buffer = '';
        skipLine = true;
        return;
      }
      let index;
      while ((index = buffer.indexOf('\n')) !== -1) {
        const line = buffer.slice(0, index).trim();
        buffer = buffer.slice(index + 1);
        if (!line) continue;
        pushLine(line);
      }
    });
    let stderr = '';
    child.stderr?.setEncoding?.('utf8');
    child.stderr?.on?.('data', (chunk) => { if (stderr.length < 4000) stderr += String(chunk); });
    child.on?.('error', (err) => {
      if (killTimer) { clearTimeout(killTimer); killTimer = null; }
      error = err;
      done = true;
      notify();
    });
    // The CLI can exit while a process it started (a dev server) still holds
    // its stdout pipe open, so 'close' may never fire. Treat 'exit' as the end
    // of the turn and give the pipe a short grace period to flush.
    let drainTimer = null;
    const finish = (code) => {
      if (done) return;
      if (killTimer) { clearTimeout(killTimer); killTimer = null; }
      if (!skipLine && buffer.trim()) pushLine(buffer.trim());
      buffer = '';
      if (!aborted && code !== 0 && !error) error = new Error('OpenCode exited with code ' + code + (stderr ? ': ' + stderr.slice(0, 300) : ''));
      done = true;
      try { child.stdout?.destroy?.(); } catch { /* pipe already gone */ }
      notify();
    };
    child.on?.('exit', (code) => {
      if (done || drainTimer) return;
      drainTimer = setTimeout(() => { drainTimer = null; finish(code); }, 250);
    });
    child.on?.('close', (code) => {
      if (drainTimer) { clearTimeout(drainTimer); drainTimer = null; }
      finish(code);
    });
    const onAbort = () => { aborted = true; killChild(); notify(); };
    signal?.addEventListener('abort', onAbort, { once: true });
    try {
      while (true) {
        while (queue.length) yield queue.shift();
        if (done) break;
        await new Promise((resolve) => {
          if (queue.length || done) { resolve(); return; }
          wakeup = resolve;
        });
      }
      while (queue.length) yield queue.shift();
      if (aborted) {
        const stop = new Error('Generation stopped');
        stop.name = 'AbortError';
        throw stop;
      }
      if (error) throw error;
    } finally {
      signal?.removeEventListener('abort', onAbort);
      if (!done) killChild();
    }
  }
}
