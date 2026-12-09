import { icon } from './icons.js';
import { renderMarkdown, attachMarkdownExtras } from './markdown.js';
import { escapeHtml, formatTokens, formatExactTokens, openPopover } from './ui.js';
import { diffStats, unifiedDiff } from './diff.js';

const TOOL_LABELS = {
  list_files: 'Listing files', read_file: 'Reading file', search_files: 'Searching project',
  write_file: 'Writing file', run_command: 'Running command'
};

// Each tool kind gets its own glyph, like T3 Code: a write shows a pen, a
// running shell a terminal, a read a document.
const TOOL_ICONS = {
  list_files: 'folder', read_file: 'file', search_files: 'search', write_file: 'edit',
  run_command: 'terminal', read: 'file', write: 'edit', edit: 'edit', multiedit: 'edit',
  patch: 'diff', glob: 'search', grep: 'search', shell: 'terminal', bash: 'terminal',
  webfetch: 'globe', web_search: 'globe', task: 'cpu', goal_complete: 'target',
  create_goal: 'target', update_goal: 'target'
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

function reasoningBlockNode(text, streaming = false) {
  const details = document.createElement('details');
  details.className = 'reasoning-block';
  details.dataset.blockType = 'reasoning';
  details.dataset.text = text;
  if (streaming) details.open = true;
  details.innerHTML = '<summary class="reasoning-head"><span class="reasoning-chevron">' + icon('chevron-right', 10) + '</span>' +
    '<span class="reasoning-label">Thinking</span>' + (streaming ? '<span class="reasoning-dots"><i></i><i></i><i></i></span>' : '') + '</summary>' +
    '<div class="reasoning-body"><div class="reasoning-inner markdown">' + renderMarkdown(text) + '</div></div>';
  return details;
}

function updateReasoningBlock(node, text, streaming) {
  if (node.dataset.text === text) return;
  node.dataset.text = text;
  const inner = node.querySelector('.reasoning-inner');
  if (inner) {
    inner.innerHTML = renderMarkdown(text);
    attachMarkdownExtras(inner);
  }
  if (streaming) node.open = true;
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
  const arg = tool.args?.path || tool.args?.query || tool.args?.command || tool.args?.pattern || '';
  const shortArg = String(arg || '').replace(/\s+/g, ' ').slice(0, 76);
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
    chunk.open = !tool.diff.created;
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
    details.innerHTML = '<summary>Details</summary><div class="tool-output-body"><div class="tool-output-inner">' +
      (argsText ? '<div class="tool-detail-label">Arguments</div><pre>' + escapeHtml(argsText.slice(0, 4000)) + '</pre>' : '') +
      (outputText ? '<div class="tool-detail-label">Output</div><pre>' + escapeHtml(outputText) + '</pre>' : '') +
      '</div></div>';
    card.appendChild(details);
  }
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
      '<span class="working-text thinking-title">Thinking</span>' +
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
    const panel = body.querySelector('[data-thinking-panel]');
    panel?.addEventListener('click', (event) => {
      const head = event.target.closest('[data-tool-step]');
      if (!head) return;
      const id = head.dataset.toolStep;
      const set = article._openTools || (article._openTools = new Set());
      if (set.has(id)) set.delete(id); else set.add(id);
      head.closest('.tt')?.classList.toggle('open', set.has(id));
      head.setAttribute('aria-expanded', String(set.has(id)));
    });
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
  goal_complete: { icon: 'target', doing: 'Completing goal', did: 'Completed goal' }
};
const SHELL_TOOLS = new Set(['run_command', 'shell', 'bash']);

function toolMeta(tool) {
  return TOOL_META[tool.name] || { icon: 'command', doing: String(tool.name || 'Using tool'), did: String(tool.name || 'Tool') + ' finished' };
}

function toolArg(tool) {
  const arg = tool.args?.query || tool.args?.path || tool.args?.command || tool.args?.pattern || tool.args?.objective || '';
  return String(arg || '').replace(/\s+/g, ' ').slice(0, 120);
}

// The expandable body of a tool step: a file diff, a terminal transcript or a
// plain output preview - the same content the finished transcript keeps.
function toolBody(tool) {
  const output = String(tool.output || '').slice(0, 8000);
  if (tool.diff && (tool.diff.before || tool.diff.after)) {
    const unified = unifiedDiff(tool.diff.before || '', tool.diff.after || '', tool.diff.path || 'file', 1);
    const rows = unified.split('\n').slice(0, 40).map((line) => {
      const cls = line.startsWith('+++') || line.startsWith('---') || line.startsWith('@@') ? 'meta'
        : line.startsWith('+') ? 'add' : line.startsWith('-') ? 'del' : 'ctx';
      return '<div class="ln ' + cls + '"><span>' + escapeHtml(line || ' ') + '</span></div>';
    }).join('');
    return '<div class="tt-diff">' + rows + '</div>';
  }
  if (SHELL_TOOLS.has(tool.name)) {
    return '<div class="tt-term"><div class="tt-term-cmd"><span class="tt-prompt">$</span> ' + escapeHtml(String(tool.args?.command || '')) + '</div>' +
      (output ? '<pre class="tt-term-out">' + escapeHtml(output) + '</pre>' : '') + '</div>';
  }
  return output ? '<pre class="tt-pre">' + escapeHtml(output) + '</pre>' : '';
}

