import { createSSEParser, chunkText } from './sse.js';
import { normalizeUsage, mergeUsage } from '../../shared/tokens.js';
const MAX_CONTEXT_CHARS = 24000;
const MAX_TRANSCRIPT_CHARS = 240000;
const DEFAULT_MAX_TOOL_ROUNDS = 25;
const MAX_TOOL_ROUNDS_CEILING = 200;
const MAX_TOOL_RESULT = 24000;

function authHeaders(settings) {
  const headers = { 'Content-Type': 'application/json' };
  if (settings.apiKey) headers.Authorization = 'Bearer ' + settings.apiKey;
  return headers;
}

function endpoint(settings, suffix) {
  return settings.baseUrl.replace(/\/+$/, '') + suffix;
}

// Transient provider failures (rate limits, gateway hiccups) abort a whole
// goal round if they are not retried. Retry only statuses that are safe to
// repeat, with a short bounded backoff that still honours the abort signal.
const RETRYABLE_STATUS = new Set([408, 409, 425, 429, 500, 502, 503, 504]);

function waitForRetry(signal, delay) {
  return new Promise((resolve, reject) => {
    if (signal?.aborted) { reject(Object.assign(new Error('Generation stopped'), { name: 'AbortError' })); return; }
    const timer = setTimeout(() => { signal?.removeEventListener('abort', onAbort); resolve(); }, delay);
    const onAbort = () => { clearTimeout(timer); reject(Object.assign(new Error('Generation stopped'), { name: 'AbortError' })); };
    signal?.addEventListener('abort', onAbort, { once: true });
  });
}

async function fetchWithRetry(url, init, { signal, retries = 2, onRetry = null } = {}) {
  for (let attempt = 0; ; attempt += 1) {
    let res;
    try {
      res = await fetch(url, { ...init, signal });
    } catch (err) {
      if (signal?.aborted || err?.name === 'AbortError' || attempt >= retries) throw err;
      const delay = Math.min(400 * 2 ** attempt, 4000);
      onRetry?.({ attempt: attempt + 1, message: err.message || 'Network error', delayMs: delay });
      await waitForRetry(signal, delay);
      continue;
    }
    if (res.ok || attempt >= retries || !RETRYABLE_STATUS.has(res.status)) return res;
    const retryAfter = Number(res.headers.get('retry-after'));
    const delay = Number.isFinite(retryAfter) && retryAfter > 0
      ? Math.min(retryAfter * 1000, 5000)
      : Math.min(400 * 2 ** attempt, 4000);
    onRetry?.({ attempt: attempt + 1, message: 'HTTP ' + res.status, delayMs: delay });
    res.body?.cancel().catch(() => {});
    await waitForRetry(signal, delay);
  }
}

export const AGENT_TOOLS = [
  {
    type: 'function',
    function: {
      name: 'list_files',
      description: 'List files and directories in the open workspace. Use an empty path for the workspace root.',
      parameters: {
        type: 'object', properties: { path: { type: 'string', description: 'Workspace-relative directory path' } },
        required: []
      }
    }
  },
  {
    type: 'function',
    function: {
      name: 'read_file',
      description: 'Read a UTF-8 text file from the open workspace.',
      parameters: {
        type: 'object', properties: { path: { type: 'string', description: 'Workspace-relative file path' } },
        required: ['path']
      }
    }
  },
  {
    type: 'function',
    function: {
      name: 'search_files',
      description: 'Search workspace file names and text content.',
      parameters: {
        type: 'object', properties: { query: { type: 'string', description: 'Literal search text' } },
        required: ['query']
      }
    }
  },
  {
    type: 'function',
    function: {
      name: 'write_file',
      description: 'Write a complete UTF-8 text file in the workspace. Only available when the user granted write permission. Always read the file first and preserve unrelated content.',
      parameters: {
        type: 'object', properties: {
          path: { type: 'string', description: 'Workspace-relative file path' },
          content: { type: 'string', description: 'Complete new file content' }
        },
        required: ['path', 'content']
      }
    }
  },
  {
    type: 'function',
    function: {
      name: 'run_command',
      description: 'Run a shell command in the workspace. Only available when the user granted command permission.',
      parameters: {
        type: 'object', properties: { command: { type: 'string', description: 'Command to run' } },
        required: ['command']
      }
    }
  }
];

