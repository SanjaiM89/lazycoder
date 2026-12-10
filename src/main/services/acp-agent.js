// Agent Client Protocol (ACP) host for the locally installed `opencode` and
// `agy` CLIs. Instead of parsing their own JSON output, this module starts
// `opencode acp` / `agy acp` and acts as the ACP client: file reads, file
// writes, shell commands and permission decisions are requested from this app
// and executed by our workspace service, sandbox and change tracker.
import { spawn } from 'node:child_process';
import {
  createThinkTagSplitter,
  extractToolDiff,
  extractToolExitCode,
  stripOpenCodeEnvelope
} from './opencode-normalize.js';
import { sandboxCommand } from './sandbox.js';

const MAX_LINE = 32 * 1024 * 1024;

export function acpError(message, code) {
  const error = new Error(message);
  error.code = code;
  return error;
}

function contentText(content) {
  if (!content) return '';
  if (typeof content === 'string') return content;
  if (Array.isArray(content)) return content.map(contentText).filter(Boolean).join('\n');
  if (typeof content === 'object') {
    if (content.type === 'content' && content.content) return contentText(content.content);
    if (content.type === 'text' && typeof content.text === 'string') return content.text;
    if (content.type === 'resource_link') {
      const label = String(content.title || content.name || 'resource').trim();
      const description = typeof content.description === 'string' ? content.description.trim() : '';
      const uri = typeof content.uri === 'string' ? content.uri.trim() : '';
      const head = description ? `${label}: ${description}` : label;
      return uri ? `${head}\n${uri}` : head;
    }
    if (content.type === 'resource' && content.resource && typeof content.resource === 'object') {
      if (typeof content.resource.text === 'string') return content.resource.text;
      const mimeType = content.resource.mimeType ? ` (${content.resource.mimeType})` : '';
      const uri = content.resource.uri ? `: ${content.resource.uri}` : '';
      return `[ACP binary resource${mimeType}${uri}]`;
    }
    if (content.type === 'image') {
      const mimeType = content.mimeType || 'unknown type';
      const uri = content.uri ? `: ${content.uri}` : '';
      return `[ACP image (${mimeType})${uri}]`;
    }
    if (content.type === 'audio') {
      return `[ACP audio (${content.mimeType || 'unknown type'})]`;
    }
    if (typeof content.text === 'string') return content.text;
  }
  return '';
}

const ACP_KIND_TO_TOOL = {
  execute: 'shell',
  read: 'read',
  edit: 'edit',
  delete: 'edit',
  move: 'edit',
  search: 'glob',
  fetch: 'webfetch'
};

function canonicalAcpToolName(update, known = null) {
  if (update.name) return String(update.name);
  if (known?.name && known.name !== 'tool') return known.name;
  const title = typeof update.title === 'string' ? update.title.trim() : '';
  if (title && /^[A-Za-z][A-Za-z0-9_.:-]*$/.test(title)) return title;
  if (update.kind && ACP_KIND_TO_TOOL[update.kind]) return ACP_KIND_TO_TOOL[update.kind];
  return title || String(update.kind || 'tool');
}

function isMetadataOnlyOutput(raw) {
  if (!raw || typeof raw !== 'object' || Array.isArray(raw)) return false;
  const keys = Object.keys(raw);
  if (keys.length === 1 && keys[0] === 'metadata' && raw.metadata && typeof raw.metadata === 'object') {
    return raw.metadata.output === undefined && raw.metadata.text === undefined;
  }
  return false;
}

function toolOutputText(update) {
  const raw = update.rawOutput;
  let text = '';
  if (typeof raw === 'string') {
    text = raw;
  } else if (raw && typeof raw === 'object') {
    if (typeof raw.text === 'string') text = raw.text;
    else if (typeof raw.output === 'string') text = raw.output;
    else if (typeof raw.metadata?.output === 'string') text = raw.metadata.output;
    else if (Array.isArray(raw.content)) text = contentText(raw.content);
    else if (typeof raw.stdout === 'string' || typeof raw.stderr === 'string') {
      text = [raw.stdout, raw.stderr].filter(Boolean).join('\n');
    } else {
      const fromContent = contentText(update.content);
      text = fromContent || (isMetadataOnlyOutput(raw) ? '' : JSON.stringify(raw));
    }
  } else {
    text = contentText(update.content);
  }
  const name = String(update.name || update.kind || update.title || '');
  return stripOpenCodeEnvelope(text, name);
}

