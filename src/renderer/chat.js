import { icon } from './icons.js';
import { renderMarkdown } from './markdown.js';

export function formatTime(ts) {
  try { return new Date(ts).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' }); }
  catch { return ''; }
}

export function messageElement(message, opts = {}) {
  const wrap = document.createElement('div');
  wrap.className = 'msg ' + message.role;
  wrap.dataset.id = message.id;

  const avatar = document.createElement('div');
  avatar.className = 'msg-avatar';
  if (message.role === 'assistant') {
    const img = document.createElement('img');
    img.src = '../../assets/icon.png';
    img.alt = '';
    avatar.appendChild(img);
  } else {
    avatar.textContent = 'You';
  }

  const body = document.createElement('div');
  body.className = 'msg-body';

  const role = document.createElement('div');
  role.className = 'msg-role';
  role.append(document.createTextNode(message.role === 'assistant' ? 'LazyCoder' : 'You'));
  const time = document.createElement('span');
  time.className = 'msg-time';
  time.textContent = formatTime(message.createdAt || Date.now());
  role.appendChild(time);

  const content = document.createElement('div');
  content.className = 'msg-content' + (message.role === 'assistant' ? ' md' : '');
  if (message.role === 'assistant') content.innerHTML = renderMarkdown(message.content || '');
  else content.textContent = message.content || '';

  const actions = document.createElement('div');
  actions.className = 'msg-actions';
  const copy = document.createElement('button');
  copy.className = 'icon-btn';
  copy.type = 'button';
  copy.title = 'Copy message';
  copy.innerHTML = icon('copy');
  copy.addEventListener('click', () => {
    navigator.clipboard.writeText(message.content || '').then(() => {
      copy.innerHTML = icon('check');
      setTimeout(() => { copy.innerHTML = icon('copy'); }, 1200);
    });
  });
  actions.appendChild(copy);

  body.append(role, content, actions);
  wrap.append(avatar, body);
  if (opts.streaming) wrap.dataset.streaming = 'true';
  return wrap;
}

export function updateStreamingMessage(el, message, done = false) {
  if (!el) return;
  const content = el.querySelector('.msg-content');
  if (!content) return;
  if (message.role === 'assistant') {
    content.innerHTML = renderMarkdown(message.content || '');
    if (!done) {
      const caret = document.createElement('span');
      caret.className = 'stream-caret';
      content.appendChild(caret);
    }
  } else {
    content.textContent = message.content || '';
  }
}

export function showWelcome(container, { hasWorkspace, onPick, hasApiKey }) {
  container.innerHTML = '';
  const wrap = document.createElement('div');
  wrap.className = 'welcome';
  wrap.innerHTML =
    '<img class="welcome-logo" src="../../assets/icon.png" alt="" />' +
    '<h1>Build with LazyCoder</h1>' +
    '<p>' + (hasApiKey
      ? 'Ask about your codebase, plan a change, or review a file. Your model, your endpoint.'
      : 'Connect an OpenAI-compatible model to start. Your key is stored locally and sent only to the endpoint you configure.') + '</p>';

  const grid = document.createElement('div');
  grid.className = 'suggestions';
  const items = [
    ['Explain this codebase', 'Map the workspace structure and main entry points.', 'files'],
    ['Review the open file', 'Find likely bugs, edge cases and risky code paths.', 'sparkle'],
    ['Write tests', 'Propose unit tests for the file you are viewing.', 'check'],
    ['Plan a feature', 'Break an idea into concrete implementation steps.', 'command']
  ];
  for (const [title, desc, iconName] of items) {
    const button = document.createElement('button');
    button.type = 'button';
    button.className = 'suggestion';
    button.innerHTML = '<span class="suggestion-icon">' + icon(iconName) + '</span><span><strong></strong><span class="desc"></span></span>';
    button.querySelector('strong').textContent = title;
    button.querySelector('.desc').textContent = desc;
    button.addEventListener('click', () => onPick(title));
    grid.appendChild(button);
  }
  wrap.appendChild(grid);
  if (!hasWorkspace) {
    const note = document.createElement('p');
    note.className = 'help';
    note.style.marginTop = '18px';
    note.textContent = 'Open a folder (Ctrl+O) to give the assistant workspace context.';
    wrap.appendChild(note);
  }
  container.appendChild(wrap);
}

export const SUGGESTION_PROMPTS = {
  'Explain this codebase': 'Summarize this workspace: its purpose, main entry points and how the modules fit together.',
  'Review the open file': 'Review the open file for likely bugs, edge cases and risky code paths. Be specific about line references.',
  'Write tests': 'Propose unit tests for the open file, covering the main branches and error cases.',
  'Plan a feature': 'Help me plan a feature for this workspace. Start by asking what I want to build.'
};
