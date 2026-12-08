import { createSSEParser, chunkText } from './sse.js';
import { normalizeUsage, mergeUsage } from '../../shared/tokens.js';
const MAX_CONTEXT_CHARS = 24000;
const MAX_MESSAGES = 40;
const MAX_TOOL_ROUNDS = 8;
const MAX_TOOL_RESULT = 24000;

function authHeaders(settings) {
  const headers = { 'Content-Type': 'application/json' };
  if (settings.apiKey) headers.Authorization = 'Bearer ' + settings.apiKey;
  return headers;
}

function endpoint(settings, suffix) {
  return settings.baseUrl.replace(/\/+$/, '') + suffix;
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
    settings.systemPrompt ? 'User instructions: ' + settings.systemPrompt : ''
  ].filter(Boolean).join(' ');
}

export function outboundMessages(messages, context) {
  const out = [];
  const trimmed = messages.slice(-MAX_MESSAGES);
  for (const message of trimmed) {
    if (message.role === 'tool') {
      if (!message.tool_call_id) continue;
      out.push({ role: 'tool', tool_call_id: message.tool_call_id, content: String(message.content || '').slice(0, MAX_TOOL_RESULT) });
      continue;
    }
    const toolCalls = Array.isArray(message.tool_calls) ? message.tool_calls : [];
    const hasAttachments = (message.attachments || []).length > 0;
    if (!message.content && !hasAttachments && !toolCalls.length) continue;
    if (message.role === 'user' && (message.attachments || []).some((a) => a.dataUrl)) {
      const parts = [];
      if (message.content) parts.push({ type: 'text', text: message.content });
      for (const attachment of message.attachments) {
        if (attachment.dataUrl && /^image\//.test(attachment.type || '')) {
          parts.push({ type: 'image_url', image_url: { url: attachment.dataUrl } });
        } else if (attachment.text) {
          parts.push({ type: 'text', text: 'Attached file ' + attachment.name + ': ' + String(attachment.text).slice(0, 30000) });
        }
      }
      out.push({ role: 'user', content: parts });
    } else if (message.role === 'assistant') {
      const entry = { role: 'assistant', content: message.content ? String(message.content) : null };
      if (toolCalls.length) entry.tool_calls = toolCalls;
      out.push(entry);
    } else {
      out.push({ role: 'user', content: String(message.content || '') });
    }
  }
  return { out, context };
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

export class ChatService {
  constructor() {
    this.controllers = new Map();
  }

  abort(requestId) {
    const controller = this.controllers.get(requestId);
    if (controller) { controller.abort(); this.controllers.delete(requestId); return true; }
    return false;
  }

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

  async request({ settings, messages, context, signal, onDelta, onReasoning, tools }) {
    if (!settings.apiKey) {
      const err = new Error('No API key configured. Open Settings, then Models, to connect a provider.');
      err.code = 'not_configured';
      throw err;
    }
    const prepared = outboundMessages(messages, context);
    const outbound = [{ role: 'system', content: systemPrompt(settings) }];
    if (context) outbound.push({ role: 'system', content: 'Workspace file context:\n\n' + String(context).slice(0, MAX_CONTEXT_CHARS) });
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

    const res = await fetch(endpoint(settings, '/chat/completions'), {
      method: 'POST', headers: authHeaders(settings), body: JSON.stringify(payload), signal
    });
    if (!res.ok) {
      const text = await res.text().catch(() => '');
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
      if (text) onDelta?.(text);
      return { content: text, toolCalls: message?.tool_calls || [], finishReason: body?.choices?.[0]?.finish_reason || 'stop', usage: body?.usage || null };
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
    while (true) {
      const { done, value } = await reader.read();
      if (done) break;
      parser.push(decoder.decode(value, { stream: true }));
    }
    parser.flush();
    return {
      content: full,
      reasoning,
      toolCalls: toolState.filter(Boolean).map((c) => ({ ...c, id: c.id || 'call_' + Math.random().toString(36).slice(2) })),
      finishReason,
      usage
    };
  }

  async send({ settings, messages, context, signal, onDelta }) {
    const result = await this.request({ settings, messages, context, signal, onDelta });
    return result.content;
  }

  async runAgent({ settings, messages, context, signal, onDelta, onReasoning, onTool, executeTool }) {
    // Preserve attachments: outboundMessages() turns image/text attachments
    // into multimodal content parts. Flattening to {role, content} here would
    // silently drop images pasted into the composer.
    const apiMessages = messages.map((m) => ({
      role: m.role,
      content: m.content || '',
      attachments: m.attachments || [],
      ...(m.tool_call_id ? { tool_call_id: m.tool_call_id } : {})
    }));
    let finalText = '';
    let totalUsage = null;
    for (let round = 0; round < MAX_TOOL_ROUNDS; round += 1) {
      const allow = Array.isArray(settings.tools) ? AGENT_TOOLS.filter((tool) => settings.tools.includes(tool.function.name)) : AGENT_TOOLS;
      const tools = settings.enableTools === false ? undefined : [...allow, ...GOAL_MANAGE_TOOLS, ...(settings.goalActive ? [GOAL_TOOL] : [])];
      const result = await this.request({ settings, messages: apiMessages, context, signal, onDelta, onReasoning, tools });
      totalUsage = mergeUsage(totalUsage, normalizeUsage(result.usage));
      if (result.content) finalText += (finalText ? '\n\n' : '') + result.content;
      if (!result.toolCalls?.length || !executeTool) return { content: finalText, toolCalls: [], usage: totalUsage };
      const assistant = {
        role: 'assistant', content: result.content || null,
        tool_calls: result.toolCalls.map((call) => ({ id: call.id, type: 'function', function: { name: call.function.name, arguments: call.function.arguments || '{}' } }))
      };
      apiMessages.push(assistant);
      for (const call of assistant.tool_calls) {
        let args = {};
        try { args = JSON.parse(call.function.arguments || '{}'); }
        catch { args = {}; }
        onTool?.({ phase: 'start', id: call.id, name: call.function.name, args });
        let output;
        try { output = await executeTool(call.function.name, args); }
        catch (err) { output = { error: err.message }; }
        const text = typeof output === 'string' ? output : JSON.stringify(output, null, 2);
        onTool?.({ phase: 'end', id: call.id, name: call.function.name, args, output: text.slice(0, 4000) });
        apiMessages.push({ role: 'tool', tool_call_id: call.id, content: text.slice(0, MAX_TOOL_RESULT) });
      }
    }
    return { content: finalText, toolCalls: [], exhausted: true, usage: totalUsage };
  }
}