/**
 * Map one `session/update` payload to shell events. Exported for tests.
 * `state.tools` remembers which call ids have already been announced.
 */
export function normalizeAcpUpdate(update, state = { tools: new Map(), text: new Map() }) {
  const events = [];
  if (!update || typeof update !== 'object') return events;
  const textStore = state.text || (state.text = new Map());
  const pushCumulative = (type, key, nextText) => {
    if (!nextText) return;
    const prev = textStore.get(key) || '';
    const delta = prev && nextText.startsWith(prev) ? nextText.slice(prev.length) : nextText;
    textStore.set(key, nextText);
    if (delta) events.push({ type, delta });
  };
  const isTerminalStatus = (status) => status === 'completed' || status === 'done' || status === 'failed';
  const isFailedStatus = (status) => status === 'failed';
  switch (update.sessionUpdate) {
    case 'agent_message_chunk': {
      const delta = contentText(update.content);
      if (delta) events.push({ type: 'text', delta });
      break;
    }
    case 'agent_thought_chunk': {
      const delta = contentText(update.content);
      if (delta) events.push({ type: 'thinking', delta });
      break;
    }
    case 'agent_message': {
      const id = 'msg:' + String(update.messageId || 'default');
      pushCumulative('text', id, contentText(update.content));
      break;
    }
    case 'agent_thought': {
      const id = 'thought:' + String(update.messageId || 'default');
      pushCumulative('thinking', id, contentText(update.content));
      break;
    }
    case 'retry':
    case 'session_retry': {
      events.push({
        type: 'retry',
        attempt: Math.max(1, Number(update.attempt) || 1),
        message: String(update.message || update.reason || 'Retrying provider request…').slice(0, 400),
        ...(Number.isFinite(Number(update.delayMs)) ? { delayMs: Math.max(0, Number(update.delayMs)) } : {})
      });
      break;
    }
    case 'tool_call': {
      const id = String(update.toolCallId || '');
      if (!id) break;
      const name = canonicalAcpToolName(update);
      const input = update.rawInput || {};
      state.tools.set(id, { name, input, kind: update.kind || '' });
      events.push({
        type: 'tool-start',
        id,
        name,
        input,
        ...(update.title && update.title !== name ? { title: String(update.title) } : {})
      });
      if (isTerminalStatus(update.status)) {
        state.tools.delete(id);
        const isError = isFailedStatus(update.status);
        const diff = extractToolDiff(name, input, update._meta, update.content);
        const exitCode = extractToolExitCode(update._meta, update.rawOutput, isError);
        events.push({
          type: 'tool-end',
          id,
          output: toolOutputText(update).slice(0, 8000),
          isError,
          ...(diff ? { diff } : {}),
          ...(exitCode !== undefined ? { exitCode } : {})
        });
      }
      break;
    }
    case 'tool_call_content_chunk': {
      const id = String(update.toolCallId || '');
      if (!id) break;
      const text = update.content?.type === 'content'
        ? contentText(update.content.content)
        : update.content?.type === 'diff'
          ? (update.content.newText || '')
          : '';
      if (text) events.push({ type: 'tool-update', id, outputDelta: text });
      break;
    }
    case 'tool_call_update': {
      const id = String(update.toolCallId || '');
      if (!id) break;
      const known = state.tools.get(id);
      if (!known && !isTerminalStatus(update.status)) {
        const name = canonicalAcpToolName(update);
        const input = update.rawInput || {};
        state.tools.set(id, { name, input, kind: update.kind || '' });
        events.push({
          type: 'tool-start',
          id,
          name,
          input,
          ...(update.title && update.title !== name ? { title: String(update.title) } : {})
        });
        break;
      }
      if (known && !isTerminalStatus(update.status)) {
        const nextName = update.name ? String(update.name) : null;
        const nextTitle = update.title ? String(update.title) : null;
        const chunkOutput = contentText(update.content);
        if (nextName || nextTitle || update.rawInput || chunkOutput) {
          if (nextName) known.name = nextName;
          if (update.rawInput) known.input = update.rawInput;
          events.push({
            type: 'tool-update',
            id,
            ...(nextName ? { name: nextName } : {}),
            ...(nextTitle ? { title: nextTitle } : {}),
            ...(update.rawInput ? { input: update.rawInput } : {}),
            ...(chunkOutput ? { outputDelta: chunkOutput } : {})
          });
        }
        break;
      }
      if (isTerminalStatus(update.status)) {
        const name = canonicalAcpToolName(update, known);
        const input = update.rawInput || known?.input || {};
        if (!known) {
          events.push({
            type: 'tool-start',
            id,
            name,
            input,
            ...(update.title && update.title !== name ? { title: String(update.title) } : {})
          });
        }
        state.tools.delete(id);
        const isError = isFailedStatus(update.status);
        const diff = extractToolDiff(name, input, update._meta, update.content);
        const exitCode = extractToolExitCode(update._meta, update.rawOutput, isError);
        events.push({
          type: 'tool-end',
          id,
          output: toolOutputText(update).slice(0, 8000),
          isError,
          ...(diff ? { diff } : {}),
          ...(exitCode !== undefined ? { exitCode } : {})
        });
      }
      break;
    }
    default:
      break;
  }
  return events;
}

