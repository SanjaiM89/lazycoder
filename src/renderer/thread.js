import { icon } from './icons.js';
import { renderMarkdown, attachMarkdownExtras } from './markdown.js';
import { escapeHtml, formatTokens, formatExactTokens, openPopover } from './ui.js';
import { diffStats, unifiedDiff } from './diff.js';

const TOOL_LABELS = {
  list_files: 'Listing files', read_file: 'Reading file', search_files: 'Searching project',
  write_file: 'Writing file', run_command: 'Running command',
  preview_open: 'Opening browser tab', preview_list: 'Listing browser tabs',
  preview_navigate: 'Navigating browser', preview_snapshot: 'Inspecting page',
  preview_act: 'Interacting with page', preview_evaluate: 'Evaluating in browser',
  preview_close: 'Closing browser tab'
};

// Each tool kind gets its own glyph, like T3 Code: a write shows a pen, a
// running shell a terminal, a read a document.
const TOOL_ICONS = {
  list_files: 'folder', read_file: 'file', search_files: 'search', write_file: 'edit',
  run_command: 'terminal', read: 'file', write: 'edit', edit: 'edit', multiedit: 'edit',
  patch: 'diff', glob: 'search', grep: 'search', shell: 'terminal', bash: 'terminal',
  webfetch: 'globe', web_search: 'globe', task: 'cpu', goal_complete: 'target',
  create_goal: 'target', update_goal: 'target',
  preview_open: 'monitor', preview_list: 'monitor', preview_navigate: 'globe',
  preview_snapshot: 'search', preview_act: 'command', preview_evaluate: 'terminal',
  preview_close: 'monitor'
};

export function threadEmpty() {
  return '<div class="thread-empty"><img src="../../assets/ui/discussion-empty-illustration-DYecMI49.webp" alt="">' +
    '<h3>Start a task</h3><p>Describe what you want to change. Qoder will explore the project and propose a diff.</p></div>';
}

// A compaction note replaces the older turns with a summary: it is shown as a
// card so the user can see what the model was handed after compaction.
function renderCompaction(message) {
  const meta = message.compaction || {};
  const summary = String(message.content || '').replace(/^\[Conversation compacted[^\]]*\]\s*/, '').trim();
  const el = document.createElement('article');
  el.className = 'message compaction';
  el.dataset.id = message.id;
  el.innerHTML = '<div class="compaction-card">' +
    '<div class="compaction-head">' + icon('refresh', 12) +
      '<span class="compaction-title">' + (meta.automatic ? 'Context compacted automatically' : 'Context compacted') + '</span>' +
      '<span class="compaction-meta">' + (meta.removed ? meta.removed + ' earlier messages' : 'Earlier messages') + (meta.summarized ? ' summarized' : ' removed') + '</span>' +
    '</div>' +
    (summary
      ? '<details class="compaction-body" open><summary>Summary</summary><div class="compaction-text markdown"></div></details>'
      : '<p class="compaction-empty">Earlier messages were removed to free context.</p>') +
    '</div>';
  if (summary) {
    const text = el.querySelector('.compaction-text');
    text.innerHTML = renderMarkdown(summary);
    attachMarkdownExtras(text);
  }
  return el;
}

export function renderMessage(message, options = {}) {
  if (message.compaction) return renderCompaction(message);
  const user = message.role === 'user';
  const el = document.createElement('article');
  el.className = 'message ' + message.role + (message.goalRound ? ' goal-round' : '') + (message.streaming ? ' streaming' : '');
  el.dataset.id = message.id;
  el.innerHTML = '<div class="msg-body"><div class="msg-content"></div><div class="msg-actions"></div></div>';
  if (!user && message.streaming) el.querySelector('.msg-body').insertAdjacentHTML('afterbegin', workingLine());
  else if (!user && !message.error && Number(message.timing?.durationMs) >= 1000) {
    el.querySelector('.msg-body').insertAdjacentHTML('afterbegin', workedLine(message.timing.durationMs));
  }
  const content = el.querySelector('.msg-content');
  if (user) {
    content.textContent = message.content || '';
    if (message.attachments?.length) content.appendChild(renderAttachments(message.attachments));
  } else {
    content.className += ' markdown';
    const blocks = messageBlocks(message);
    if (!blocks.length) content.innerHTML = '';
    for (const block of blocks) {
      if (block.type === 'text') content.appendChild(textBlockNode(block.text));
      else if (block.type === 'reasoning') content.appendChild(reasoningBlockNode(block.text));
      else if (block.type === 'retry') content.appendChild(retryNoteNode(block.retry));
      else content.appendChild(renderTools(block.tools));
    }
    content.appendChild(renderAssistantExtras(message, options));
    if (message.usage) content.appendChild(renderUsagePill(message.usage, message.timing));
    attachMarkdownExtras(el);
  }
  const actions = el.querySelector('.msg-actions');
  if (message.content) actions.appendChild(actionButton('copy', 'Copy', async () => {
    await window.qoder.app.copy(message.content);
    options.onCopied?.();
  }));
  if (!user && !message.streaming) actions.appendChild(actionButton('refresh', 'Retry', () => options.onRetry?.(message)));
  if (options.onDelete) actions.appendChild(actionButton('trash', 'Delete', () => options.onDelete(message)));
  return el;
}

// A message is an ordered list of blocks: text segments and runs of tool
// calls, in the order the agent produced them. Older messages without a
// `parts` list fall back to "text, then tools".
function messageBlocks(message) {
  const toolsById = new Map((message.toolCalls || []).map((tool) => [tool.id, tool]));
  const blocks = [];
  const pushTool = (tool) => {
    const last = blocks[blocks.length - 1];
    if (last && last.type === 'tools') last.tools.push(tool);
    else blocks.push({ type: 'tools', tools: [tool] });
  };
  if (Array.isArray(message.parts) && message.parts.length) {
    for (const part of message.parts) {
      if (part.type === 'text') {
        const last = blocks[blocks.length - 1];
        if (last && last.type === 'text') last.text += part.text;
        else blocks.push({ type: 'text', text: part.text });
      } else if (part.type === 'reasoning') {
        const last = blocks[blocks.length - 1];
        if (last && last.type === 'reasoning') last.text += part.text;
        else blocks.push({ type: 'reasoning', text: part.text });
      } else if (part.type === 'retry') {
        blocks.push({ type: 'retry', retry: part });
      } else if (part.type === 'tool') {
        pushTool(toolsById.get(part.id) || { id: part.id, name: 'tool', status: 'done' });
      }
    }
  } else {
    if (message.content) blocks.push({ type: 'text', text: message.content });
    for (const tool of message.toolCalls || []) pushTool(tool);
  }
  return blocks.filter((block) => block.type !== 'text' || block.text.trim());
}

