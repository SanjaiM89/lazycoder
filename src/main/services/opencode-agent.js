// OpenCode engine: drives the locally installed `opencode` CLI in JSON mode.
// The CLI owns its own agent loop; this adapter normalizes its JSONL events
// into the Qoder shell's event contract.
import fs from 'node:fs';
import { spawn } from 'node:child_process';
import path from 'node:path';
import { normalizeUsage } from '../../shared/tokens.js';
import { sandboxCommand } from './sandbox.js';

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
    events.push({ type: 'error', message: String(part.message || event.message || 'OpenCode error').slice(0, 500) });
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
  async *run({ prompt, cwd, model, sessionId = null, autoApprove = false, sandbox = null, sandboxEnabled = true, signal, executable = null }) {
    const binary = executable || resolveOpenCodeExecutable();
    if (!binary) throw new Error('OpenCode CLI not found. Install it or set OPENCODE_BIN.');
    if (!model) throw new Error('Choose an OpenCode model first.');
    const args = ['run', '--format', 'json', '--model', model, '--archived'];
    if (sessionId) args.push('--session', sessionId);
    if (autoApprove) args.push('--auto');
    args.push(prompt);
    const wrapped = sandboxCommand(binary, args, sandbox, { enabled: sandboxEnabled });
    const child = this.spawnFn(wrapped.command, wrapped.args, { cwd, env: { ...process.env }, stdio: ['ignore', 'pipe', 'pipe'] });
    const queue = [];
    let done = false;
    let error = null;
    let buffer = '';
    const state = { text: new Map(), tools: new Map() };
    const push = (event) => queue.push(event);
    child.stdout?.setEncoding?.('utf8');
    child.stdout?.on?.('data', (chunk) => {
      buffer += String(chunk);
      let index;
      while ((index = buffer.indexOf('\n')) !== -1) {
        const line = buffer.slice(0, index).trim();
        buffer = buffer.slice(index + 1);
        if (!line) continue;
        for (const event of parseOpenCodeEvent(line, state)) push(event);
      }
    });
    let stderr = '';
    child.stderr?.setEncoding?.('utf8');
    child.stderr?.on?.('data', (chunk) => { stderr += String(chunk).slice(0, 4000); });
    child.on?.('error', (err) => { error = err; done = true; });
    child.on?.('close', (code) => {
      if (buffer.trim()) for (const event of parseOpenCodeEvent(buffer.trim(), state)) push(event);
      if (code !== 0 && !error) error = new Error('OpenCode exited with code ' + code + (stderr ? ': ' + stderr.slice(0, 300) : ''));
      done = true;
    });
    const onAbort = () => { try { child.kill('SIGTERM'); } catch { /* ignore */ } };
    signal?.addEventListener('abort', onAbort, { once: true });
    try {
      while (true) {
        while (queue.length) yield queue.shift();
        if (done) break;
        await new Promise((resolve) => setTimeout(resolve, 40));
      }
      while (queue.length) yield queue.shift();
      if (error) throw error;
    } finally {
      signal?.removeEventListener('abort', onAbort);
      if (!done) { try { child.kill('SIGTERM'); } catch { /* ignore */ } }
    }
  }
}