/**
 * Pick the ACP permission option that matches this app's Access permissions.
 * Reading is allowed by the read gate, edits by the write gate, and shell
 * execution by the command gate. Exported for tests.
 */
export function choosePermissionOption(permissions, toolCall, options) {
  const perms = permissions || {};
  const kind = String(toolCall?.kind || 'other');
  const required = kind === 'edit' || kind === 'delete' || kind === 'move'
    ? 'write'
    : kind === 'execute'
      ? 'commands'
      : 'read';
  const allowed = Boolean(perms[required]);
  const wanted = allowed ? ['allow_once', 'allow_always'] : ['reject_once', 'reject_always'];
  const list = Array.isArray(options) ? options : [];
  for (const type of wanted) {
    const option = list.find((entry) => entry && entry.kind === type);
    if (option) return { outcome: 'selected', optionId: option.optionId };
  }
  return { outcome: 'cancelled' };
}

/** Newline-delimited JSON-RPC transport over the agent's stdio. */
export class AcpConnection {
  constructor({ child, onRequest, onNotification, onExit }) {
    this.child = child;
    this.onRequest = onRequest;
    this.onNotification = onNotification;
    this.onExit = onExit;
    this.pending = new Map();
    this.order = [];
    this.nextId = 1;
    this.closed = false;
    this.buffer = '';
    this.killTimer = null;
    child.stdout.setEncoding('utf8');
    child.stdout.on('data', (chunk) => this.push(chunk));
    child.stderr.setEncoding('utf8');
    child.stderr.on('data', () => {});
    child.on('error', (err) => {
      this.closed = true;
      if (this.killTimer) { clearTimeout(this.killTimer); this.killTimer = null; }
      this.failAll(err);
    });
    child.on('exit', (code) => {
      this.closed = true;
      if (this.killTimer) { clearTimeout(this.killTimer); this.killTimer = null; }
      this.failAll(acpError('The agent exited with code ' + code + '.', 'acp_exit'));
      this.onExit?.(code);
    });
  }

  push(chunk) {
    this.buffer += chunk;
    if (this.buffer.length > MAX_LINE) {
      this.buffer = '';
      this.failAll(acpError('The agent exceeded the ACP line limit.', 'acp_protocol'));
      this.close();
      return;
    }
    let index;
    while ((index = this.buffer.indexOf('\n')) !== -1) {
      const line = this.buffer.slice(0, index).trim();
      this.buffer = this.buffer.slice(index + 1);
      if (line) this.receive(line);
    }
  }

  send(message) {
    if (this.closed) return false;
    try {
      this.child.stdin.write(JSON.stringify(message) + '\n');
      return true;
    } catch {
      return false;
    }
  }

  request(method, params, { timeoutMs = 60000 } = {}) {
    if (this.closed) return Promise.reject(acpError('The agent is not running.', 'acp_exit'));
    const id = this.nextId;
    this.nextId += 1;
    return new Promise((resolve, reject) => {
      const timer = timeoutMs > 0
        ? setTimeout(() => {
          this.pending.delete(id);
          this.order = this.order.filter((entry) => entry !== id);
          reject(acpError('The agent did not answer ' + method + ' in time.', 'acp_timeout'));
        }, timeoutMs)
        : null;
      timer?.unref?.();
      this.pending.set(id, { resolve, reject, timer });
      this.order.push(id);
      if (!this.send({ jsonrpc: '2.0', id, method, params })) {
        this.pending.delete(id);
        this.order = this.order.filter((entry) => entry !== id);
        if (timer) clearTimeout(timer);
        reject(acpError('The agent is not accepting requests.', 'acp_exit'));
      }
    });
  }