function retryNoteNode(retry) {
  const el = document.createElement('div');
  el.className = 'retry-inline';
  const delay = Number.isFinite(Number(retry?.delayMs)) && retry.delayMs > 0
    ? ' (' + (retry.delayMs >= 1000 ? (retry.delayMs / 1000).toFixed(1) + 's' : retry.delayMs + 'ms') + ')'
    : '';
  el.innerHTML = icon('refresh', 11) + '<span>Retrying (attempt ' + Number(retry?.attempt || 1) + ')' + escapeHtml(delay) +
    (retry?.message ? ': ' + escapeHtml(retry.message) : '') + '</span>';
  return el;
}

function reasoningBlockNode(text, streaming = false) {
  const details = document.createElement('details');
  details.className = 'reasoning-block';
  details.dataset.blockType = 'reasoning';
  details.dataset.text = text;
  details.open = false;
  details.innerHTML = '<summary class="reasoning-head"><span class="reasoning-chevron">' + icon('chevron-right', 10) + '</span>' +
    '<span class="reasoning-label">Thinking</span>' + (streaming ? '<span class="reasoning-dots"><i></i><i></i><i></i></span>' : '') + '</summary>' +
    '<div class="reasoning-body"><div class="reasoning-inner markdown">' + renderMarkdown(text) + '</div></div>';
  return details;
}

function updateReasoningBlock(node, text) {
  if (node.dataset.text === text) return;
  node.dataset.text = text;
  const inner = node.querySelector('.reasoning-inner');
  if (inner) {
    inner.innerHTML = renderMarkdown(text);
    attachMarkdownExtras(inner);
  }
}

function textBlockNode(text) {
  const node = document.createElement('div');
  node.className = 'msg-text markdown';
  node.dataset.blockType = 'text';
  node.dataset.text = text;
  node.innerHTML = renderMarkdown(text);
  attachMarkdownExtras(node);
  return node;
}

function actionButton(iconName, label, handler) {
  const button = document.createElement('button');
  button.type = 'button';
  button.className = 'msg-action';
  button.innerHTML = icon(iconName, 11) + '<span>' + label + '</span>';
  button.addEventListener('click', handler);
  return button;
}

function renderAttachments(attachments) {
  const host = document.createElement('div');
  host.className = 'message-attachments';
  host.innerHTML = (attachments || []).map((file) => file.dataUrl
    ? '<img class="message-image" src="' + escapeHtml(file.dataUrl) + '" alt="' + escapeHtml(file.name) + '">'
    : '<span class="attachment">' + icon('file', 12) + '<span>' + escapeHtml(file.name) + '</span></span>').join('');
  return host;
}

export function renderTools(toolCalls) {
  const host = document.createElement('div');
  host.className = 'tool-stack';
  if (!toolCalls?.length) { host.hidden = true; return host; }
  const group = document.createElement('details');
  group.className = 'tool-group';
  group.open = true;
  const running = toolCalls.some((tool) => tool.status === 'running');
  group.innerHTML = '<summary class="tool-group-head"><span class="group-chevron">' + icon('chevron-right', 10) + '</span>' +
    '<span class="tool-group-label">Ran ' + toolCalls.length + ' tool' + (toolCalls.length === 1 ? '' : 's') + '</span>' +
    (running ? '<span class="tool-spinner"></span>' : '') + '</summary>' +
    '<div class="tool-group-body"><div class="tool-group-inner"></div></div>';
  const inner = group.querySelector('.tool-group-inner');
  toolCalls.forEach((tool, index) => inner.appendChild(renderTool(tool, index)));
  host.appendChild(group);
  return host;
}

export function renderTool(tool, index = 0) {
  const card = document.createElement('div');
  // Each card enters slightly after the one before it (see the CSS delay).
  card.style.setProperty('--tool-index', String(Math.max(0, Number(index) || 0)));
  const running = tool.status === 'running';
  const failed = !running && (tool.status === 'failed' || (tool.status !== 'done' && /"error"|Error:|failed/i.test(String(tool.output || ''))));
  card.className = 'tool-card ' + (running ? 'running' : 'done') + (failed ? ' failed' : '');
  card.dataset.toolId = tool.id || '';
  const arg = tool.args?.url || tool.args?.path || tool.args?.filePath || tool.args?.query || tool.args?.command || tool.args?.pattern || tool.args?.tabId || tool.title || '';
  const shortArg = String(arg || '').replace(/\s+/g, ' ').slice(0, 120);
  const statusIcon = running ? '<span class="tool-spinner"></span>' : icon(failed ? 'alert' : 'check', 12);
  const kindIcon = TOOL_ICONS[tool.name] || 'command';
  card.innerHTML = '<div class="tool-head"><span class="tool-icon">' + statusIcon + '</span>' +
    '<span class="tool-kind" data-icon="' + kindIcon + '">' + icon(kindIcon, 11) + '</span>' +
    '<span class="tool-name">' + escapeHtml(TOOL_LABELS[tool.name] || tool.name || 'Tool') + '</span>' +
    (shortArg ? '<code class="tool-arg" title="' + escapeHtml(arg) + '">' + escapeHtml(shortArg) + '</code>' : '') +
    (failed ? '<span class="tool-status">Failed</span>' : '') + '</div>';
  if (tool.diff && (tool.diff.before || tool.diff.after)) {
    const stats = diffStats(tool.diff.before || '', tool.diff.after || '');
    const unified = unifiedDiff(tool.diff.before || '', tool.diff.after || '', tool.diff.path || 'file', 2);
    const lines = unified.split('\n').slice(0, 60).map((line, lineIndex) => {
      const cls = line.startsWith('+++') || line.startsWith('---') ? 'meta' : line.startsWith('@@') ? 'hunk' : line.startsWith('+') ? 'add' : line.startsWith('-') ? 'del' : 'ctx';
      return '<span class="diff-line ' + cls + '" style="--line-index:' + lineIndex + '">' + escapeHtml(line || ' ') + '</span>';
    }).join('');
    const chunk = document.createElement('details');
    chunk.className = 'tool-diff';
    chunk.open = false;
    chunk.innerHTML = '<summary class="tool-diff-head">' + icon('diff', 11) + '<span class="tool-diff-path">' + escapeHtml(tool.diff.path || 'file') + '</span>' +
      '<span class="tool-diff-stats"><span class="add">+' + stats.additions + '</span><span class="del">-' + stats.deletions + '</span></span></summary>' +
      '<div class="tool-diff-body"><div class="tool-diff-inner"><pre>' + lines + '</pre></div></div>';
    card.appendChild(chunk);
  }
  const argsText = tool.args && Object.keys(tool.args).length ? JSON.stringify(tool.args, null, 2) : '';
  const outputText = tool.output ? String(tool.output).slice(0, 5000) : '';
  if (argsText || outputText) {
    const details = document.createElement('details');
    details.className = 'tool-output';
    details.open = false;
    details.innerHTML = '<summary>Details</summary><div class="tool-output-body"><div class="tool-output-inner">' +
      (argsText ? '<div class="tool-detail-label">Arguments</div><pre>' + escapeHtml(argsText.slice(0, 4000)) + '</pre>' : '') +
      (outputText ? '<div class="tool-detail-label">Output</div><pre>' + escapeHtml(outputText) + '</pre>' : '') +
      '</div></div>';
    card.appendChild(details);
  }
  // Clicking the tool header row toggles its collapsed diff/output panels.
  card.addEventListener('click', (event) => {
    if (!event.target.closest?.('.tool-head')) return;
    const panels = [...card.querySelectorAll('details.tool-diff, details.tool-output')];
    if (!panels.length) return;
    const next = panels.some((panel) => !panel.open);
    for (const panel of panels) panel.open = next;
  });
  return card;
}

