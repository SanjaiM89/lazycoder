import { icon } from './icons.js';
import { closePopover, escapeHtml, openPopover, formatTokens, formatExactTokens } from './ui.js';
import { formatDurationMs } from './thread.js';
import { pastedTextDisposition, nextPastedTextName, isPasteAsTextShortcut } from './paste.js';

const MODES = {
  agent: { label: 'Agent', icon: 'sparkle', hint: 'Explore, edit files and run commands' },
  ask: { label: 'Ask', icon: 'chat', hint: 'Answer using the project as context' }
};

const SLASH_COMMANDS = [
  { id: 'model', name: '/model', hint: 'Switch the model for this task' },
  { id: 'agent', name: '/agent', hint: 'Agent mode: explore, edit files and run commands' },
  { id: 'ask', name: '/ask', hint: 'Ask mode: read-only answers' },
  { id: 'compact', name: '/compact', hint: 'Summarize and shrink this conversation' },
  { id: 'clear', name: '/clear', hint: 'Clear this conversation' },
  { id: 'new', name: '/new', hint: 'Start a new task' },
  { id: 'goal', name: '/goal', hint: 'Set or edit the task goal' },
  { id: 'pin', name: '/pin', hint: 'Pin or unpin this task' },
  { id: 'rename', name: '/rename', hint: 'Rename this task' },
  { id: 'files', name: '/files', hint: 'Toggle the project files panel' },
  { id: 'terminal', name: '/terminal', hint: 'Toggle the terminal' },
  { id: 'settings', name: '/settings', hint: 'Open settings' },
  { id: 'theme', name: '/theme', hint: 'Switch light or dark theme' },
  { id: 'usage', name: '/usage', hint: 'Open the usage dashboard' },
  { id: 'help', name: '/help', hint: 'List the available commands' }
];

const COMMON_MODELS = ['gpt-4o-mini', 'gpt-4o', 'gpt-4.1-mini', 'claude-sonnet-4', 'claude-3-5-haiku', 'qwen2.5-coder-32b-instruct', 'deepseek-chat'];

// The main process caps an attachment data URL at 8 MiB. Base64 adds ~33%, so
// keep native clipboard images below 5 MiB to avoid a truncated data URL.
const MAX_PASTED_IMAGE_BYTES = 5 * 1024 * 1024;

export class Composer {
  constructor(options) {
    this.mount = options.mount;
    this.placeholder = options.placeholder || 'Describe a task, ask a question, or paste a file…';
    this.compact = Boolean(options.compact);
    this.onSubmit = options.onSubmit;
    this.onStop = options.onStop;
    this.onSettingsChanged = options.onSettingsChanged || (() => {});
    this.onOpenSettings = options.onOpenSettings || (() => {});
    this.onCommand = options.onCommand || (() => {});
    this.slashOpen = false;
    this.slashIndex = 0;
    this.slashMatches = [];
    this.getSettings = options.getSettings;
    this.busy = false;
    this.attachments = [];
    this.mode = 'agent';
    this.value = '';
    this.disabled = false;
    this.pasteAsText = false;
    this.render();
  }

  settings() { return this.getSettings?.() || {}; }

