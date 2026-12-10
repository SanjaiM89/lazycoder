// OpenCode engine: drives the locally installed `opencode` CLI in JSON mode.
// The CLI owns its own agent loop; this adapter normalizes its JSONL events
// into the Qoder shell's event contract.
import fs from 'node:fs';
import { spawn } from 'node:child_process';
import path from 'node:path';
import { normalizeUsage } from '../../shared/tokens.js';
import {
  createThinkTagSplitter,
  extractToolDiff,
  extractToolExitCode,
  stripOpenCodeEnvelope
} from './opencode-normalize.js';
import { sandboxCommand } from './sandbox.js';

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

function formatOpenCodeToolOutput(name, rawOutput) {
  const raw = typeof rawOutput === 'string'
    ? rawOutput
    : rawOutput && typeof rawOutput === 'object' && typeof rawOutput.text === 'string'
      ? rawOutput.text
      : rawOutput !== undefined && rawOutput !== null
        ? JSON.stringify(rawOutput)
        : '';
  return stripOpenCodeEnvelope(raw, name).slice(0, 8000);
}

/** Parse one JSONL line from `opencode run --format json`. Exported for tests. */
export function parseOpenCodeEvent(line, state = { text: new Map(), tools: new Map(), partTypes: new Map() }) {
  let event;
  try { event = JSON.parse(line); } catch { return []; }
  if (!event || typeof event !== 'object') return [];
  const partTypes = state.partTypes || (state.partTypes = new Map());
  const props = event.properties && typeof event.properties === 'object' ? event.properties : null;
  const part = (event.type === 'message.part.updated' && props?.part) || event.part || {};
  const events = [];
  const sessionId = event.sessionID || props?.sessionID || part.sessionID;
  if (sessionId) events.push({ type: 'session', sessionId: String(sessionId) });

  // OpenCode marks system reminders and injected context parts as synthetic/ignored;
  // T3 Code drops these so internal envelopes never render into the assistant bubble.
  if (part.ignored === true || part.synthetic === true) return events;

  if (event.type === 'message.part.delta' && props && (props.field === 'text' || !props.field) && typeof props.delta === 'string') {
    const id = String(props.partID || 'text');
    const partType = partTypes.get(id) || 'text';
    if (props.delta) events.push({ type: partType === 'reasoning' ? 'thinking' : 'text', delta: props.delta });
    return events;
  }

  if (event.type === 'session.status' && props?.status?.type === 'retry') {
    const st = props.status;
    const delayMs = Number.isFinite(Number(st.next)) ? Math.max(0, Number(st.next) - Date.now()) : undefined;
    events.push({
      type: 'retry',
      attempt: Math.max(1, Number(st.attempt) || 1),
      message: String(st.message || 'Retrying provider request…').slice(0, 400),
      ...(delayMs !== undefined ? { delayMs } : {})
    });
    return events;
  }
  if (event.type === 'retry' || event.type === 'session.retry.scheduled') {
    const data = props || event;
    const errText = data.error ? openCodeErrorMessage({ error: data.error }) : '';
    const msg = String(data.message || errText || 'Retrying provider request…').slice(0, 400);
    events.push({
      type: 'retry',
      attempt: Math.max(1, Number(data.attempt) || 1),
      message: msg,
      ...(Number.isFinite(Number(data.delayMs)) ? { delayMs: Math.max(0, Number(data.delayMs)) } : {})
    });
    return events;
  }
  if (event.type === 'message.updated' && props?.info?.error) {
    events.push({ type: 'error', message: openCodeErrorMessage({ error: props.info.error }) });
    return events;
  }

  const pushTextLike = (kind, rawId, keyId, nextText, directDelta) => {
    partTypes.set(rawId, kind);
    const previous = state.text.get(keyId) || '';
    let delta = '';
    if (typeof directDelta === 'string' && directDelta.length > 0) {
      delta = directDelta;
      state.text.set(keyId, typeof nextText === 'string' ? nextText : previous + delta);
    } else if (typeof nextText === 'string') {
      if (nextText === previous) return;
      delta = previous && nextText.startsWith(previous) ? nextText.slice(previous.length) : nextText;
      state.text.set(keyId, nextText);
    }
    if (delta) events.push({ type: kind === 'reasoning' ? 'thinking' : 'text', delta });
  };

  if (event.type === 'text' || part.type === 'text') {
    const rawId = String(part.id || 'text');
    pushTextLike('text', rawId, rawId, part.text, part.delta ?? event.delta);
  } else if (event.type === 'reasoning' || part.type === 'reasoning') {
    const rawId = String(part.id || 'text');
    pushTextLike('reasoning', rawId, 'reasoning:' + rawId, part.text, part.delta ?? event.delta);
  } else if (event.type === 'tool_use' || part.type === 'tool' || part.type === 'tool_use') {
    const id = String(part.callID || part.id || 'tool');
    const name = String(part.tool || part.name || 'tool');
    const input = part.state?.input || part.input || {};
    const status = part.state?.status || '';
    const prev = state.tools.get(id);
    if (!prev) {
      state.tools.set(id, { status: 'running', name, input, outLen: 0 });
      events.push({ type: 'tool-start', id, name, input });
    } else if (!status || status === 'running' || status === 'pending') {
      const partialRaw = part.state?.output ?? part.state?.metadata?.output;
      const partial = typeof partialRaw === 'string' ? partialRaw : '';
      const outDelta = partial.length > (prev.outLen || 0) ? partial.slice(prev.outLen || 0) : '';
      if (outDelta) prev.outLen = partial.length;
      const hasNewInput = input && Object.keys(input).length > 0 && JSON.stringify(input) !== JSON.stringify(prev.input || {});
      if (hasNewInput) prev.input = input;
      if (hasNewInput || outDelta) {
        events.push({
          type: 'tool-update',
          id,
          ...(hasNewInput ? { input } : {}),
          ...(outDelta ? { outputDelta: outDelta } : {})
        });
      }
    }
    if (status && status !== 'running' && status !== 'pending') {
      const output = formatOpenCodeToolOutput(name, part.state?.output ?? part.state?.metadata?.output ?? part.state?.error ?? '');
      const isError = Boolean(part.state?.error) || status === 'error';
      const diff = extractToolDiff(name, input, part.state?.metadata);
      const exitCode = extractToolExitCode(part.state?.metadata, part.state?.output, isError);
      state.tools.delete(id);
      events.push({
        type: 'tool-end',
        id,
        output,
        isError,
        ...(diff ? { diff } : {}),
        ...(exitCode !== undefined ? { exitCode } : {})
      });
    }
  } else if (event.type === 'tool_result' || (part.type === 'tool' && part.state?.status && part.state.status !== 'running')) {
    const id = String(part.callID || part.id || 'tool');
    const prev = state.tools.get(id);
    const name = String(part.tool || part.name || prev?.name || 'tool');
    const input = part.state?.input || part.input || prev?.input || {};
    const output = formatOpenCodeToolOutput(name, part.state?.output ?? part.output ?? part.state?.error ?? '');
    const isError = Boolean(part.state?.error);
    const diff = extractToolDiff(name, input, part.state?.metadata);
    const exitCode = extractToolExitCode(part.state?.metadata, part.state?.output ?? part.output, isError);
    state.tools.delete(id);
    events.push({
      type: 'tool-end',
      id,
      output,
      isError,
      ...(diff ? { diff } : {}),
      ...(exitCode !== undefined ? { exitCode } : {})
    });
  } else if (event.type === 'step_finish' || part.type === 'step-finish') {
    const tokens = part.tokens || {};
    const usage = normalizeUsage({
      input_tokens: tokens.input, output_tokens: tokens.output,
      reasoning_tokens: tokens.reasoning,
      cache_read_input_tokens: tokens.cache?.read,
      cache_creation_input_tokens: tokens.cache?.write,
      cost_usd: part.cost
    });
    if (usage) events.push({ type: 'usage', usage });
  } else if (event.type === 'error' || event.type === 'session.error') {
    events.push({ type: 'error', message: openCodeErrorMessage(props ? { ...event, ...props } : event) });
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
    const args = ['run', '--thinking', '--format', 'json', '--model', model, '--archived'];
    if (sessionId) args.push('--session', sessionId);
    if (autoApprove) args.push('--auto');
    args.push(prompt);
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
    const state = { text: new Map(), tools: new Map(), partTypes: new Map() };
    const thinkSplitter = createThinkTagSplitter();
    const push = (event) => {
      if (event.type === 'text') {
        for (const piece of thinkSplitter.push(event.delta)) {
          queue.push(piece);
        }
        notify();
        return;
      }
      queue.push(event);
      notify();
    };
    const pushLine = (line) => { for (const event of parseOpenCodeEvent(line, state)) push(event); };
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
      for (const piece of thinkSplitter.flush()) queue.push(piece);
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