function renderUsagePill(usage, timing) {
  const total = Number(usage.totalTokens) || (Number(usage.inputTokens) || 0) + (Number(usage.outputTokens) || 0);
  const speed = Number(timing?.tokensPerSecond) || 0;
  const button = document.createElement('button');
  button.type = 'button';
  button.className = 'usage-pill';
  button.title = 'Token usage for this turn';
  button.innerHTML = icon('brackets', 10) + '<span>' + formatTokens(total) + ' tokens</span>' +
    (speed ? '<span class="usage-speed">' + speed.toFixed(1) + ' tok/s</span>' : '');
  button.addEventListener('click', (event) => {
    event.stopPropagation();
    const rows = [
      ['Input', usage.inputTokens],
      ['Cache read', usage.cacheReadTokens],
      ['Cache write', usage.cacheWriteTokens],
      ['Output', usage.outputTokens],
      ['Reasoning', usage.reasoningTokens],
      ['Total', total]
    ].filter(([, value]) => Number(value) > 0);
    if (timing) {
      if (timing.durationMs) rows.push(['Duration', formatDurationMs(timing.durationMs)]);
      if (timing.ttftMs !== null && timing.ttftMs !== undefined) rows.push(['First token', formatDurationMs(timing.ttftMs)]);
      if (speed) rows.push(['Speed', speed.toFixed(1) + ' tok/s']);
    }
    openPopover(button, '<div class="popover-title">Turn usage</div>' + rows.map(([label, value]) =>
      '<div class="usage-detail-row"><span>' + label + '</span><b>' + (typeof value === 'number' ? formatExactTokens(value) : value) + '</b></div>').join(''), { align: 'left' });
  });
  return button;
}

export function formatDurationMs(ms) {
  const value = Math.max(0, Number(ms) || 0);
  if (value < 1000) return Math.round(value) + ' ms';
  const seconds = value / 1000;
  if (seconds < 60) return seconds.toFixed(1) + ' s';
  const whole = Math.round(seconds);
  return Math.floor(whole / 60) + 'm ' + (whole % 60) + 's';
}

export function renderAssistantExtras(message, options = {}) {
  const frag = document.createDocumentFragment();
  if (message.error) {
    const error = document.createElement('div');
    error.className = 'error-card';
    error.innerHTML = icon('alert', 13) + '<span>' + escapeHtml(message.error) + '</span>';
    frag.appendChild(error);
  }
  if (message.canContinue) {
    const button = document.createElement('button');
    button.type = 'button';
    button.className = 'continue-btn';
    button.textContent = 'continue';
    button.addEventListener('click', () => options.onContinue?.(message));
    frag.appendChild(button);
  }
  if (message.changes?.length) frag.appendChild(renderChanges(message.changes, options));
  return frag;
}

export function renderChanges(changes, options = {}) {
  const card = document.createElement('div');
  card.className = 'changes-card';
  const totals = { additions: 0, deletions: 0 };
  const rows = changes.map((change) => {
    const stats = diffStats(change.before || '', change.after || '');
    if (!change.reverted) { totals.additions += stats.additions; totals.deletions += stats.deletions; }
    return '<div class="change-row" data-path="' + escapeHtml(change.path) + '">' +
      icon('file', 12) + '<span class="change-file">' + escapeHtml(change.path) + '</span>' +
      (change.reverted ? '<span class="change-badge">reverted</span>' : '') +
      '<span class="change-stats"><span class="add">+' + stats.additions + '</span><span class="del">-' + stats.deletions + '</span></span></div>';
  }).join('');
  const count = changes.filter((change) => !change.reverted).length;
  card.innerHTML = '<div class="changes-head"><span class="changes-glyph">' + icon('file', 14) + '</span>' +
    '<span class="changes-title"><strong>Edited ' + count + ' file' + (count === 1 ? '' : 's') + '</strong>' +
    '<span class="changes-stats"><span class="add">+' + totals.additions + '</span><span class="del">-' + totals.deletions + '</span></span></span>' +
    '<span class="spacer"></span>' +
    (count ? '<button type="button" class="pill-btn" data-undo>Undo</button>' : '') +
    '<button type="button" class="pill-btn" data-review>Review</button></div><div class="changes-rows">' + rows + '</div>';
  for (const row of card.querySelectorAll('[data-path]')) {
    row.addEventListener('click', () => options.onOpenChange?.(row.dataset.path));
  }
  card.querySelector('[data-undo]')?.addEventListener('click', () => options.onUndo?.());
  card.querySelector('[data-review]')?.addEventListener('click', () => options.onReview?.(changes[0]?.path));
  return card;
}