  render() {
    this.mount.innerHTML = '<form class="composer" autocomplete="off">' +
      '<div class="slash-menu is-hidden" data-slash-menu></div>' +
      '<div class="composer-attachments"></div>' +
      '<div class="composer-input-wrap"><textarea class="composer-input" rows="1" spellcheck="true" placeholder="' + escapeHtml(this.placeholder) + '"></textarea></div>' +
      '<div class="composer-bar">' +
        '<button type="button" class="composer-tool" data-act="attach" title="Add files">' + icon('paperclip', 14) + '</button>' +
        '<button type="button" class="composer-tool" data-act="access" title="Access permissions"><span data-access-icon>' + icon('shield', 13) + '</span><span data-access-label>Read</span><span class="caret">' + icon('chevron-down', 10) + '</span></button>' +
        '<div class="mode-switch" role="group" aria-label="Response mode">' +
          Object.entries(MODES).map(([key, mode]) => '<button type="button" class="mode-btn ' + (key === this.mode ? 'active' : '') + '" data-mode="' + key + '" title="' + mode.hint + '">' + icon(mode.icon, 12) + '<span>' + mode.label + '</span></button>').join('') +
        '</div>' +
        '<button type="button" class="composer-tool model-tool" data-act="model" title="Model"><span class="model-dot" data-model-dot></span><span data-model-label>No model</span><span class="caret">' + icon('chevron-down', 10) + '</span></button>' +
        '<span class="spacer"></span>' +
        '<button type="submit" class="send-btn" title="Send" disabled>' + icon('send', 14) + '</button>' +
      '</div><div class="composer-stats" data-composer-stats></div></form>' +
      '<div class="composer-hint"><span>Qoder can make mistakes. Review diffs before shipping.</span>' + (this.compact ? '' : '<span class="dot-sep"></span><span><kbd>' + (window.navigator.platform.includes('Mac') ? '⌘' : 'Ctrl') + '</kbd><kbd>↵</kbd> to send</span>') + '</div>';

    this.form = this.mount.querySelector('form');
    this.input = this.form.querySelector('.composer-input');
    this.attachHost = this.form.querySelector('.composer-attachments');
    this.sendButton = this.form.querySelector('.send-btn');
    this.accessLabel = this.form.querySelector('[data-access-label]');
    this.modelLabel = this.form.querySelector('[data-model-label]');
    this.statsHost = this.form.querySelector('[data-composer-stats]');
    this.sendHint = this.mount.querySelector('.composer-hint');
    this.slashMenu = this.form.querySelector('[data-slash-menu]');

    this.input.addEventListener('input', () => { this.value = this.input.value; this.autoGrow(); this.updateSend(); this.updateSlash(); });
    this.input.addEventListener('keydown', (event) => this.onKeyDown(event));
    this.input.addEventListener('paste', (event) => void this.onPaste(event));
    this.form.addEventListener('submit', (event) => { event.preventDefault(); this.submit(); });
    this.form.querySelector('[data-act="attach"]').addEventListener('click', () => this.chooseFiles());
    this.form.querySelector('[data-act="access"]').addEventListener('click', (event) => this.openAccess(event.currentTarget));
    this.form.querySelector('[data-act="model"]').addEventListener('click', (event) => this.openModel(event.currentTarget));
    for (const button of this.form.querySelectorAll('[data-mode]')) {
      button.addEventListener('click', () => this.setMode(button.dataset.mode));
    }
    this.form.addEventListener('dragover', (event) => { event.preventDefault(); this.form.classList.add('is-drag'); });
    this.form.addEventListener('dragleave', (event) => { if (!this.form.contains(event.relatedTarget)) this.form.classList.remove('is-drag'); });
    this.form.addEventListener('drop', (event) => { event.preventDefault(); this.form.classList.remove('is-drag'); void this.addFiles([...event.dataTransfer.files]); });
    this.updateSettings();
    this.updateSend();
  }

  autoGrow() {
    if (!this.input) return;
    this.input.style.height = 'auto';
    this.input.style.height = Math.min(this.input.scrollHeight, 210) + 'px';
  }

