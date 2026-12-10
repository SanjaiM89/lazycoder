// Antigravity engine: drives the locally installed `agy` CLI in stream-json
// mode. The CLI owns its own agent loop; this adapter normalizes its NDJSON
// events into the Qoder shell's event contract.
import fs from 'node:fs';
import { spawn } from 'node:child_process';
import path from 'node:path';
import { normalizeUsage } from '../../shared/tokens.js';
import { sandboxCommand } from './sandbox.js';

/**
 * Parse one JSONL line from `agy --print ... --output-format stream-json`.
 * Exported for unit tests.
 *
 * Event shapes (observed from agy 1.5.25):
 *   { event: 'init', conversation_id, init: { model, cwd, tools, permission_mode } }
 *   { event: 'step_update', step_update: { step_index, state, step_type,
 *       text_delta, tool_name, tool_info: { name, parameters, output }, usage } }
 *   { event: 'result', result: { conversation_id, status, response, usage } }
 */
export function parseAntigravityEvent(line, state = { tools: new Map() }) {
  let payload;
  try { payload = JSON.parse(line); } catch { return []; }
  if (!payload || typeof payload !== 'object') return [];
  const events = [];
  if (payload.event === 'init') {
    const init = payload.init || {};
    if (payload.conversation_id) events.push({ type: 'session', sessionId: String(payload.conversation_id) });
    if (init.model) events.push({ type: 'model', model: String(init.model) });
  } else if (payload.event === 'step_update') {
    const step = payload.step_update || {};
    const id = 'agy-' + String(step.step_index ?? '0');
    if (step.step_type === 'agent_response') {
      if (typeof step.text_delta === 'string' && step.text_delta) events.push({ type: 'text', delta: step.text_delta });
    } else if (step.step_type === 'tool') {
      const info = step.tool_info || {};
      const name = String(step.tool_name || info.name || 'tool');
      if (step.state === 'ACTIVE' || step.state === 'RUNNING') {
        if (!state.tools.has(id)) {
          state.tools.set(id, { status: 'running' });
          events.push({ type: 'tool-start', id, name, input: info.parameters || {} });
        }
      } else {
        state.tools.delete(id);
        const output = typeof info.output === 'string' ? info.output : JSON.stringify(info.output ?? '');
        events.push({ type: 'tool-end', id, output: output.slice(0, 4000), isError: step.state === 'ERROR' || Boolean(step.error) });
      }
    }
  } else if (payload.event === 'result') {
    const result = payload.result || {};
    const raw = result.usage;
    const usage = normalizeUsage(raw ? {
      input_tokens: raw.input_tokens,
      output_tokens: raw.output_tokens,
      reasoning_tokens: raw.thinking_tokens,
      cache_read_input_tokens: raw.cache_read_tokens,
      total_tokens: raw.total_tokens
    } : null);
    if (usage) events.push({ type: 'usage', usage });
    if (result.status && result.status !== 'SUCCESS') {
      events.push({ type: 'error', message: String(result.error || result.status).slice(0, 500) });
    }
  }
  return events;
}

export function resolveAntigravityExecutable(explicit) {
  const candidates = [explicit, process.env.AGY_BIN, path.join(process.env.HOME || '', '.gemini', 'bin', 'agy')];
  for (const dir of String(process.env.PATH || '').split(path.delimiter)) {
    if (dir) candidates.push(path.join(dir, 'agy'));
  }
  for (const candidate of candidates.filter(Boolean)) {
    try { if (fs.existsSync(candidate)) return candidate; } catch { /* keep looking */ }
  }
  return null;
}

export class AntigravityAgent {
  constructor({ spawnFn = spawn } = {}) {
    this.spawnFn = spawnFn;
  }

  /**
   * Run one Antigravity turn. Yields normalized events. `signal` aborts the CLI.
   */
  async *run({ prompt, cwd, model, sessionId = null, autoApprove = false, sandbox = null, sandboxEnabled = true, signal, executable = null, env = {} }) {
    const binary = executable || resolveAntigravityExecutable();
    if (!binary) throw new Error('Antigravity CLI not found. Install it or set AGY_BIN.');
    if (!model) throw new Error('Choose an Antigravity model first.');
    if (signal?.aborted) {
      const stop = new Error('Generation stopped');
      stop.name = 'AbortError';
      throw stop;
    }
    const args = ['--print', String(prompt), '--output-format', 'stream-json', '--model', model];
    if (sessionId) args.push('--conversation', sessionId);
    if (autoApprove) args.push('--dangerously-skip-permissions');
    const wrapped = sandboxCommand(binary, args, sandbox, { enabled: sandboxEnabled, privateTmp: true });
    const child = this.spawnFn(wrapped.command, wrapped.args, { cwd, env: { ...process.env, ...env, ...wrapped.env }, stdio: ['ignore', 'pipe', 'pipe'] });
    const queue = [];
    let done = false;
    let error = null;
    let aborted = false;
    let buffer = '';
    let skipLine = false;
    let killTimer = null;
    let wakeup = null;
    const notify = () => { const fn = wakeup; wakeup = null; fn?.(); };
    const state = { tools: new Map() };
    const push = (event) => { queue.push(event); notify(); };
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
        for (const event of parseAntigravityEvent(line, state)) push(event);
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
    // Same as the OpenCode adapter: a tool-started background process can keep
    // the stdout pipe open after the CLI exits, so finish on 'exit' after a
    // short flush grace instead of waiting for 'close'.
    let drainTimer = null;
    const finish = (code) => {
      if (done) return;
      if (killTimer) { clearTimeout(killTimer); killTimer = null; }
      if (!skipLine && buffer.trim()) for (const event of parseAntigravityEvent(buffer.trim(), state)) push(event);
      buffer = '';
      if (!aborted && code !== 0 && !error) error = new Error('Antigravity exited with code ' + code + (stderr ? ': ' + stderr.slice(0, 300) : ''));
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