// Ordered activity of the turn: reasoning runs and tool calls, as the model
// produced them.
function thinkingSteps(parts = [], toolCalls = []) {
  const tools = new Map((toolCalls || []).map((tool) => [tool.id, tool]));
  const steps = [];
  let reasoning = '';
  const flushReasoning = (streaming = false) => {
    if (!reasoning.trim()) { reasoning = ''; return; }
    steps.push({ kind: 'reasoning', text: reasoning, streaming });
    reasoning = '';
  };
  for (const part of parts) {
    if (part.type === 'reasoning') { reasoning += part.text; continue; }
    flushReasoning();
    if (part.type === 'tool') {
      const tool = tools.get(part.id);
      if (tool) steps.push({ kind: 'tool', tool });
    }
  }
  flushReasoning(true);
  return steps;
}

function reasoningStepNode(step) {
  const node = document.createElement('div');
  node.className = 'thinking-step reasoning';
  node.innerHTML = '<span class="thinking-dot"><i class="thinking-spin"></i></span>' +
    '<div class="thinking-copy"><div class="thinking-reason"></div></div>';
  updateReasoningStep(node, step);
  return node;
}

function updateReasoningStep(node, step) {
  node.classList.toggle('active', Boolean(step.streaming));
  const reason = node.querySelector('.thinking-reason');
  if (!reason) return;
  // Same text node across updates: the reasoning streams without flicker.
  reason.textContent = step.text;
  if (step.streaming) {
    const caret = document.createElement('span');
    caret.className = 'thinking-caret';
    reason.appendChild(caret);
  }
}

function toolStepNode(tool, openSet) {
  const node = document.createElement('div');
  node.innerHTML = '<span class="thinking-dot"></span><div class="thinking-copy"><div class="tt' + (openSet.has(tool.id) ? ' open' : '') + '">' +
    '<button type="button" class="tt-head" data-tool-step="' + escapeHtml(tool.id || '') + '">' +
      '<span class="tt-icon"></span><b class="tt-verb"></b><code class="tt-arg"></code>' +
      '<span class="tt-status"></span><span class="tt-chev">' + icon('chevron-down', 9) + '</span>' +
    '</button><div class="tt-wrap"><div class="tt-body"></div></div></div></div>';
  updateToolStep(node, tool);
  return node;
}

// Updates a tool step in place: only the parts that changed are touched, so a
// running call keeps its spinner and animation while new events arrive.
function updateToolStep(node, tool) {
  const meta = toolMeta(tool);
  const running = tool.status === 'running';
  const failed = tool.status === 'failed';
  node.className = 'thinking-step tool' + (running ? ' active' : ' done') + (failed ? ' failed' : '');
  const dot = node.querySelector('.thinking-dot');
  if (dot) dot.innerHTML = running ? '<i class="thinking-spin"></i>' : '';
  node.querySelector('.tt-icon').innerHTML = icon(meta.icon, 12);
  node.querySelector('.tt-verb').textContent = running ? meta.doing : meta.did;
  node.querySelector('.tt-arg').textContent = toolArg(tool);
  node.querySelector('.tt-status').innerHTML = running
    ? '<i class="thinking-spin"></i>'
    : failed ? icon('alert', 11) : '<span class="tt-ok">' + icon('check', 11) + '</span>';
  const body = node.querySelector('.tt-body');
  const signature = (tool.status || '') + ':' + String(tool.output || '').length + ':' + (tool.diff ? 'd' : '');
  if (body && body.dataset.signature !== signature) {
    body.dataset.signature = signature;
    body.innerHTML = running && !tool.output
      ? '<div class="tt-skel"><i></i><i></i><i></i><b></b></div>'
      : toolBody(tool);
  }
}

const MAX_THINKING_STEPS = 8;

// Reconciles the activity list by key (tool id, reasoning index) instead of
// rebuilding it, so nothing flashes when another delta arrives.
function updateThinkingSteps(article, parts, toolCalls) {
  const host = article.querySelector('[data-thinking-steps]');
  if (!host) return;
  const panel = article.querySelector('[data-thinking-panel]');
  const steps = thinkingSteps(parts, toolCalls);
  if (!steps.length) {
    host.replaceChildren();
    panel?.classList.remove('has-steps');
    return;
  }
  panel?.classList.add('has-steps');
  const openSet = article._openTools || (article._openTools = new Set());
  const existing = new Map([...host.querySelectorAll('[data-step-key]')].map((node) => [node.dataset.stepKey, node]));
  const hidden = Math.max(0, steps.length - MAX_THINKING_STEPS);
  const nodes = [];
  steps.slice(hidden).forEach((step, offset) => {
    const index = hidden + offset;
    const key = step.kind === 'reasoning' ? 'reason:' + index : 'tool:' + step.tool.id;
    let node = existing.get(key);
    if (!node) {
      node = step.kind === 'reasoning' ? reasoningStepNode(step) : toolStepNode(step.tool, openSet);
      node.dataset.stepKey = key;
    } else if (step.kind === 'reasoning') updateReasoningStep(node, step);
    else updateToolStep(node, step.tool);
    nodes.push(node);
  });
  let more = host.querySelector('.thinking-more');
  if (hidden) {
    if (!more) { more = document.createElement('div'); more.className = 'thinking-more'; }
    more.textContent = '+' + hidden + ' earlier step' + (hidden === 1 ? '' : 's');
  } else if (more) {
    more.remove();
    more = null;
  }
  host.replaceChildren(...(more ? [more] : []), ...nodes);
}

export function updateAssistantStream(article, parts, toolCalls) {
  const contentEl = article.querySelector('.msg-content');
  if (!contentEl) return;
  ensureWorkingLine(article);
  updateThinkingSteps(article, parts, toolCalls);
  // Reasoning and tool activity live in the thinking panel while streaming;
  // the final render (renderMessage) shows them in place again.
  const blocks = messageBlocks({ parts, toolCalls }).filter((block) => block.type !== 'reasoning' && block.type !== 'tools');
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