  onKeyDown(event) {
    // Ctrl/Cmd+Shift+V pastes as plain text: the next paste never becomes a file.
    if (isPasteAsTextShortcut(event, window.navigator.platform.includes('Mac'))) this.pasteAsText = true;
    else if (!(event.ctrlKey || event.metaKey)) this.pasteAsText = false;
    if (this.slashOpen) {
      if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
        event.preventDefault();
        this.moveSlash(event.key === 'ArrowDown' ? 1 : -1);
        return;
      }
      if (event.key === 'Enter' || event.key === 'Tab') {
        event.preventDefault();
        this.pickSlash();
        return;
      }
      if (event.key === 'Escape') {
        event.preventDefault();
        this.closeSlash();
        return;
      }
    }
    const sendKey = this.settings().sendKey || 'enter';
    const modifier = event.metaKey || event.ctrlKey;
    if (event.key === 'Enter' && !event.shiftKey && !event.isComposing) {
      if (sendKey === 'mod-enter' && !modifier) return;
      if (sendKey === 'enter' && modifier) return;
      event.preventDefault();
      this.submit();
    }
  }

  setMode(mode) {
    if (!MODES[mode] || this.busy) return;
    this.mode = mode;
    for (const button of this.form.querySelectorAll('[data-mode]')) button.classList.toggle('active', button.dataset.mode === mode);
  }

  setBusy(busy) {
    this.busy = Boolean(busy);
    for (const button of this.form.querySelectorAll('[data-mode]')) button.disabled = this.busy;
    this.updateSend();
  }

  canSend() { return !this.disabled && (this.value.trim().length > 0 || this.attachments.length > 0); }

  updateSend() {
    if (!this.sendButton) return;
    const canSend = this.canSend();
    // While a turn runs an empty composer shows stop; typing turns the button
    // back into send, which queues the message for when the turn ends.
    if (this.busy) {
      this.sendButton.disabled = false;
      this.sendButton.classList.toggle('stop', !canSend);
      this.sendButton.innerHTML = icon(canSend ? 'send' : 'stop', canSend ? 14 : 12);
      this.sendButton.title = canSend ? 'Queue message' : 'Stop generating';
      return;
    }
    this.sendButton.classList.remove('stop');
    this.sendButton.innerHTML = icon('send', 14);
    this.sendButton.title = 'Send';
    this.sendButton.disabled = !canSend;
  }

  submit() {
    if (!this.canSend()) { if (this.busy) this.onStop?.(); return; }
    const content = this.value.trim();
    const attachments = this.attachments.slice();
    this.value = '';
    this.input.value = '';
    this.attachments = [];
    this.renderAttachments();
    this.autoGrow();
    this.updateSend();
    this.onSubmit?.({ content, attachments, mode: this.mode });
  }

  setValue(value) {
    this.value = value || '';
    if (this.input) { this.input.value = this.value; this.autoGrow(); this.updateSend(); }
    this.closeSlash();
  }

  getValue() { return this.input?.value || ''; }

  focus() { this.input?.focus(); }

  clear() { this.setValue(''); this.attachments = []; this.renderAttachments(); }

  async chooseFiles() {
    try {
      const files = await window.qoder.app.chooseFiles();
      this.addRecords(files || []);
    } catch (error) { window.dispatchEvent(new CustomEvent('qoder:toast', { detail: { message: error.message, type: 'error' } })); }
  }

  async addFiles(files) {
    const records = [];
    for (const file of files.slice(0, 8)) {
      const image = /^image\//.test(file.type || '');
      if (file.size > (image ? MAX_PASTED_IMAGE_BYTES : 8 * 1024 * 1024)) continue;
      const record = { name: file.name, type: file.type || 'application/octet-stream', size: file.size };
      if (image) {
        record.dataUrl = await this.readDataUrl(file);
      } else if (/^text\/|json|javascript|xml|markdown/.test(record.type) || /\.(md|txt|json|js|ts|tsx|jsx|css|html|py|go|rs|java|c|h|cpp|yml|yaml|toml|sql)$/i.test(file.name)) {
        if (file.size <= 300000) record.text = await file.text();
      }
      records.push(record);
    }
    this.addRecords(records);
  }

  readDataUrl(blob) {
    return new Promise((resolve) => {
      const reader = new FileReader();
      reader.onload = () => resolve(typeof reader.result === 'string' ? reader.result : '');
      reader.onerror = () => resolve('');
      reader.readAsDataURL(blob);
    });
  }

  pastedImageName(index, type) {
    const now = new Date();
    const pad = (value, size = 2) => String(value).padStart(size, '0');
    const stamp = now.getFullYear() + pad(now.getMonth() + 1) + pad(now.getDate()) + '-' +
      pad(now.getHours()) + pad(now.getMinutes()) + pad(now.getSeconds()) + '-' + pad(now.getMilliseconds(), 3);
    const subtype = String(type || 'image/png').split('/')[1] || 'png';
    const ext = subtype === 'jpeg' ? 'jpg' : subtype === 'svg+xml' ? 'svg' : subtype.replace(/[^a-z0-9]/gi, '').slice(0, 5) || 'png';
    return 'pasted-image-' + stamp + '-' + index + '.' + ext;
  }

  // Pasting an image (Ctrl+V) is a first-class way to attach a screenshot. Each
  // paste produces a distinct attachment, so the same image can be added many
  // times. The browser usually exposes the image in clipboardData.items; if it
  // does not, ask the main process to read the native clipboard instead.
  // Large plain-text pastes become a text attachment (like T3 Code) so a log or
  // file dump does not flood the input; Ctrl+Shift+V always pastes inline.
  async onPaste(event) {
    const data = event.clipboardData;
    const items = data ? [...data.items] : [];
    const images = items.filter((item) => item.kind === 'file' && /^image\//i.test(item.type || ''));
    const plain = data ? data.getData('text/plain') : '';
    const bypass = this.pasteAsText;
    this.pasteAsText = false;
    if (!images.length && plain &&
      pastedTextDisposition(plain, { canAttach: this.attachments.length < 8, bypass }) === 'attachment') {
      event.preventDefault();
      this.addRecords([{
        name: nextPastedTextName(this.attachments.map((file) => file.name)),
        type: 'text/plain', size: new TextEncoder().encode(plain).byteLength, text: plain
      }]);
      setTimeout(() => this.autoGrow(), 0);
      return;
    }
    if (images.length) {
      event.preventDefault();
      const records = [];
      for (const item of images) {
        if (this.attachments.length + records.length >= 8) break;
        const file = item.getAsFile?.();
        if (!file || !file.size || file.size > MAX_PASTED_IMAGE_BYTES) continue;
        const dataUrl = await this.readDataUrl(file);
        if (!dataUrl.startsWith('data:image/')) continue;
        const type = file.type || 'image/png';
        records.push({ name: this.pastedImageName(records.length, type), type, size: file.size, dataUrl });
      }
      if (records.length) this.addRecords(records);
      else window.dispatchEvent(new CustomEvent('qoder:toast', {
        detail: { message: 'Images up to 5 MB can be pasted', type: 'warning' }
      }));
    } else if (data && !data.getData('text/plain')) {
      try {
        const pasted = await window.qoder.app.pasteImage?.();
        if (pasted?.dataUrl && this.attachments.length < 8) {
          event.preventDefault();
          this.addRecords([{
            name: pasted.name || this.pastedImageName(0, 'image/png'),
            type: 'image/png', size: Math.floor(pasted.dataUrl.length * 0.75), dataUrl: pasted.dataUrl
          }]);
        }
      } catch { /* native clipboard read unavailable on this platform */ }
    }
    setTimeout(() => this.autoGrow(), 0);
  }

  addRecords(records) {
    for (const record of records || []) {
      if (this.attachments.length >= 8) break;
      if (!this.attachments.some((item) => item.name === record.name && item.size === record.size)) this.attachments.push(record);
    }
    this.renderAttachments();
    this.updateSend();
  }

  renderAttachments() {
    if (!this.attachHost) return;
    this.attachHost.innerHTML = this.attachments.map((file, index) =>
      '<span class="attachment">' + (file.dataUrl ? '<img src="' + escapeHtml(file.dataUrl) + '" alt="">' : icon('file', 12)) +
      '<span title="' + escapeHtml(file.name) + '">' + escapeHtml(file.name) + '</span>' +
      '<button type="button" data-remove="' + index + '" aria-label="Remove ' + escapeHtml(file.name) + '">' + icon('close', 10) + '</button></span>').join('');
    for (const button of this.attachHost.querySelectorAll('[data-remove]')) {
      button.addEventListener('click', () => { this.attachments.splice(Number(button.dataset.remove), 1); this.renderAttachments(); this.updateSend(); });
    }
  }

  openAccess(anchor) {
    const permissions = this.settings().permissions || {};
    const rows = [
      { key: 'read', label: 'Read project files', hint: 'List and read files for context' },
      { key: 'write', label: 'Edit files', hint: 'Create and modify files, with diffs' },
      { key: 'commands', label: 'Run commands', hint: 'Execute shell commands in the project' }
    ];
    const html = '<div class="popover-title">Access permissions</div>' + rows.map((row) =>
      '<label class="switch-row" style="padding:7px 8px;border:0;gap:10px;cursor:pointer"><span class="switch-copy"><strong>' + row.label + '</strong><small>' + row.hint + '</small></span><span class="switch"><input type="checkbox" data-perm="' + row.key + '" ' + (permissions[row.key] ? 'checked' : '') + '><span></span></span></label>').join('') +
      '<div class="popover-sep"></div><button type="button" class="popover-item" data-manage>' + icon('sliders', 13) + '<span class="pi-main">All settings…</span></button>';
    const pop = openPopover(anchor, html, { align: 'right', onMount: (node) => {
      for (const input of node.querySelectorAll('[data-perm]')) {
        input.addEventListener('change', async () => {
          const values = {};
          for (const item of node.querySelectorAll('[data-perm]')) values[item.dataset.perm] = item.checked;
          try {
            const next = await window.qoder.settings.update({ permissions: values });
            this.onSettingsChanged(next);
            this.updateSettings();
          } catch (error) { window.dispatchEvent(new CustomEvent('qoder:toast', { detail: { message: error.message, type: 'error' } })); }
        });
      }
      node.querySelector('[data-manage]').addEventListener('click', () => { closePopover(); this.onOpenSettings?.(); });
    }});
    return pop;
  }

  openModel(anchor) {
    const settings = this.settings();
    const levels = [['auto', 'Auto'], ['low', 'Low'], ['medium', 'Medium'], ['high', 'High']];
    const claudeModels = ['claude-sonnet-4-5', 'claude-opus-4-5', 'claude-haiku-4-5'];
    const providerIcon = (model, provider) => provider === 'claude' ? 'claude' : provider === 'opencode' ? 'opencode' : provider === 'antigravity' ? 'antigravity' : /claude/i.test(model) ? 'claude' : /gpt|^o[1-9]|reason/i.test(model) ? 'openai' : 'code';
    const html = '<div class="model-picker">' +
      '<div class="mp-rail" id="mp-rail">' +
        [['all', 'grid', 'All providers'], ['endpoint', 'code', 'Endpoint'], ['claude', 'claude', 'Claude Agent'], ['opencode', 'opencode', 'OpenCode'], ['antigravity', 'antigravity', 'Antigravity']]
          .map(([id, glyph, label]) => '<button type="button" class="mp-rail-btn ' + (id === 'all' ? 'active' : '') + '" data-rail="' + id + '" title="' + label + '">' + icon(glyph, 13) + '</button>').join('') +
      '</div>' +
      '<div class="mp-main"><div class="mp-search">' + icon('search', 12) + '<input id="mp-search" placeholder="Search models..." autocomplete="off" spellcheck="false"></div><div class="mp-list" id="mp-list"></div></div>' +
      '<div class="mp-side"><div class="mp-side-title"><span>Reasoning</span><b id="mp-side-model"></b></div><div class="mp-reasoning" id="mp-reasoning"></div>' +
      '<div class="mp-side-hint">Sent as <code>reasoning_effort</code> when the model supports it.</div>' +
      '<div class="mp-side-note">Endpoint, Claude Agent, OpenCode and Antigravity are all available as agent engines.</div></div></div>' +
      '<div class="mp-foot"><span class="mp-access">' + icon('shield', 11) + '<span>Access from the composer</span></span><button type="button" class="mp-manage" data-manage-models>' + icon('sliders', 12) + '<span>Model settings</span></button></div>';
    openPopover(anchor, html, {
      align: 'left',
      onMount: (node) => {
        node.classList.add('model-picker-popover');
        const list = node.querySelector('#mp-list');
        const reasoning = node.querySelector('#mp-reasoning');
        const sideModel = node.querySelector('#mp-side-model');
        const search = node.querySelector('#mp-search');
        const currentKey = () => settings.agentEngine === 'claude' ? 'claude:' + settings.claudeModel
          : settings.agentEngine === 'opencode' ? 'opencode:' + settings.opencodeModel
            : settings.agentEngine === 'antigravity' ? 'antigravity:' + settings.antigravityModel
              : 'endpoint:' + settings.model;
        let selected = currentKey();
        let groups = [
          { id: 'endpoint', label: 'This endpoint', models: [...new Set([settings.model, ...(settings.recentModels || []), ...COMMON_MODELS].filter(Boolean))] },
          { id: 'claude', label: 'Claude Agent' + (settings.hasClaudeApiKey ? '' : ' · key required'), models: claudeModels },
          { id: 'opencode', label: 'OpenCode', models: [] },
          { id: 'antigravity', label: 'Antigravity', models: [], note: 'The Antigravity CLI was not detected on this machine.' }
        ];
        let providerFilter = 'all';
        const selectedKey = () => selected.includes(':') ? selected : 'endpoint:' + selected;
        const renderReasoning = () => {
          const isEndpoint = !selected.includes(':') || selected.startsWith('endpoint:');
          sideModel.textContent = selected.replace(/^[a-z]+:/, '') || '';
          reasoning.innerHTML = levels.map(([id, label]) => '<button type="button" class="mp-level ' + (((settings.reasoningEffort || 'auto') === id) ? 'active' : '') + '" data-reasoning="' + id + '"' + (isEndpoint ? '' : ' disabled') + '><span>' + label + '</span>' + (id === 'auto' ? '<small>Default</small>' : '') + '</button>').join('');
          for (const button of reasoning.querySelectorAll('[data-reasoning]')) {
            button.addEventListener('click', async () => {
              try {
                const next = await window.qoder.settings.update({ reasoningEffort: button.dataset.reasoning });
                settings.reasoningEffort = next.reasoningEffort;
                this.onSettingsChanged(next);
                renderReasoning();
              } catch (error) { window.dispatchEvent(new CustomEvent('qoder:toast', { detail: { message: error.message, type: 'error' } })); }
            });
          }
        };
        const renderList = (filter = '') => {
          const term = filter.trim().toLowerCase();
          const current = currentKey();
          const chosen = selectedKey();
          let index = 0;
          const html = groups.filter((group) => providerFilter === 'all' || group.id === providerFilter).map((group) => {
            const visible = group.models.filter((model) => (group.id + ':' + model).toLowerCase().includes(term) || model.toLowerCase().includes(term));
            if (!visible.length) return group.note ? '<div class="mp-group"><div class="mp-group-label">' + escapeHtml(group.label) + '</div><div class="mp-empty">' + escapeHtml(group.note) + '</div></div>' : '';
            return '<div class="mp-group"><div class="mp-group-label">' + escapeHtml(group.label) + '</div>' + visible.map((model) => {
              const key = group.id + ':' + model;
              const shortcut = index < 9 ? '<kbd>Ctrl+' + (index + 1) + '</kbd>' : '';
              index += 1;
              return '<button type="button" class="mp-row ' + (key === chosen ? 'active' : '') + '" data-model="' + escapeHtml(model) + '" data-provider="' + group.id + '">' +
                '<span class="mp-icon">' + icon(providerIcon(model, group.id), 13) + '</span><span class="mp-name">' + escapeHtml(model) + '</span>' +
                (key === current ? '<span class="mp-current">current</span>' : '') + shortcut + '</button>';
            }).join('') + '</div>';
          }).join('');
          list.innerHTML = html || '<div class="popover-empty">No matching models</div>';
          for (const row of list.querySelectorAll('[data-model]')) {
            row.addEventListener('click', async () => {
              const model = row.dataset.model;
              const provider = row.dataset.provider;
              selected = provider + ':' + model;
              try {
                const next = provider === 'claude'
                  ? await window.qoder.settings.update({ agentEngine: 'claude', claudeModel: model })
                  : provider === 'opencode'
                    ? await window.qoder.settings.update({ agentEngine: 'opencode', opencodeModel: model })
                    : provider === 'antigravity'
                      ? await window.qoder.settings.update({ agentEngine: 'antigravity', antigravityModel: model })
                      : await window.qoder.settings.update({ agentEngine: 'local', model });
                this.onSettingsChanged(next);
                this.updateSettings();
                Object.assign(settings, next);
                closePopover();
                if (provider === 'claude' && !next.hasClaudeApiKey) {
                  window.dispatchEvent(new CustomEvent('qoder:toast', { detail: { message: 'Add an Anthropic API key in Settings to use Claude Agent', type: 'info' } }));
                }
              } catch (error) { window.dispatchEvent(new CustomEvent('qoder:toast', { detail: { message: error.message, type: 'error' } })); }
            });
          }
        };
        search.addEventListener('input', () => renderList(search.value));
        for (const button of node.querySelectorAll('[data-rail]')) {
          button.addEventListener('click', () => {
            providerFilter = button.dataset.rail;
            for (const other of node.querySelectorAll('[data-rail]')) other.classList.toggle('active', other === button);
            renderList(search.value);
          });
        }
        const onKey = (event) => {
          if (!node.isConnected) { document.removeEventListener('keydown', onKey, true); return; }
          if (!(event.ctrlKey || event.metaKey) || !/^[1-9]$/.test(event.key)) return;
          const rows = [...list.querySelectorAll('[data-model]')];
          const row = rows[Number(event.key) - 1];
          if (row) { event.preventDefault(); row.click(); }
        };
        document.addEventListener('keydown', onKey, true);
        renderList();
        renderReasoning();
        for (const provider of ['opencode', 'antigravity']) {
          window.qoder.app.detectedModels?.(provider).then((detected) => {
            if (!node.isConnected) return;
            const models = detected?.[provider];
            const group = groups.find((entry) => entry.id === provider);
            if (group && Array.isArray(models) && models.length) {
              group.models = models;
              group.note = '';
              renderList(search.value);
            }
          }).catch(() => {});
        }
        window.qoder.settings.test({}).then((result) => {
          if (!node.isConnected || !result?.ok || !Array.isArray(result.models) || !result.models.length) return;
          const endpoint = groups.find((group) => group.id === 'endpoint');
          let added = false;
          for (const model of result.models) {
            if (!endpoint.models.includes(model)) { endpoint.models.push(model); added = true; }
          }
          if (added) renderList(search.value);
        }).catch(() => {});
        requestAnimationFrame(() => search.focus());
        node.querySelector('[data-manage-models]')?.addEventListener('click', () => { closePopover(); this.onOpenSettings?.('models'); });
      }
    });
  }

  updateSlash() {
    const value = this.input?.value || '';
    if (!value.startsWith('/') || /\s/.test(value)) { this.closeSlash(); return; }
    const term = value.slice(1).toLowerCase();
    this.slashMatches = SLASH_COMMANDS.filter((command) => command.name.slice(1).startsWith(term) || command.hint.toLowerCase().includes(term));
    if (!this.slashMatches.length) { this.closeSlash(); return; }
    this.slashOpen = true;
    this.slashIndex = Math.min(this.slashIndex, this.slashMatches.length - 1);
    this.renderSlash();
  }

  renderSlash() {
    if (!this.slashMenu) return;
    this.slashMenu.classList.toggle('is-hidden', !this.slashOpen);
    if (!this.slashOpen) { this.slashMenu.innerHTML = ''; return; }
    this.slashMenu.innerHTML = this.slashMatches.map((command, index) =>
      '<button type="button" class="slash-item' + (index === this.slashIndex ? ' active' : '') + '" data-slash="' + escapeHtml(command.id) + '">' +
      '<span class="slash-name">' + escapeHtml(command.name) + '</span><span class="slash-hint">' + escapeHtml(command.hint) + '</span></button>').join('');
    for (const button of this.slashMenu.querySelectorAll('[data-slash]')) {
      button.addEventListener('mousedown', (event) => { event.preventDefault(); this.chooseSlash(button.dataset.slash); });
    }
    this.slashMenu.querySelector('.slash-item.active')?.scrollIntoView({ block: 'nearest' });
  }

  moveSlash(delta) {
    if (!this.slashMatches.length) return;
    this.slashIndex = (this.slashIndex + delta + this.slashMatches.length) % this.slashMatches.length;
    this.renderSlash();
  }

  pickSlash() {
    const command = this.slashMatches[this.slashIndex];
    if (command) this.chooseSlash(command.id);
  }

  chooseSlash(id) {
    this.setValue('');
    this.closeSlash();
    this.input?.focus();
    if (id === 'model') { this.openModel(this.form.querySelector('[data-act="model"]')); return; }
    if (id === 'agent' || id === 'ask') { this.setMode(id); return; }
    this.onCommand(id);
  }

  closeSlash() {
    this.slashOpen = false;
    this.slashIndex = 0;
    this.slashMatches = [];
    if (this.slashMenu) { this.slashMenu.classList.add('is-hidden'); this.slashMenu.innerHTML = ''; }
  }

  updateSettings() {
    const settings = this.settings();
    if (this.modelLabel) {
      const engine = settings.agentEngine || 'local';
      const activeModel = engine === 'claude'
        ? (settings.claudeModel || 'Claude default')
        : engine === 'opencode'
          ? (settings.opencodeModel || 'OpenCode model')
          : engine === 'antigravity'
            ? (settings.antigravityModel || 'Antigravity model')
            : (settings.model || 'No model');
      this.modelLabel.textContent = activeModel;
      this.modelLabel.title = engine === 'local'
        ? (settings.hasApiKey ? 'Configured model' : 'No API key stored yet')
        : 'Engine: ' + (engine === 'claude' ? 'Claude Agent' : engine === 'opencode' ? 'OpenCode' : 'Antigravity');
      this.form?.querySelector('[data-model-dot]')?.classList.toggle('on', engine !== 'local' || Boolean(settings.hasApiKey));
    }
    if (this.accessLabel) {
      const permissions = settings.permissions || {};
      const count = ['read', 'write', 'commands'].filter((key) => permissions[key]).length;
      this.accessLabel.textContent = count === 3 ? 'Full access' : count === 0 ? 'No access' : count === 1 && permissions.read ? 'Read' : count + ' of 3';
      const access = this.form?.querySelector('[data-act="access"]');
      access?.classList.toggle('access-full', count === 3);
      const iconHost = this.form?.querySelector('[data-access-icon]');
      if (iconHost) iconHost.innerHTML = icon(count === 3 ? 'alert' : 'shield', 13);
    }
  }

  // Composer stats line, modelled on DeepSeek Harness: a speed reading, the
  // token total with cache-hit share, then the whole-session count. Each pill
  // opens its own detail popover.
  updateStats(stats = null) {
    if (!this.statsHost) return;
    const totals = stats?.sessionUsage || null;
    const timing = stats?.timing || null;
    const live = Boolean(stats?.live);
    const sessionTokens = Number(stats?.sessionTokens) || 0;
    const total = Number(totals?.totalTokens) || 0;
    const liveTokens = Number(stats?.liveTokens) || 0;
    const billedInput = (Number(totals?.inputTokens) || 0) + (Number(totals?.cacheReadTokens) || 0) + (Number(totals?.cacheWriteTokens) || 0);
    const cacheHit = billedInput ? Math.min(100, Math.round(((Number(totals?.cacheReadTokens) || 0) / billedInput) * 100)) : null;
    const speed = Number(stats?.liveSpeed) || Number(stats?.tokensPerSecond) || 0;
    const usageTotal = live && liveTokens ? liveTokens : total;
    if (!usageTotal && !sessionTokens && !speed) { this.statsHost.innerHTML = ''; return; }
    const pills = [];
    if (speed) pills.push('<button type="button" class="composer-stat' + (live ? ' live' : '') + '" data-stat="activity" title="Output speed">' + (live ? '<span class="stat-dot"></span>' : icon('bolt', 10)) + '<span>' + speed.toFixed(1) + ' tok/s</span></button>');
    if (usageTotal) pills.push('<button type="button" class="composer-stat" data-stat="usage" title="Token usage">' + icon('brackets', 10) + '<span>' + formatTokens(usageTotal) + ' tokens' + (cacheHit !== null ? ' · ' + cacheHit + '% cache' : '') + '</span></button>');
    if (sessionTokens && sessionTokens !== usageTotal) pills.push('<span class="composer-stat is-static">' + formatTokens(sessionTokens) + ' this session</span>');
    this.statsHost.innerHTML = pills.join('');
    this.statsHost.querySelector('[data-stat="activity"]')?.addEventListener('click', (event) => {
      event.stopPropagation();
      const rows = [
        ['Output speed', speed ? speed.toFixed(1) + ' tok/s' : 'n/a'],
        ['Last turn', timing?.durationMs ? formatDurationMs(timing.durationMs) : 'n/a'],
        ['First token', timing?.ttftMs !== null && timing?.ttftMs !== undefined ? formatDurationMs(timing.ttftMs) : 'n/a'],
        ['Decode time', timing?.decodeMs ? formatDurationMs(timing.decodeMs) : 'n/a'],
        ['Output tokens', formatExactTokens(stats?.lastUsage?.outputTokens || liveTokens || 0)]
      ];
      openPopover(event.currentTarget, '<div class="popover-title">Speed</div>' + rows.map(([label, value]) =>
        '<div class="usage-detail-row"><span>' + label + '</span><b>' + value + '</b></div>').join(''), { align: 'left' });
    });
    this.statsHost.querySelector('[data-stat="usage"]')?.addEventListener('click', (event) => {
      event.stopPropagation();
      const rows = [
        ['Cache hit', cacheHit !== null ? cacheHit + '%' : 'n/a'],
        ['Input', formatExactTokens(totals?.inputTokens)],
        ['Cache read', formatExactTokens(totals?.cacheReadTokens)],
        ['Cache write', formatExactTokens(totals?.cacheWriteTokens)],
        ['Output', formatExactTokens(totals?.outputTokens)],
        ['Total', formatExactTokens(usageTotal)]
      ];
      openPopover(event.currentTarget, '<div class="popover-title">Token usage</div>' + rows.map(([label, value]) =>
        '<div class="usage-detail-row"><span>' + label + '</span><b>' + value + '</b></div>').join(''), { align: 'left' });
    });
  }

  setDisabled(disabled) { this.disabled = Boolean(disabled); this.input.disabled = this.disabled; this.updateSend(); }
}