export const PREVIEW_TOOLS = [
  {
    type: 'function',
    function: {
      name: 'preview_open',
      description: 'Open a multi-tab Chromium browser tab in the app preview panel at a given http/https URL (optionally reusing an existing tabId). Agents can open as many tabs as needed and close them with preview_close when done.',
      parameters: {
        type: 'object',
        properties: {
          url: { type: 'string', description: 'http:// or https:// URL (or bare host/localhost:port)' },
          tabId: { type: 'string', description: 'Optional existing tabId to reuse instead of creating a new tab' },
          reuseExistingTab: { type: 'boolean', description: 'Default false: open a new tab unless tabId is given' },
          open: { type: 'boolean', description: 'Show the preview panel to the user (default true)' }
        }
      }
    }
  },
  {
    type: 'function',
    function: {
      name: 'preview_list',
      description: 'List all currently open browser tabs (tabId, url, title, active, loading, owner).',
      parameters: { type: 'object', properties: {} }
    }
  },
  {
    type: 'function',
    function: {
      name: 'preview_navigate',
      description: 'Navigate a browser tab (by tabId, or the active tab) to a new URL and wait for load.',
      parameters: {
        type: 'object',
        properties: {
          tabId: { type: 'string', description: 'Optional tabId; defaults to the active tab' },
          url: { type: 'string', description: 'Target http:// or https:// URL' }
        },
        required: ['url']
      }
    }
  },
  {
    type: 'function',
    function: {
      name: 'preview_snapshot',
      description: 'Inspect the current DOM of a browser tab: returns URL, title, visible text excerpt, and clickable/input element refs (`e1`, `e2`, ...) for preview_act.',
      parameters: {
        type: 'object',
        properties: { tabId: { type: 'string', description: 'Optional tabId; defaults to active tab' } }
      }
    }
  },
  {
    type: 'function',
    function: {
      name: 'preview_act',
      description: 'Interact with a page in a browser tab using an element `ref` from preview_snapshot or a CSS `selector`.',
      parameters: {
        type: 'object',
        properties: {
          tabId: { type: 'string', description: 'Optional tabId; defaults to active tab' },
          action: { type: 'string', enum: ['click', 'type', 'select', 'press', 'scroll', 'hover'] },
          ref: { type: 'string', description: 'Element ref from preview_snapshot (e.g. e1)' },
          selector: { type: 'string', description: 'CSS selector fallback when ref is not used' },
          text: { type: 'string', description: 'Text to enter when action is type' },
          clear: { type: 'boolean', description: 'Clear existing value before typing' },
          value: { type: 'string', description: 'Option value or label when action is select' },
          key: { type: 'string', description: 'Key name when action is press (e.g. Enter)' },
          deltaX: { type: 'number' },
          deltaY: { type: 'number' }
        },
        required: ['action']
      }
    }
  },
  {
    type: 'function',
    function: {
      name: 'preview_evaluate',
      description: 'Evaluate JavaScript in a browser tab and return the JSON-serializable result.',
      parameters: {
        type: 'object',
        properties: {
          tabId: { type: 'string', description: 'Optional tabId; defaults to active tab' },
          expression: { type: 'string', description: 'JavaScript expression or function body to run in the page' }
        },
        required: ['expression']
      }
    }
  },
  {
    type: 'function',
    function: {
      name: 'preview_close',
      description: 'Close a browser tab by `tabId`, or pass `tabId: "agent"` to close all tabs opened by the agent (or `"all"` to close all tabs).',
      parameters: {
        type: 'object',
        properties: { tabId: { type: 'string', description: 'Tab ID to close, "agent" for all agent tabs, or "all"' } }
      }
    }
  }
];