export function renderAssistantStream(message) {
  const article = document.createElement('article');
  article.className = 'message assistant streaming';
  article.dataset.id = message.id || 'streaming';
  article.innerHTML = '<div class="msg-body">' +
    '<div class="msg-content markdown"></div>' +
    '<div class="msg-actions"></div></div>';
  return article;
}

function workingLine() {
  return '<div class="working-line thinking-panel" data-thinking-panel>' +
    '<div class="thinking-head">' +
      '<span class="thinking-orb" aria-hidden="true"></span>' +
      '<span class="working-text thinking-title shim">Thinking\u2026</span>' +
      '<span class="thinking-time" data-working-text>0s</span>' +
    '</div>' +
    '<div class="thinking-steps" data-thinking-steps aria-live="polite"></div>' +
  '</div>';
}

// Elapsed time for the completed-turn line, e.g. "Worked for 1h 2m".
export function formatElapsed(ms) {
  const total = Math.max(0, Math.round(ms / 1000));
  const hours = Math.floor(total / 3600);
  const minutes = Math.floor((total % 3600) / 60);
  const seconds = total % 60;
  if (hours) return hours + 'h' + (minutes ? ' ' + minutes + 'm' : '');
  if (minutes) return minutes + 'm ' + seconds + 's';
  return seconds + 's';
}

function workedLine(ms) {
  return '<div class="worked-line"><span class="worked-icon">' + icon('check', 10) + '</span>' +
    '<span class="worked-text">Worked for ' + formatElapsed(ms) + '</span></div>';
}

function ensureWorkingLine(article) {
  if (!article.classList.contains('streaming')) return;
  const body = article.querySelector('.msg-body');
  if (!body) return;
  if (!body.querySelector('.working-line')) {
    body.insertAdjacentHTML('afterbegin', workingLine());
  }
}

// Tool kind metadata: glyph plus present/past verbs for the activity line.
const TOOL_META = {
  list_files: { icon: 'folder', doing: 'Listing files', did: 'Listed files' },
  search_files: { icon: 'search', doing: 'Searching project', did: 'Searched project' },
  read_file: { icon: 'file', doing: 'Reading file', did: 'Read file' },
  write_file: { icon: 'edit', doing: 'Writing file', did: 'Wrote file' },
  run_command: { icon: 'terminal', doing: 'Running command', did: 'Ran command' },
  read: { icon: 'file', doing: 'Reading file', did: 'Read file' },
  write: { icon: 'edit', doing: 'Writing file', did: 'Wrote file' },
  edit: { icon: 'edit', doing: 'Editing file', did: 'Edited file' },
  multiedit: { icon: 'edit', doing: 'Editing file', did: 'Edited file' },
  patch: { icon: 'diff', doing: 'Patching file', did: 'Patched file' },
  glob: { icon: 'search', doing: 'Searching files', did: 'Searched files' },
  grep: { icon: 'search', doing: 'Searching project', did: 'Searched project' },
  shell: { icon: 'terminal', doing: 'Running command', did: 'Ran command' },
  bash: { icon: 'terminal', doing: 'Running command', did: 'Ran command' },
  webfetch: { icon: 'globe', doing: 'Fetching page', did: 'Fetched page' },
  web_search: { icon: 'globe', doing: 'Searching the web', did: 'Searched the web' },
  task: { icon: 'cpu', doing: 'Running subagent', did: 'Ran subagent' },
  create_goal: { icon: 'target', doing: 'Setting goal', did: 'Set goal' },
  update_goal: { icon: 'target', doing: 'Updating goal', did: 'Updated goal' },
  goal_complete: { icon: 'target', doing: 'Completing goal', did: 'Completed goal' },
  preview_open: { icon: 'monitor', doing: 'Opening browser tab', did: 'Opened browser tab' },
  preview_list: { icon: 'monitor', doing: 'Listing browser tabs', did: 'Listed browser tabs' },
  preview_navigate: { icon: 'globe', doing: 'Navigating browser', did: 'Navigated browser' },
  preview_snapshot: { icon: 'search', doing: 'Inspecting page', did: 'Inspected page' },
  preview_act: { icon: 'command', doing: 'Acting on page', did: 'Acted on page' },
  preview_evaluate: { icon: 'terminal', doing: 'Evaluating in browser', did: 'Evaluated in browser' },
  preview_close: { icon: 'monitor', doing: 'Closing browser tab', did: 'Closed browser tab' }
};
const SHELL_TOOLS = new Set(['run_command', 'shell', 'bash']);

function toolMeta(tool) {
  return TOOL_META[tool.name] || { icon: 'command', doing: String(tool.name || 'Using tool'), did: String(tool.name || 'Tool') + ' finished' };
}

function toolArg(tool) {
  const arg = tool.args?.url || tool.args?.query || tool.args?.path || tool.args?.filePath || tool.args?.command || tool.args?.pattern || tool.args?.objective || tool.args?.tabId || tool.title || '';
  return String(arg || '').replace(/\s+/g, ' ').slice(0, 140);
}

const READ_TOOLS = new Set(['read_file', 'read', 'list_files', 'glob', 'grep', 'search_files']);
const EDIT_TOOLS = new Set(['write_file', 'write', 'edit', 'multiedit', 'patch', 'apply_patch']);

function toolStepStatusHtml(tool, running, failed) {
  if (running) return '<i class="thinking-spin"></i>';
  if (failed) return '<span class="tt-exit err">failed</span>';
  if (EDIT_TOOLS.has(tool.name) && tool.diff && (tool.diff.before || tool.diff.after)) {
    const stats = diffStats(tool.diff.before || '', tool.diff.after || '');
    return '<span class="tt-pl">+' + stats.additions + '</span><span class="tt-mi">\u2212' + stats.deletions + '</span>';
  }
  if (SHELL_TOOLS.has(tool.name)) {
    const code = Number.isFinite(Number(tool.exitCode)) ? Number(tool.exitCode) : 0;
    return '<span class="tt-exit' + (code !== 0 ? ' err' : '') + '">exit ' + code + '</span>';
  }
  if (READ_TOOLS.has(tool.name)) {
    const out = String(tool.output || '').trim();
    const lines = out ? out.split('\n').length : 0;
    return '<span class="tt-ok">' + icon('check', 11) + '</span>' +
      (lines ? '<span class="tt-meta">' + lines + ' line' + (lines === 1 ? '' : 's') + '</span>' : '');
  }
  return '<span class="tt-ok">' + icon('check', 11) + '</span>';
}

