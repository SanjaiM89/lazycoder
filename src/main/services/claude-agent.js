// Thin, testable wrapper around the Claude Agent SDK. It normalizes SDK
// messages into the event stream the LazyCoder shell already understands.
import fs from 'node:fs';
import path from 'node:path';
import { normalizeUsage } from '../../shared/tokens.js';

const READ_TOOLS = new Set(['Read', 'Glob', 'Grep', 'LS', 'NotebookRead', 'WebFetch', 'WebSearch', 'TodoWrite', 'Task', 'Agent']);
const WRITE_TOOLS = new Set(['Write', 'Edit', 'MultiEdit', 'NotebookEdit']);
const COMMAND_TOOLS = new Set(['Bash', 'BashOutput', 'KillShell']);

export function permissionDenial(permissions, toolName) {
  const perms = permissions || {};
  const name = String(toolName || '');
  if (READ_TOOLS.has(name)) return perms.read ? null : 'Reading the project is disabled in Access permissions.';
  if (WRITE_TOOLS.has(name)) return perms.write ? null : 'Editing files is disabled in Access permissions.';
  if (COMMAND_TOOLS.has(name)) return perms.commands ? null : 'Running commands is disabled in Access permissions.';
  return null;
}

export function resolveClaudeExecutable(explicit) {
  const candidates = [
    explicit,
    process.env.CLAUDE_CODE_PATH,
    path.join(process.env.HOME || '', '.local', 'bin', 'claude'),
    '/usr/local/bin/claude',
    '/usr/bin/claude'
  ].filter(Boolean);
  for (const candidate of candidates) {
    try { fs.accessSync(candidate, fs.constants.X_OK); return candidate; } catch { /* keep looking */ }
  }
  return null;
}

function toolResultText(content) {
  if (typeof content === 'string') return content;
  if (!Array.isArray(content)) return content === undefined ? '' : JSON.stringify(content);
  return content.map((block) => block?.type === 'text' ? block.text : JSON.stringify(block)).join('\n');
}

/** Map one SDK message to zero or more shell events. Exported for unit tests. */
export function normalizeSdkMessage(message, state = { seenTools: new Set() }) {
  const events = [];
  if (!message || typeof message !== 'object') return events;
  if (message.type === 'system' && message.subtype === 'init') {
    events.push({ type: 'init', sessionId: message.session_id, model: message.model || '', tools: message.tools || [] });
    return events;
  }
  if (message.type === 'stream_event') {
    const event = message.event || {};
    if (event.type === 'content_block_delta') {
      const delta = event.delta || {};
      if (delta.type === 'text_delta' && delta.text) events.push({ type: 'text', delta: delta.text });
      else if (delta.type === 'thinking_delta' && delta.thinking) events.push({ type: 'thinking', delta: delta.thinking });
    }
    return events;
  }
  if (message.type === 'assistant') {
    for (const block of message.message?.content || []) {
      if (block?.type !== 'tool_use') continue;
      if (state.seenTools.has(block.id)) continue;
      state.seenTools.add(block.id);
      events.push({ type: 'tool-start', id: block.id, name: block.name, input: block.input || {} });
    }
    return events;
  }
  if (message.type === 'user') {
    for (const block of message.message?.content || []) {
      if (block?.type !== 'tool_result') continue;
      events.push({ type: 'tool-end', id: block.tool_use_id, output: toolResultText(block.content), isError: Boolean(block.is_error) });
    }
    return events;
  }
  if (message.type === 'result') {
    events.push({
      type: 'result',
      sessionId: message.session_id,
      subtype: message.subtype,
      isError: Boolean(message.is_error) || String(message.subtype || '').startsWith('error'),
      text: typeof message.result === 'string' ? message.result : '',
      usage: normalizeUsage(message.usage ? { ...message.usage, cost_usd: message.total_cost_usd } : null),
      costUsd: Number(message.total_cost_usd) || 0,
      numTurns: Number(message.num_turns) || 0,
      durationMs: Number(message.duration_ms) || 0
    });
  }
  return events;
}

export class ClaudeAgent {
  constructor({ queryFn = null } = {}) {
    this.queryFn = queryFn;
  }

  async loadQuery() {
    if (this.queryFn) return this.queryFn;
    const mod = await import('@anthropic-ai/claude-agent-sdk');
    return mod.query;
  }

  async *run({ prompt, cwd, settings = {}, signal, resume = null, hooks = null, mcpServers = null, agents = null }) {
    const query = await this.loadQuery();
    const executable = this.queryFn ? 'injected' : resolveClaudeExecutable(settings.claudePath);
    if (!executable) throw new Error('Claude Code executable not found. Install Claude Code or set its path in Settings.');
    const controller = new AbortController();
    const onAbort = () => controller.abort();
    if (signal) {
      if (signal.aborted) controller.abort();
      else signal.addEventListener('abort', onAbort, { once: true });
    }
    try {
      const options = {
        cwd,
        abortController: controller,
        includePartialMessages: true,
        permissionMode: 'default',
        maxTurns: 60,
        settingSources: ['project'],
        pathToClaudeCodeExecutable: executable,        systemPrompt: {
          type: 'preset',
          preset: 'claude_code',
          append: 'You are running inside LazyCoder, a desktop coding workspace. Keep responses concise and use the workspace tools. '
            + 'If the task carries a goal round, keep working on that objective in this same session, verify the result, and ' +
            'end the final message with the single line GOAL_COMPLETE only when the whole objective is achieved. '
            + 'If work remains, leave the goal open and say what is left instead of claiming completion.'
        },
        canUseTool: async (toolName, input) => {
          const denial = permissionDenial(settings.permissions, toolName);
          return denial
            ? { behavior: 'deny', message: denial }
            : { behavior: 'allow', updatedInput: input };
        },
        env: { ...process.env, ...(settings.secrets || {}), ...(settings.claudeApiKey ? { ANTHROPIC_API_KEY: settings.claudeApiKey } : {}) }
      };
      if (settings.claudeModel) options.model = settings.claudeModel;
      if (resume) options.resume = resume;
      if (settings.sandbox !== false) options.sandbox = { enabled: true };
      if (hooks) options.hooks = hooks;
      if (mcpServers) options.mcpServers = mcpServers;
      if (agents) options.agents = agents;
      const state = { seenTools: new Set() };
      for await (const message of query({ prompt, options })) {
        for (const event of normalizeSdkMessage(message, state)) yield event;
      }
    } finally {
      signal?.removeEventListener('abort', onAbort);
    }
  }
}