// Goal tools mirror DeepSeek Harness's model-facing goal domain: the agent
// creates the goal itself for multi-step requests, reads it, and updates it
// (edit, resume, pause, complete, blocked).
export const GOAL_MANAGE_TOOLS = [
  {
    type: 'function',
    function: {
      name: 'create_goal',
      description: 'Create the task goal when the user asks for a multi-step outcome that should be tracked and continued automatically. The objective must be a concrete, verifiable completion condition inferred from the user request. Call it once, at the start of the work.',
      parameters: {
        type: 'object',
        properties: {
          objective: { type: 'string', description: 'Concrete completion objective inferred from the user request' },
          max_rounds: { type: 'number', description: 'Optional positive limit on automatic continuation rounds' }
        },
        required: ['objective']
      }
    }
  },
  {
    type: 'function',
    function: {
      name: 'get_goal',
      description: 'Read the current task goal, its phase and progress.',
      parameters: { type: 'object', properties: {} }
    }
  },
  {
    type: 'function',
    function: {
      name: 'update_goal',
      description: 'Update the current goal. Use resume to enable automatic continuation, pause to stop it, complete when the objective is fully achieved and verified, blocked when progress is persistently impossible, or edit to change the objective or round cap.',
      parameters: {
        type: 'object',
        properties: {
          action: { type: 'string', enum: ['edit', 'resume', 'pause', 'complete', 'blocked'], description: 'What to do with the goal' },
          objective: { type: 'string', description: 'Replacement objective; only with action edit' },
          max_rounds: { type: 'number', description: 'Replacement continuation cap; only with action edit' },
          reason: { type: 'string', description: 'Required for blocked: the concrete condition blocking progress. Optional summary for complete.' }
        },
        required: ['action']
      }
    }
  }
];

export const GOAL_TOOL = {
  type: 'function',
  function: {
    name: 'goal_complete',
    description: 'Mark the active goal as fully complete. Only call this after verifying every part of the goal is done.',
    parameters: {
      type: 'object',
      properties: { summary: { type: 'string', description: 'Short summary of what was accomplished' } },
      required: ['summary']
    }
  }
};

function systemPrompt(settings) {
  return [
    'You are Qoder, an agentic coding assistant inside a local desktop workspace.',
    'Help the user understand, modify and validate their project. Be direct and concise.',
    'Use Markdown. Put code in fenced blocks with a language tag.',
    'Never invent file contents. If you need project facts, call the provided tools instead of guessing.',
    'Before writing a file, read it. Preserve unrelated code and make focused changes.',
    'After changes, summarize what changed and how it can be validated.',
    'When a request needs several steps, call create_goal once with a concrete completion objective so the work can be tracked; mark it complete only after verifying the result.',
    'When a goal is active and the goal tools are unavailable in this engine, finish the final message of a completed round with the single line GOAL_COMPLETE only after verifying the objective is fully achieved; never claim completion without evidence.',
    'Use preview_open, preview_list, preview_navigate, preview_snapshot, preview_act, preview_evaluate, and preview_close when you need to inspect or interact with web pages; you can open multiple tabs and close tabs you opened with preview_close when finished.',
    settings.systemPrompt ? 'User instructions: ' + settings.systemPrompt : ''
  ].filter(Boolean).join(' ');
}

function messageChars(message) {
  let size = String(message.content || '').length;
  if (Array.isArray(message.tool_calls)) size += JSON.stringify(message.tool_calls).length;
  for (const attachment of message.attachments || []) {
    size += String(attachment.text || '').length + String(attachment.dataUrl || '').length;
  }
  return size;
}

/**
 * Select the newest complete turns that fit a character budget. Bounding by
 * size (and only at a user-message boundary) keeps long tool-using turns whole
 * instead of cutting the transcript after a fixed number of entries, which used
 * to separate an assistant `tool_calls` message from its results.
 */