  notify(method, params) {
    this.send({ jsonrpc: '2.0', method, params });
  }

  respond(id, result) {
    this.send({ jsonrpc: '2.0', id, result });
  }

  respondError(id, code, message) {
    this.send({ jsonrpc: '2.0', id, error: { code, message } });
  }

  settle(entry, message) {
    if (entry.timer) clearTimeout(entry.timer);
    if (message.error) {
      entry.reject(acpError(String(message.error.message || 'The agent reported an error.'), 'acp_error'));
    } else {
      entry.resolve(message.result ?? {});
    }
  }

  receive(line) {
    let message;
    try { message = JSON.parse(line); } catch { return; }
    if (!message || typeof message !== 'object') return;
    if (typeof message.method === 'string') {
      if (message.id === undefined || message.id === null) {
        this.onNotification?.(message.method, message.params || {});
        return;
      }
      Promise.resolve()
        .then(() => this.onRequest?.(message.method, message.params || {}, message))
        .then((result) => this.respond(message.id, result === undefined ? {} : result))
        .catch((error) => this.respondError(message.id, -32000, error?.message || 'Client error'));
      return;
    }
    let entry = null;
    if (message.id !== undefined && message.id !== null) {
      entry = this.pending.get(message.id) || null;
      if (entry) this.pending.delete(message.id);
      this.order = this.order.filter((value) => value !== message.id);
    } else {
      // Some agents (agy) omit the id on responses; answer the oldest pending
      // request, which is the one that prompted them.
      while (!entry && this.order.length) {
        const next = this.order.shift();
        entry = this.pending.get(next) || null;
        if (entry) this.pending.delete(next);
      }
    }
    if (entry) this.settle(entry, message);
  }

  failAll(error) {
    for (const entry of this.pending.values()) {
      if (entry.timer) clearTimeout(entry.timer);
      entry.reject(error);
    }
    this.pending.clear();
    this.order = [];
  }

  close() {
    if (this.closed && this.killTimer) return;
    this.closed = true;
    try { this.child.kill('SIGTERM'); } catch { /* already gone */ }
    if (!this.killTimer) {
      this.killTimer = setTimeout(() => {
        this.killTimer = null;
        try { this.child.kill('SIGKILL'); } catch { /* gone */ }
      }, 800);
      this.killTimer.unref?.();
    }
  }
}

/**
 * Run one ACP turn. Yields the same event contract as the legacy adapters:
 * session, text, thinking, tool-start, tool-end, result.
 */
export class AcpAgent {
  constructor({ spawnFn = spawn } = {}) {
    this.spawnFn = spawnFn;
  }

  /**
   * Handshake only: initialize the agent and open a session, without sending a
   * prompt. Used by the engine status check and by tests.
   */
  async probe({ kind, cwd, executable, sessionId = null, sandbox = null, sandboxEnabled = false }) {
    const label = kind === 'antigravity' ? 'Antigravity' : 'OpenCode';
    if (!executable) throw acpError(label + ' CLI not found.', 'acp_unavailable');
    const wrapped = sandboxCommand(executable, ['acp'], sandbox, { enabled: sandboxEnabled, privateTmp: true });
    const child = this.spawnFn(wrapped.command, wrapped.args, {
      cwd,
      env: { ...process.env, ...wrapped.env, NO_COLOR: '1', TERM: 'dumb' },
      stdio: ['pipe', 'pipe', 'pipe']
    });
    const connection = new AcpConnection({ child, onRequest: () => ({}), onNotification: () => {} });
    try {
      const initialized = await connection.request('initialize', {
        protocolVersion: 1,
        clientCapabilities: { fs: { readTextFile: true, writeTextFile: true }, terminal: true },
        clientInfo: { name: 'LazyCoder', version: '0.6.2' }
      }, { timeoutMs: 45000 });
      let created = null;
      if (!sessionId) {
        created = await connection.request('session/new', { cwd, mcpServers: [] }, { timeoutMs: 60000 });
      }
      return {
        label,
        protocolVersion: initialized?.protocolVersion ?? null,
        agentInfo: initialized?.agentInfo || null,
        sessionId: created?.sessionId || sessionId,
        configOptions: Array.isArray(created?.configOptions) ? created.configOptions : []
      };
    } finally {
      connection.close();
    }
  }