function toolStepStatusSig(tool, running, failed) {
  if (running) return 'run';
  if (failed) return 'fail';
  if (EDIT_TOOLS.has(tool.name) && tool.diff && (tool.diff.before || tool.diff.after)) {
    const stats = diffStats(tool.diff.before || '', tool.diff.after || '');
    return 'diff:' + stats.additions + ':' + stats.deletions;
  }
  if (SHELL_TOOLS.has(tool.name)) {
    return 'exit:' + (Number.isFinite(Number(tool.exitCode)) ? Number(tool.exitCode) : 0);
  }
  if (READ_TOOLS.has(tool.name)) {
    const out = String(tool.output || '').trim();
    return 'read:' + (out ? out.split('\n').length : 0);
  }
  return 'ok';
}

// Reconcile the expandable tool body in place so streaming terminal/diff/read
// lines slide in as they arrive without wiping or re-animating existing rows.
function syncToolStepBody(body, tool, running) {
  if (!body) return;
  const output = String(tool.output || '').slice(0, 8000);
  const state = body._bodyState || (body._bodyState = { mode: '', cmd: '', count: 0, sig: '' });

  if (!SHELL_TOOLS.has(tool.name) && running && !output && !(tool.diff && (tool.diff.before || tool.diff.after))) {
    if (state.mode !== 'skel') {
      state.mode = 'skel';
      state.count = 0;
      state.sig = 'skel';
      body.innerHTML = '<div class="tt-skel"><i></i><i></i><i></i><b></b></div>';
    }
    return;
  }

  if (tool.diff && (tool.diff.before || tool.diff.after)) {
    const sig = 'diff:' + (tool.diff.path || '') + ':' + (tool.diff.before || '').length + ':' + (tool.diff.after || '').length;
    if (state.sig === sig) return;
    state.sig = sig;
    const unified = unifiedDiff(tool.diff.before || '', tool.diff.after || '', tool.diff.path || 'file', 1);
    const lines = unified.split('\n').slice(0, 50);
    if (state.mode !== 'diff') {
      state.mode = 'diff';
      state.count = 0;
      body.innerHTML = '<div class="tt-diff"></div>';
    }
    const diffBox = body.querySelector('.tt-diff');
    if (lines.length < state.count) { diffBox.innerHTML = ''; state.count = 0; }
    for (let i = state.count; i < lines.length; i += 1) {
      const line = lines[i];
      const cls = line.startsWith('+++') || line.startsWith('---') || line.startsWith('@@') ? 'meta'
        : line.startsWith('+') ? 'add' : line.startsWith('-') ? 'del' : 'ctx';
      const gutter = cls === 'add' ? '+' : cls === 'del' ? '\u2212' : cls === 'meta' ? '@' : ' ';
      const text = cls === 'add' || cls === 'del' ? line.slice(1) : line;
      const row = document.createElement('div');
      row.className = 'ln ' + cls;
      row.style.animationDelay = Math.min(i - state.count, 16) * 28 + 'ms';
      row.innerHTML = '<span class="n">' + gutter + '</span><span>' + (escapeHtml(text) || '&nbsp;') + '</span>';
      diffBox.appendChild(row);
    }
    state.count = lines.length;
    return;
  }

  if (SHELL_TOOLS.has(tool.name)) {
    const cmdText = String(tool.args?.command || tool.title || '');
    const outLines = output ? output.replace(/\r\n/g, '\n').split('\n').slice(0, 80) : [];
    const skelActive = running && !output;
    const sig = 'term:' + cmdText + ':' + (skelActive ? 'skel' : 'out') + ':' + output.length + ':' + outLines.length;
    if (state.sig === sig) return;
    state.sig = sig;
    if (state.mode !== 'term') {
      state.mode = 'term';
      state.count = 0;
      state.cmd = '';
      body.innerHTML = '<div class="tt-term"><div class="tt-term-cmd"><span class="tt-prompt">$</span> <span class="tt-cmd-txt"></span></div><div class="tt-term-out"></div><div class="tt-term-skel"></div></div>';
    }
    if (state.cmd !== cmdText) {
      state.cmd = cmdText;
      const cmdEl = body.querySelector('.tt-cmd-txt');
      if (cmdEl) cmdEl.textContent = cmdText;
    }
    const skelEl = body.querySelector('.tt-term-skel');
    if (skelEl) {
      const wanted = skelActive ? '<div class="tt-skel"><i></i><i></i><b></b></div>' : '';
      if (skelEl.dataset.active !== String(skelActive)) {
        skelEl.dataset.active = String(skelActive);
        skelEl.innerHTML = wanted;
      }
    }
    const outBox = body.querySelector('.tt-term-out');
    if (outBox) {
      const startIdx = outLines.length < state.count ? 0 : Math.max(0, state.count - 1);
      if (startIdx === 0 && outLines.length < state.count) outBox.innerHTML = '';
      while (outBox.children.length > startIdx) outBox.lastElementChild.remove();
      for (let i = startIdx; i < outLines.length; i += 1) {
        const line = outLines[i];
        const row = document.createElement('div');
        row.className = 'tl' + (/^(?:\u2713|PASS\b|Tests\b|\s*# pass\b)/.test(line) ? ' g' : '');
        if (i >= state.count) row.style.animationDelay = Math.min(i - state.count, 12) * 22 + 'ms';
        else row.style.animation = 'none';
        row.textContent = line || '\u00a0';
        outBox.appendChild(row);
      }
      state.count = outLines.length;
    }
    return;
  }

  if (READ_TOOLS.has(tool.name) && output) {
    const lines = output.replace(/\r\n/g, '\n').split('\n').slice(0, 60);
    const sig = 'read:' + output.length + ':' + lines.length;
    if (state.sig === sig) return;
    state.sig = sig;
    if (state.mode !== 'read') {
      state.mode = 'read';
      state.count = 0;
      body.innerHTML = '<div class="tt-read"></div>';
    }
    const readBox = body.querySelector('.tt-read');
    if (lines.length < state.count) { readBox.innerHTML = ''; state.count = 0; }
    for (let i = state.count; i < lines.length; i += 1) {
      const row = document.createElement('div');
      row.className = 'ln';
      row.style.animationDelay = Math.min(i - state.count, 16) * 20 + 'ms';
      row.innerHTML = '<span class="n">' + (i + 1) + '</span><span>' + (escapeHtml(lines[i]) || '&nbsp;') + '</span>';
      readBox.appendChild(row);
    }
    state.count = lines.length;
    return;
  }

  const sig = 'pre:' + output.length;
  if (state.sig === sig) return;
  state.sig = sig;
  state.mode = 'pre';
  state.count = 0;
  body.innerHTML = output ? '<pre class="tt-pre">' + escapeHtml(output) + '</pre>' : '';
}

// Trailing plain text sits below in `.msg-content`; any narration or reasoning
// emitted before/between tool calls renders in exact chronological order here.
function trailingTextStartIndex(parts = []) {
  let lastActivity = -1;
  for (let i = 0; i < parts.length; i += 1) {
    if (parts[i] && parts[i].type !== 'text') lastActivity = i;
  }
  return lastActivity + 1;
}

// Ordered activity of the turn: reasoning runs, intermediate narration, tool
// calls, and provider retries in exact execution order without hiding any step.
function thinkingSteps(parts = [], toolCalls = []) {
  const tools = new Map((toolCalls || []).map((tool) => [tool.id, tool]));
  const tailStart = trailingTextStartIndex(parts);
  const steps = [];
  let reasoning = '';
  let note = '';
  let reasoningIndex = 0;
  let noteIndex = 0;
  let retryIndex = 0;
  const flushReasoning = (streaming = false) => {
    if (!reasoning.trim()) { reasoning = ''; return; }
    steps.push({ kind: 'reasoning', key: 'reason:' + reasoningIndex, text: reasoning, streaming });
    reasoningIndex += 1;
    reasoning = '';
  };
  const flushNote = () => {
    if (!note.trim()) { note = ''; return; }
    steps.push({ kind: 'note', key: 'note:' + noteIndex, text: note });
    noteIndex += 1;
    note = '';
  };
  for (let i = 0; i < parts.length; i += 1) {
    const part = parts[i];
    if (!part) continue;
    if (part.type === 'reasoning') { flushNote(); reasoning += part.text; continue; }
    if (part.type === 'text' && i < tailStart) { flushReasoning(); note += part.text; continue; }
    flushReasoning();
    flushNote();
    if (part.type === 'tool') {
      const tool = tools.get(part.id);
      if (tool) steps.push({ kind: 'tool', key: 'tool:' + String(tool.id || steps.length), tool });
    } else if (part.type === 'retry') {
      steps.push({ kind: 'retry', key: 'retry:' + retryIndex, retry: part });
      retryIndex += 1;
    }
  }
  flushReasoning(true);
  return steps;
}

function noteStepNode(step) {
  const node = document.createElement('div');
  node.className = 'thinking-step note done';
  node.innerHTML = '<span class="thinking-dot"></span>' +
    '<div class="thinking-copy"><div class="thinking-note markdown"></div></div>';
  node._state = { text: '' };
  updateNoteStep(node, step);
  return node;
}

function updateNoteStep(node, step) {
  const state = node._state || (node._state = { text: '' });
  if (state.text === step.text) return;
  state.text = step.text;
  const el = node.querySelector('.thinking-note');
  if (el) {
    el.innerHTML = renderMarkdown(step.text);
    attachMarkdownExtras(el);
  }
}

function retryStepNode(step) {
  const node = document.createElement('div');
  node.className = 'thinking-step retry active';
  node.innerHTML = '<span class="thinking-dot"><i class="thinking-spin"></i></span>' +
    '<div class="thinking-copy"><div class="thinking-retry"></div></div>';
  node._state = { sig: '' };
  updateRetryStep(node, step);
  return node;
}

function updateRetryStep(node, step) {
  const state = node._state || (node._state = { sig: '' });
  const r = step.retry || {};
  const delay = Number.isFinite(Number(r.delayMs)) && r.delayMs > 0
    ? ' (' + (r.delayMs >= 1000 ? (r.delayMs / 1000).toFixed(1) + 's' : r.delayMs + 'ms') + ')'
    : '';
  const sig = String(r.attempt || 1) + ':' + delay + ':' + String(r.message || '');
  if (state.sig === sig) return;
  state.sig = sig;
  const el = node.querySelector('.thinking-retry');
  if (el) {
    el.innerHTML = '<strong class="shim">Retrying (attempt ' + Number(r.attempt || 1) + ')' + escapeHtml(delay) + '</strong>' +
      (r.message ? ' <span>' + escapeHtml(r.message) + '</span>' : '');
  }
}

function reasoningStepNode(step) {
  const node = document.createElement('div');
  node.className = 'thinking-step reasoning';
  node.innerHTML = '<span class="thinking-dot"></span>' +
    '<div class="thinking-copy"><div class="thinking-reason-box">' +
      '<button type="button" class="thinking-reason-head" aria-expanded="false">' +
        '<span class="thinking-step-title"></span>' +
        '<span class="thinking-reason-chev">' + icon('chevron-right', 11) + '</span>' +
      '</button>' +
      '<div class="thinking-reason-wrap"><div class="thinking-reason"><span class="thinking-reason-text"></span></div></div>' +
    '</div></div>';
  const box = node.querySelector('.thinking-reason-box');
  const head = node.querySelector('.thinking-reason-head');
  head?.addEventListener('click', () => {
    const next = !box.classList.contains('open');
    box.classList.toggle('open', next);
    head.setAttribute('aria-expanded', String(next));
  });
  node._state = { dotMode: '', streaming: null, text: '' };
  updateReasoningStep(node, step);
  return node;
}

function updateReasoningStep(node, step) {
  const state = node._state || (node._state = { dotMode: '', streaming: null, text: '' });
  const streaming = Boolean(step.streaming);
  const dotMode = streaming ? 'run' : 'done';
  if (state.dotMode !== dotMode) {
    state.dotMode = dotMode;
    node.classList.toggle('active', streaming);
    node.classList.toggle('done', !streaming);
    const dot = node.querySelector('.thinking-dot');
    if (dot) dot.innerHTML = streaming ? '<i class="thinking-spin"></i>' : '';
    const title = node.querySelector('.thinking-step-title');
    if (title) {
      title.className = 'thinking-step-title' + (streaming ? ' shim' : '');
      title.textContent = streaming ? 'Reasoning\u2026' : 'Thought';
    }
  }
  const reason = node.querySelector('.thinking-reason');
  const txt = node.querySelector('.thinking-reason-text');
  if (txt && state.text !== step.text) {
    state.text = step.text;
    txt.textContent = step.text;
  }
  if (reason && state.streaming !== streaming) {
    state.streaming = streaming;
    const existingCaret = reason.querySelector('.thinking-caret');
    if (streaming && !existingCaret) {
      const caret = document.createElement('span');
      caret.className = 'thinking-caret';
      reason.appendChild(caret);
    } else if (!streaming && existingCaret) {
      existingCaret.remove();
    }
  }
}

function toolStepNode(tool) {
  const node = document.createElement('div');
  node.className = 'thinking-step tool';
  node.innerHTML = '<span class="thinking-dot"></span><div class="thinking-copy"><div class="tt">' +
    '<button type="button" class="tt-head" data-tool-step="' + escapeHtml(tool.id || '') + '" aria-expanded="false">' +
      '<span class="tt-icon"></span><b class="tt-verb"></b><code class="tt-arg"></code>' +
      '<span class="tt-status"></span><span class="tt-chev">' + icon('chevron-right', 11) + '</span>' +
    '</button><div class="tt-wrap"><div class="tt-body"></div></div></div></div>';
  const tt = node.querySelector('.tt');
  const head = node.querySelector('.tt-head');
  head?.addEventListener('click', () => {
    const next = !tt.classList.contains('open');
    tt.classList.toggle('open', next);
    head.setAttribute('aria-expanded', String(next));
  });
  node._state = { dotMode: '', iconName: '', verb: '', verbRunning: null, arg: '', badgeSig: '' };
  updateToolStep(node, tool);
  return node;
}

// Updates a tool step in place: only fields whose value or phase changed are
// touched, so a running tool never restarts its spinner, shimmer, or entry animation.
function updateToolStep(node, tool) {
  const meta = toolMeta(tool);
  const running = tool.status === 'running';
  const failed = tool.status === 'failed';
  const state = node._state || (node._state = { dotMode: '', iconName: '', verb: '', verbRunning: null, arg: '', badgeSig: '' });
  const dotMode = running ? 'run' : failed ? 'fail' : 'done';
  if (state.dotMode !== dotMode) {
    state.dotMode = dotMode;
    node.classList.toggle('active', running);
    node.classList.toggle('done', !running);
    node.classList.toggle('failed', failed);
    const dot = node.querySelector('.thinking-dot');
    if (dot) dot.innerHTML = running ? '<i class="thinking-spin"></i>' : '';
  }
  if (state.iconName !== meta.icon) {
    state.iconName = meta.icon;
    const iconEl = node.querySelector('.tt-icon');
    if (iconEl) iconEl.innerHTML = icon(meta.icon, 12);
  }
  const verb = running ? meta.doing : meta.did;
  const verbEl = node.querySelector('.tt-verb');
  if (verbEl && (state.verb !== verb || state.verbRunning !== running)) {
    state.verb = verb;
    state.verbRunning = running;
    verbEl.textContent = verb;
    verbEl.classList.toggle('shim', running);
  }
  const arg = toolArg(tool);
  if (state.arg !== arg) {
    state.arg = arg;
    const argEl = node.querySelector('.tt-arg');
    if (argEl) {
      argEl.textContent = arg;
      argEl.title = arg;
    }
  }
  const badgeSig = toolStepStatusSig(tool, running, failed);
  if (state.badgeSig !== badgeSig) {
    state.badgeSig = badgeSig;
    const statusEl = node.querySelector('.tt-status');
    if (statusEl) statusEl.innerHTML = toolStepStatusHtml(tool, running, failed);
  }
  syncToolStepBody(node.querySelector('.tt-body'), tool, running);
}

// Reconciles ALL activity steps in place by stable key without hiding earlier
// commands or calling `replaceChildren`, so running animations never reset.
function updateThinkingSteps(article, parts, toolCalls) {
  const host = article.querySelector('[data-thinking-steps]');
  if (!host) return;
  const panel = article.querySelector('[data-thinking-panel]');
  const steps = thinkingSteps(parts, toolCalls);
  if (!steps.length) {
    if (host.firstChild) host.replaceChildren();
    panel?.classList.remove('has-steps');
    return;
  }
  panel?.classList.add('has-steps');
  const stepMap = article._stepNodes || (article._stepNodes = new Map());
  const desired = [];
  for (const step of steps) {
    let node = stepMap.get(step.key);
    if (!node) {
      if (step.kind === 'reasoning') node = reasoningStepNode(step);
      else if (step.kind === 'note') node = noteStepNode(step);
      else if (step.kind === 'retry') node = retryStepNode(step);
      else node = toolStepNode(step.tool);
      node.dataset.stepKey = step.key;
      stepMap.set(step.key, node);
    } else if (step.kind === 'reasoning') {
      updateReasoningStep(node, step);
    } else if (step.kind === 'note') {
      updateNoteStep(node, step);
    } else if (step.kind === 'retry') {
      updateRetryStep(node, step);
    } else {
      updateToolStep(node, step.tool);
    }
    desired.push(node);
  }
  const keep = new Set(desired);
  for (const child of [...host.children]) {
    if (!keep.has(child)) child.remove();
  }
  for (let i = 0; i < desired.length; i += 1) {
    const node = desired[i];
    const current = host.children[i] || null;
    if (current !== node) host.insertBefore(node, current);
  }
}

export function updateAssistantStream(article, parts, toolCalls) {
  const contentEl = article.querySelector('.msg-content');
  if (!contentEl) return;
  ensureWorkingLine(article);
  updateThinkingSteps(article, parts, toolCalls);
  // Activity steps (reasoning, intermediate narration, tools, retries) live in
  // chronological order in `.thinking-panel`; `.msg-content` streams the trailing answer.
  const tailParts = Array.isArray(parts) ? parts.slice(trailingTextStartIndex(parts)) : [];
  const blocks = messageBlocks({ parts: tailParts, toolCalls }).filter((block) => block.type === 'text');
  const existing = article._blocks || (article._blocks = []);
  if (!blocks.length) {
    contentEl.innerHTML = '';
    existing.length = 0;
    return;
  }
  for (let index = 0; index < blocks.length; index += 1) {
    const block = blocks[index];
    let node = existing[index];
    if (!node || node.dataset.blockType !== block.type) {
      if (node) node.remove();
      if (block.type === 'text') node = document.createElement('div');
      else if (block.type === 'reasoning') node = reasoningBlockNode(block.text, true);
      else node = document.createElement('div');
      node.dataset.blockType = block.type;
      if (block.type === 'text') node.className = 'msg-text markdown';
      else if (block.type === 'tools') node.className = 'tool-stack';
      existing[index] = node;
    }
    if (block.type === 'text') {
      if (node.dataset.text !== block.text) {
        node.dataset.text = block.text;
        node.innerHTML = renderMarkdown(block.text);
        attachMarkdownExtras(node);
      }
    } else if (block.type === 'reasoning') {
      updateReasoningBlock(node, block.text, true);
    } else {
      updateToolStack(node, block.tools);
    }
    const target = contentEl.children[index] || null;
    if (target !== node) contentEl.insertBefore(node, target);
  }
  for (let index = blocks.length; index < existing.length; index += 1) {
    existing[index]?.remove();
    existing[index] = null;
  }
  existing.length = blocks.length;
  // A caret marks the growing text tail; it never sits after a tool group.
  for (const caret of contentEl.querySelectorAll('.stream-caret')) caret.remove();
  const last = blocks[blocks.length - 1];
  if (last.type === 'text' && article.classList.contains('streaming')) {
    const node = existing[blocks.length - 1];
    const caret = document.createElement('span');
    caret.className = 'stream-caret';
    node.appendChild(caret);
  }
}

// Reconcile one tool group in place: cards are keyed by tool id, so a status
// change updates only that card and never replays the entry animation.
function updateToolStack(host, tools) {
  let group = host.querySelector('.tool-group');
  if (!group) {
    group = document.createElement('details');
    group.className = 'tool-group';
    group.open = true;
    group.innerHTML = '<summary class="tool-group-head"><span class="group-chevron">' + icon('chevron-right', 10) + '</span>' +
      '<span class="tool-group-label"></span><span class="tool-spinner"></span></summary>' +
      '<div class="tool-group-body"><div class="tool-group-inner"></div></div>';
    host.appendChild(group);
  }
  const running = tools.some((tool) => tool.status === 'running');
  const label = group.querySelector('.tool-group-label');
  const nextLabel = 'Ran ' + tools.length + ' tool' + (tools.length === 1 ? '' : 's');
  if (label.textContent !== nextLabel) {
    label.textContent = nextLabel;
    // Restart the bump so the header reacts every time the count grows.
    label.classList.remove('count-bump');
    void label.offsetWidth;
    label.classList.add('count-bump');
    clearTimeout(label._bumpTimer);
    label._bumpTimer = setTimeout(() => label.classList.remove('count-bump'), 340);
  }
  group.querySelector('.tool-spinner')?.classList.toggle('is-hidden', !running);
  const inner = group.querySelector('.tool-group-inner');
  let cursor = 0;
  for (const tool of tools) {
    let card = [...inner.children].find((child) => child.dataset.toolId === tool.id);
    if (!card) {
      card = renderTool(tool, cursor);
      inner.appendChild(card);
    } else {
      updateToolCard(card, tool);
    }
    if (inner.children[cursor] !== card) inner.insertBefore(card, inner.children[cursor] || null);
    cursor += 1;
  }
  while (inner.children.length > tools.length) inner.lastElementChild.remove();
}

function updateToolCard(card, tool) {
  const arg = tool.args?.path || tool.args?.query || tool.args?.command || tool.args?.pattern || '';
  const output = String(tool.output || '');
  const signature = [tool.name || '', tool.status || '', String(arg).slice(0, 76), Boolean(tool.diff), output.length, output.slice(0, 64), Object.keys(tool.args || {}).length].join(':');
  if (card.dataset.signature === signature) return;
  card.dataset.signature = signature;
  const wasRunning = card.classList.contains('running');
  const fresh = renderTool(tool);
  const open = card.querySelector('.tool-output')?.open;
  card.className = fresh.className;
  card.innerHTML = fresh.innerHTML;
  if (open) card.querySelector('.tool-output')?.setAttribute('open', '');
  // Only a call that actually finished pops; status refreshes on a finished
  // call stay still so re-renders never replay the animation.
  if (wasRunning && tool.status !== 'running') flashFinishedTool(card);
}

function flashFinishedTool(card) {
  card.classList.add('just-finished');
  clearTimeout(card._finishTimer);
  card._finishTimer = setTimeout(() => card.classList.remove('just-finished'), 900);
}

export function finalizeStream(article, message, options = {}) {
  const fresh = renderMessage(message, options);
  article.replaceWith(fresh);
  return fresh;
}

export function renderThread(threadEl, session, options = {}) {
  const inner = document.createElement('div');
  inner.className = 'thread-inner';
  inner.innerHTML = '';
  if (!session) { threadEl.innerHTML = threadEmpty(); return; }
  const messages = session.messages || [];
  if (!messages.length) {
    threadEl.innerHTML = threadEmpty();
    return;
  }
  const lastAssistant = [...messages].reverse().find((message) => message.role === 'assistant');
  for (const message of messages) {
    if (message.goalRound) continue;
    const enriched = message === lastAssistant && session.changes?.length ? { ...message, changes: session.changes } : message;
    inner.appendChild(renderMessage(enriched, options));
  }
  threadEl.innerHTML = '';
  threadEl.appendChild(inner);
  requestAnimationFrame(() => { threadEl.scrollTop = threadEl.scrollHeight; });
}