export function selectTranscript(messages, budget = MAX_TRANSCRIPT_CHARS) {
  let total = 0;
  let start = messages.length;
  while (start > 0) {
    let turnStart = start - 1;
    while (turnStart > 0 && messages[turnStart].role !== 'user') turnStart -= 1;
    let size = 0;
    for (let index = turnStart; index < start; index += 1) size += messageChars(messages[index]);
    if (start < messages.length && total + size > budget) break;
    total += size;
    start = turnStart;
    if (turnStart === 0) break;
  }
  return messages.slice(start);
}

export function outboundMessages(messages, context, budget = MAX_TRANSCRIPT_CHARS) {
  const out = [];
  const trimmed = selectTranscript(messages, budget);
  // A window that starts inside a tool exchange would send a `tool` message
  // with no preceding assistant `tool_calls`; providers reject that, so drop
  // the orphaned results rather than failing the whole turn.
  while (trimmed.length && trimmed[0].role === 'tool') trimmed.shift();

  // Track open tool_call ids so we never send dangling tool_calls or orphan tool
  // results (mirrors DeepSeek Harness's tool-pairing balance & Claude Code's
  // missing tool_result recovery).
  let pendingCallIds = [];
  const flushMissingToolResults = () => {
    for (const id of pendingCallIds) {
      out.push({ role: 'tool', tool_call_id: id, content: 'Tool call did not complete.' });
    }
    pendingCallIds = [];
  };

  for (const message of trimmed) {
    if (message.role === 'tool') {
      const id = message.tool_call_id;
      if (!id || !pendingCallIds.includes(id)) continue;
      pendingCallIds = pendingCallIds.filter((pending) => pending !== id);
      out.push({ role: 'tool', tool_call_id: id, content: String(message.content || '').slice(0, MAX_TOOL_RESULT) });
      continue;
    }
    if (pendingCallIds.length) flushMissingToolResults();

    const toolCalls = Array.isArray(message.tool_calls) ? message.tool_calls : [];
    const attachments = Array.isArray(message.attachments) ? message.attachments : [];
    const hasImages = attachments.some((a) => a?.dataUrl && /^image\//.test(a.type || ''));
    const hasTextFiles = attachments.some((a) => Boolean(a?.text));
    if (!message.content && !hasImages && !hasTextFiles && !toolCalls.length) continue;

    if (message.role === 'user' && hasImages) {
      const parts = [];
      if (message.content) parts.push({ type: 'text', text: String(message.content) });
      for (const attachment of attachments) {
        if (attachment?.dataUrl && /^image\//.test(attachment.type || '')) {
          parts.push({ type: 'image_url', image_url: { url: attachment.dataUrl } });
        } else if (attachment?.text) {
          parts.push({ type: 'text', text: 'Attached file ' + (attachment.name || 'file') + ': ' + String(attachment.text).slice(0, 30000) });
        }
      }
      out.push({ role: 'user', content: parts });
    } else if (message.role === 'user' && hasTextFiles) {
      const blocks = [];
      if (message.content) blocks.push(String(message.content));
      for (const attachment of attachments) {
        if (attachment?.text) {
          blocks.push('Attached file ' + (attachment.name || 'file') + ':\n' + String(attachment.text).slice(0, 30000));
        }
      }
      out.push({ role: 'user', content: blocks.join('\n\n') });
    } else if (message.role === 'assistant') {
      const entry = { role: 'assistant', content: message.content ? String(message.content) : null };
      if (toolCalls.length) {
        entry.tool_calls = toolCalls;
        pendingCallIds = toolCalls.map((call) => call?.id).filter(Boolean);
      }
      if (message.reasoning_content) entry.reasoning_content = String(message.reasoning_content);
      out.push(entry);
    } else {
      out.push({ role: 'user', content: String(message.content || '') });
    }
  }
  if (pendingCallIds.length) flushMissingToolResults();
  return { out, context };
}

// Providers occasionally stream duplicate or empty call ids and blank names.
// Tool results must be matched back by id, so make every call addressable and
// drop the ones that cannot be executed.
function normalizeToolCalls(calls) {
  const seen = new Set();
  const out = [];
  (Array.isArray(calls) ? calls : []).forEach((call, index) => {
    if (!call) return;
    const name = String(call.function?.name || '').trim();
    if (!name) return;
    let id = String(call.id || '').trim() || 'call_' + index;
    while (seen.has(id)) id = id + '_' + index;
    seen.add(id);
    out.push({
      id,
      type: 'function',
      function: { name, arguments: String(call.function?.arguments ?? '{}') }
    });
  });
  return out;
}

function parseToolCalls(delta, state) {
  if (!Array.isArray(delta?.tool_calls)) return;
  for (const call of delta.tool_calls) {
    const index = Number.isInteger(call.index) ? call.index : 0;
    const current = state[index] || (state[index] = { id: '', type: 'function', function: { name: '', arguments: '' } });
    if (call.id) current.id = call.id;
    if (call.function?.name) current.function.name += call.function.name;
    if (call.function?.arguments) current.function.arguments += call.function.arguments;
  }
}

function isContextOverflowError(status, bodyText) {
  if (status === 413) return true;
  if (status !== 400) return false;
  return /context_length_exceeded|maximum context length|prompt is too long|too many tokens|context window|input length.*exceeds/i.test(String(bodyText || ''));
}

function abortError() {
  return Object.assign(new Error('Generation stopped'), { name: 'AbortError' });
}

export class ChatService {
  async testConnection(settings) {
    const controller = new AbortController();
    const timer = setTimeout(() => controller.abort(), 15000);
    try {
      const res = await fetch(endpoint(settings, '/models'), { headers: authHeaders(settings), signal: controller.signal });
      if (res.ok) {
        const body = await res.json().catch(() => ({}));
        const models = Array.isArray(body.data) ? body.data.map((m) => m.id).filter(Boolean) : [];
        return { ok: true, models: models.slice(0, 80) };
      }
      if (res.status === 401 || res.status === 403) return { ok: false, error: 'Authentication failed (' + res.status + ')' };
      if (res.status === 404) return { ok: true, models: [], note: 'Endpoint reachable; /models is not exposed' };
      return { ok: false, error: 'Endpoint returned HTTP ' + res.status };
    } catch (err) {
      return { ok: false, error: err.name === 'AbortError' ? 'Connection timed out' : 'Could not reach endpoint: ' + err.message };
    } finally {
      clearTimeout(timer);
    }
  }

  async request({ settings, messages, context, signal, onDelta, onReasoning, onRetry, tools, transcriptBudget = MAX_TRANSCRIPT_CHARS, overflowAttempted = false }) {
    if (!settings.apiKey) {
      const err = new Error('No API key configured. Open Settings, then Models, to connect a provider.');
      err.code = 'not_configured';
      throw err;
    }
    if (signal?.aborted) throw abortError();
    const prepared = outboundMessages(messages, context, transcriptBudget);
    const outbound = [{ role: 'system', content: systemPrompt(settings) }];
    if (context) {
      const contextLimit = overflowAttempted ? Math.floor(MAX_CONTEXT_CHARS / 3) : MAX_CONTEXT_CHARS;
      outbound.push({ role: 'system', content: 'Workspace file context:\n\n' + String(context).slice(0, contextLimit) });
    }
    outbound.push(...prepared.out);

    const payload = {
      model: settings.model,
      messages: outbound,
      stream: true,
      stream_options: { include_usage: true },
      temperature: Number.isFinite(settings.temperature) ? settings.temperature : 0.7
    };
    if (Number.isInteger(settings.maxTokens) && settings.maxTokens > 0) payload.max_tokens = settings.maxTokens;
    if (settings.reasoningEffort && settings.reasoningEffort !== 'auto') payload.reasoning_effort = settings.reasoningEffort;
    if (tools && tools.length) { payload.tools = tools; payload.tool_choice = 'auto'; }

    const res = await fetchWithRetry(endpoint(settings, '/chat/completions'), {
      method: 'POST', headers: authHeaders(settings), body: JSON.stringify(payload)
    }, { signal, onRetry });
    if (!res.ok) {
      const text = await res.text().catch(() => '');
      if (!overflowAttempted && isContextOverflowError(res.status, text)) {
        return this.request({
          settings, messages, context, signal, onDelta, onReasoning, tools,
          transcriptBudget: Math.max(16000, Math.floor(transcriptBudget / 3)),
          overflowAttempted: true
        });
      }
      const err = new Error('Request failed (' + res.status + '): ' + text.slice(0, 400));
      err.code = 'http_error';
      throw err;
    }
    const contentType = res.headers.get('content-type') || '';
    if (!contentType.includes('text/event-stream')) {
      let body;
      try { body = await res.json(); }
      catch { throw new Error('The provider returned an unreadable response'); }
      const message = body?.choices?.[0]?.message;
      const text = message?.content || '';
      const thought = message?.reasoning_content || message?.reasoning || '';
      if (thought) onReasoning?.(thought);
      if (text) onDelta?.(text);
      return { content: text, reasoning: thought, toolCalls: normalizeToolCalls(message?.tool_calls), finishReason: body?.choices?.[0]?.finish_reason || 'stop', usage: body?.usage || null };
    }

    let full = '';
    let reasoning = '';
    let finishReason = 'stop';
    let usage = null;
    const toolState = [];
    const parser = createSSEParser((event) => {
      if (event.type === 'data') {
        if (event.data?.usage) usage = event.data.usage;
        const choice = event.data?.choices?.[0];
        if (choice?.finish_reason) finishReason = choice.finish_reason;
        const delta = chunkText(event.data);
        if (delta) { full += delta; onDelta?.(delta); }
        const thought = choice?.delta?.reasoning_content || choice?.delta?.reasoning;
        if (thought) { reasoning += thought; onReasoning?.(thought); }
        parseToolCalls(choice?.delta, toolState);
      } else if (event.type === 'error') {
        throw new Error(event.message);
      }
    });
    const reader = res.body.getReader();
    const decoder = new TextDecoder();
    try {
      while (true) {
        const { done, value } = await reader.read();
        if (done) break;
        parser.push(decoder.decode(value, { stream: true }));
      }
      parser.flush();
    } finally {
      // Release the socket when the turn was stopped early; an aborted fetch
      // leaves the body locked until it is cancelled.
      reader.cancel().catch(() => {});
    }
    return {
      content: full,
      reasoning,
      toolCalls: normalizeToolCalls(toolState),
      finishReason,
      usage
    };
  }

  async send({ settings, messages, context, signal, onDelta }) {
    const result = await this.request({ settings, messages, context, signal, onDelta });
    return result.content;
  }

  async runAgent({ settings, messages, context, signal, onDelta, onReasoning, onTool, onRetry, executeTool }) {
    // Preserve attachments: outboundMessages() turns image/text attachments
    // into multimodal content parts. Flattening to {role, content} here would
    // silently drop images pasted into the composer.
    // Keep tool_calls and tool_call_id: a history that replays a past tool
    // exchange is invalid for the provider if the assistant call is dropped
    // while its `tool` result remains.
    const apiMessages = messages.map((m) => ({
      role: m.role,
      content: m.content || '',
      attachments: m.attachments || [],
      ...(Array.isArray(m.tool_calls) && m.tool_calls.length ? { tool_calls: m.tool_calls } : {}),
      ...(m.tool_call_id ? { tool_call_id: m.tool_call_id } : {})
    }));
    let finalText = '';
    let totalUsage = null;
    let finishReason = 'stop';
    let lastSignature = '';
    let repeatCount = 0;
    // The cap is a safety valve, not a work limit: long tasks legitimately need
    // dozens of tool rounds, so it is configurable per user.
    const maxRounds = Math.max(1, Math.min(MAX_TOOL_ROUNDS_CEILING,
      Number(settings.maxToolRounds) || DEFAULT_MAX_TOOL_ROUNDS));
    for (let round = 0; round < maxRounds; round += 1) {
      if (signal?.aborted) throw abortError();
      const allTools = [...AGENT_TOOLS, ...PREVIEW_TOOLS];
      const allow = Array.isArray(settings.tools) ? allTools.filter((tool) => settings.tools.includes(tool.function.name)) : allTools;
      const goalActive = typeof settings.isGoalActive === 'function' ? Boolean(settings.isGoalActive()) : Boolean(settings.goalActive);
      const goalTools = settings.goalTools === false ? [] : [...GOAL_MANAGE_TOOLS, ...(goalActive ? [GOAL_TOOL] : [])];
      const tools = settings.enableTools === false ? undefined : [...allow, ...goalTools];
      let roundContent = '';
      const result = await this.request({
        settings, messages: apiMessages, context, signal, tools,
        onDelta: (delta) => { roundContent += delta; onDelta?.(delta, round > 0 && roundContent === delta && Boolean(finalText)); },
        onReasoning,
        onRetry
      });
      totalUsage = mergeUsage(totalUsage, normalizeUsage(result.usage));
      if (result.content) finalText += (finalText ? '\n\n' : '') + result.content;
      finishReason = result.finishReason || finishReason;
      if (!result.toolCalls?.length || !executeTool) {
        return {
          content: finalText, toolCalls: [], usage: totalUsage, finishReason,
          ...(finishReason === 'length' ? { truncated: true } : {})
        };
      }
      // A truncated response can carry half-written tool arguments. Executing
      // them would overwrite a file with partial content, so stop the turn and
      // let the caller report the limit instead.
      if (finishReason === 'length') return { content: finalText, toolCalls: [], usage: totalUsage, finishReason, truncated: true };
      const batchSignature = result.toolCalls
        .map((call) => call.function.name + ':' + String(call.function.arguments || '').trim())
        .join('|');
      if (batchSignature === lastSignature) repeatCount += 1;
      else { lastSignature = batchSignature; repeatCount = 1; }
      if (repeatCount >= 4) {
        return { content: finalText, toolCalls: [], doomLoop: true, finishReason, usage: totalUsage };
      }
      const assistant = {
        role: 'assistant', content: result.content || null,
        ...(result.reasoning ? { reasoning_content: result.reasoning } : {}),
        tool_calls: result.toolCalls.map((call) => ({ id: call.id, type: 'function', function: { name: call.function.name, arguments: call.function.arguments || '{}' } }))
      };
      apiMessages.push(assistant);
      const doomLoop = repeatCount >= 3;
      for (const call of assistant.tool_calls) {
        if (signal?.aborted) throw abortError();
        let args = {};
        let argsError = null;
        try { args = JSON.parse(call.function.arguments || '{}'); }
        catch (err) { argsError = err.message; }
        onTool?.({ phase: 'start', id: call.id, name: call.function.name, args });
        let output;
        // Never run a tool with silently empty arguments: that would turn a
        // malformed write into a truncating write or a no-op command.
        if (argsError) {
          output = { error: 'Invalid tool arguments (not valid JSON): ' + argsError + '. Re-issue the call with valid JSON arguments.' };
        } else if (doomLoop) {
          output = { error: 'Repeated identical tool call detected (' + call.function.name + '). Change your approach, inspect a different input, or summarize your findings for the user.' };
        } else {
          try { output = await executeTool(call.function.name, args, signal); }
          catch (err) {
            if (err?.name === 'AbortError' || signal?.aborted) {
              onTool?.({ phase: 'end', id: call.id, name: call.function.name, args, output: 'Interrupted by user.', isError: true });
              throw abortError();
            }
            output = { error: err.message };
          }
        }
        const text = typeof output === 'string' ? output : JSON.stringify(output, null, 2);
        onTool?.({ phase: 'end', id: call.id, name: call.function.name, args, output: text.slice(0, 4000), isError: Boolean(output?.error) });
        apiMessages.push({ role: 'tool', tool_call_id: call.id, content: text.slice(0, MAX_TOOL_RESULT) });
      }
    }
    return { content: finalText, toolCalls: [], exhausted: true, finishReason, usage: totalUsage };
  }
}