  async *run({
    kind, prompt, cwd, executable, model = '', sessionId = null, handlers = {},
    mcpServers = [], signal, sandbox = null, sandboxEnabled = true, env = {}
  }) {
    const label = kind === 'antigravity' ? 'Antigravity' : 'OpenCode';
    if (!executable) throw acpError(label + ' CLI not found. Install it or set its binary path in Settings.', 'acp_unavailable');
    if (signal?.aborted) {
      const stop = new Error('Generation stopped');
      stop.name = 'AbortError';
      throw stop;
    }
    const wrapped = sandboxCommand(executable, ['acp'], sandbox, { enabled: sandboxEnabled, privateTmp: true });
    let child;
    try {
      child = this.spawnFn(wrapped.command, wrapped.args, {
        cwd,
        env: { ...process.env, ...env, ...wrapped.env, NO_COLOR: '1', TERM: 'dumb' },
        stdio: ['pipe', 'pipe', 'pipe']
      });
    } catch (error) {
      throw acpError(label + ' ACP could not start: ' + error.message, 'acp_unavailable');
    }

    const queue = [];
    const state = { tools: new Map(), text: new Map() };
    const thinkSplitter = createThinkTagSplitter();
    let wakeup = null;
    const notify = () => { const fn = wakeup; wakeup = null; fn?.(); };
    const push = (event) => {
      if (event.type === 'text') {
        for (const piece of thinkSplitter.push(event.delta)) queue.push(piece);
        notify();
        return;
      }
      queue.push(event);
      notify();
    };
    const session = { id: null };
    // `session/load` replays the stored transcript as updates. That history is
    // already in this app's transcript, so those events are dropped instead of
    // being appended to the current assistant message.
    let accepting = true;
    let aborted = false;
    let abortedAt = 0;
    let abortKillTimer = null;
    const connection = new AcpConnection({
      child,
      onNotification: (method, params) => {
        if (method !== 'session/update' || !accepting) return;
        if (session.id && params?.sessionId && params.sessionId !== session.id) return;
        for (const event of normalizeAcpUpdate(params?.update, state)) push(event);
      },
      onRequest: (method, params) => {
        if (aborted) {
          if (method === 'session/request_permission') return { outcome: { outcome: 'cancelled' } };
          throw acpError('Generation stopped', 'acp_cancelled');
        }
        return this.#handleClientRequest(method, params, handlers);
      }
    });

    const onAbort = () => {
      aborted = true;
      abortedAt = Date.now();
      if (session.id) connection.notify('session/cancel', { sessionId: session.id });
      abortKillTimer = setTimeout(() => {
        abortKillTimer = null;
        try { child.kill('SIGTERM'); } catch { /* gone */ }
      }, 1500);
      abortKillTimer.unref?.();
      notify();
    };
    signal?.addEventListener('abort', onAbort, { once: true });

    try {
      await connection.request('initialize', {
        protocolVersion: 1,
        clientCapabilities: {
          fs: { readTextFile: true, writeTextFile: true },
          terminal: true
        },
        clientInfo: { name: 'LazyCoder', version: '0.6.2' }
      }, { timeoutMs: 45000 });
    } catch (error) {
      if (abortKillTimer) { clearTimeout(abortKillTimer); abortKillTimer = null; }
      connection.close();
      signal?.removeEventListener('abort', onAbort);
      if (aborted) {
        const stop = new Error('Generation stopped');
        stop.name = 'AbortError';
        throw stop;
      }
      throw acpError(label + ' did not start an ACP session: ' + error.message, 'acp_unavailable');
    }

    let acpSessionId = null;
    if (sessionId) {
      accepting = false;
      try {
        await connection.request('session/load', { sessionId, cwd, mcpServers }, { timeoutMs: 30000 });
        acpSessionId = sessionId;
      } catch {
        acpSessionId = null;
      }
      queue.length = 0;
      state.tools.clear();
      accepting = true;
    }
    if (!acpSessionId) {
      let created;
      try {
        created = await connection.request('session/new', { cwd, mcpServers }, { timeoutMs: 60000 });
      } catch (error) {
        if (abortKillTimer) { clearTimeout(abortKillTimer); abortKillTimer = null; }
        connection.close();
        signal?.removeEventListener('abort', onAbort);
        if (aborted) {
          const stop = new Error('Generation stopped');
          stop.name = 'AbortError';
          throw stop;
        }
        throw acpError(label + ' could not create a session: ' + error.message, 'acp_unavailable');
      }
      acpSessionId = created?.sessionId || null;
      if (!acpSessionId) {
        if (abortKillTimer) { clearTimeout(abortKillTimer); abortKillTimer = null; }
        connection.close();
        signal?.removeEventListener('abort', onAbort);
        throw acpError(label + ' did not return an ACP session id.', 'acp_protocol');
      }
      // Honour the configured model when the agent exposes a model option.
      const options = Array.isArray(created?.configOptions) ? created.configOptions : [];
      const modelOption = options.find((option) => option && (option.id === 'model' || option.configId === 'model'));
      if (model && modelOption) {
        try {
          // The agent expects the option's plain value ("provider/model").
          await connection.request('session/set_config_option', {
            sessionId: acpSessionId, configId: 'model', value: model
          }, { timeoutMs: 10000 });
        } catch { /* the agent keeps its own default model */ }
      }
    }
    session.id = acpSessionId;
    push({ type: 'session', sessionId: acpSessionId });

    let promptFailed = null;
    let settled = false;
    const promptPromise = connection.request('session/prompt', {
      sessionId: acpSessionId,
      prompt: [{ type: 'text', text: String(prompt || '') }]
    }, { timeoutMs: 0 }).then(
      (value) => { settled = true; notify(); return value; },
      (error) => { settled = true; notify(); throw error; }
    );
    promptPromise.catch((error) => { promptFailed = error; });

    const waitNext = () => new Promise((resolve) => {
      if (queue.length || settled) { resolve(); return; }
      let timer = null;
      const doneWait = () => {
        if (timer) clearTimeout(timer);
        if (wakeup === doneWait) wakeup = null;
        resolve();
      };
      wakeup = doneWait;
      if (aborted) {
        const remaining = Math.max(10, 2000 - (Date.now() - abortedAt));
        timer = setTimeout(doneWait, remaining);
        timer.unref?.();
      }
    });

    try {
      while (true) {
        while (queue.length) yield queue.shift();
        if (settled) break;
        if (aborted && Date.now() - abortedAt >= 2000) break;
        await waitNext();
      }
      for (const piece of thinkSplitter.flush()) queue.push(piece);
      while (queue.length) yield queue.shift();
      if (aborted) {
        const stop = new Error('Generation stopped');
        stop.name = 'AbortError';
        throw stop;
      }
      if (promptFailed) throw promptFailed;
      const response = await promptPromise;
      const stopReason = response?.stopReason || 'end_turn';
      yield { type: 'result', stopReason, truncated: stopReason === 'max_tokens' };
    } finally {
      if (abortKillTimer) { clearTimeout(abortKillTimer); abortKillTimer = null; }
      signal?.removeEventListener('abort', onAbort);
      connection.close();
    }
  }

  #handleClientRequest(method, params, handlers) {
    switch (method) {
      case 'fs/read_text_file':
        if (!handlers.readTextFile) throw acpError('Reading files is not available.', 'acp_denied');
        return Promise.resolve(handlers.readTextFile(params)).then((content) => ({ content: String(content ?? '') }));
      case 'fs/write_text_file':
        if (!handlers.writeTextFile) throw acpError('Writing files is not available.', 'acp_denied');
        return Promise.resolve(handlers.writeTextFile(params)).then(() => ({}));
      case 'session/request_permission':
        if (handlers.permission) return Promise.resolve(handlers.permission(params));
        return { outcome: { outcome: 'cancelled' } };
      case 'terminal/create':
        if (!handlers.createTerminal) throw acpError('Running commands is not available.', 'acp_denied');
        return Promise.resolve(handlers.createTerminal(params));
      case 'terminal/output':
        if (!handlers.terminalOutput) throw acpError('Running commands is not available.', 'acp_denied');
        return Promise.resolve(handlers.terminalOutput(params));
      case 'terminal/wait_for_exit':
        if (!handlers.waitForExit) throw acpError('Running commands is not available.', 'acp_denied');
        return Promise.resolve(handlers.waitForExit(params));
      case 'terminal/kill':
        if (handlers.killTerminal) handlers.killTerminal(params);
        return {};
      case 'terminal/release':
        if (handlers.releaseTerminal) handlers.releaseTerminal(params);
        return {};
      default:
        throw acpError('Unsupported client method: ' + method, 'acp_method');
    }
  }
}
