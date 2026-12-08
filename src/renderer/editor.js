import { icon } from './icons.js';
import { $, escapeHtml, basename, languageLabel } from './ui.js';
import { confirmDialog } from './modal.js';
import { computeDiff } from './diff.js';

const KEYWORDS = new Set(('const let var function return if else for while do switch case break continue new class extends super import export from default async await try catch finally throw typeof instanceof in of this null undefined true false interface type enum public private protected readonly static void string number boolean any unknown never as satisfies implements namespace declare abstract yield delete').split(' '));
const PY_KEYWORDS = new Set('def class return if elif else for while in import from as pass raise try except finally with lambda yield async await None True False and or not is global nonlocal assert del'.split(' '));

export function highlightSource(source, language) {
  const text = String(source || '');
  if (text.length > 160000) return escapeHtml(text) + '\n';
  const lang = String(language || '').toLowerCase();
  const python = lang === 'python' || lang === 'shell';
  const words = python ? PY_KEYWORDS : KEYWORDS;
  let out = '';
  let i = 0;
  while (i < text.length) {
    const ch = text[i];
    if ((ch === '/' && text[i + 1] === '/' && !python) || (ch === '#' && python)) {
      let j = text.indexOf('\n', i);
      if (j < 0) j = text.length;
      out += '<span class="tok-com">' + escapeHtml(text.slice(i, j)) + '</span>';
      i = j;
      continue;
    }
    if (ch === '/' && text[i + 1] === '*' && !python) {
      let j = text.indexOf('*/', i + 2);
      j = j < 0 ? text.length : j + 2;
      out += '<span class="tok-com">' + escapeHtml(text.slice(i, j)) + '</span>';
      i = j;
      continue;
    }
    if (ch === '"' || ch === "'" || ch === '\u0060') {
      const quote = ch;
      let j = i + 1;
      while (j < text.length) {
        if (text[j] === '\\') { j += 2; continue; }
        if (text[j] === quote) { j += 1; break; }
        if (text[j] === '\n' && quote !== '\u0060') break;
        j += 1;
      }
      out += '<span class="tok-str">' + escapeHtml(text.slice(i, j)) + '</span>';
      i = j;
      continue;
    }
    if (/[0-9]/.test(ch) && (i === 0 || !/[A-Za-z_$]/.test(text[i - 1]))) {
      let j = i + 1;
      while (j < text.length && /[0-9a-fA-FxX._]/.test(text[j])) j += 1;
      out += '<span class="tok-num">' + escapeHtml(text.slice(i, j)) + '</span>';
      i = j;
      continue;
    }
    if (/[A-Za-z_$]/.test(ch)) {
      let j = i + 1;
      while (j < text.length && /[A-Za-z0-9_$]/.test(text[j])) j += 1;
      const word = text.slice(i, j);
      let k = j;
      while (k < text.length && /\s/.test(text[k])) k += 1;
      if (words.has(word)) out += '<span class="tok-key">' + escapeHtml(word) + '</span>';
      else if (text[k] === '(') out += '<span class="tok-fn">' + escapeHtml(word) + '</span>';
      else out += escapeHtml(word);
      i = j;
      continue;
    }
    if (ch === '<' && (lang === 'html' || lang === 'xml' || lang === 'svg')) {
      let j = text.indexOf('>', i);
      if (j < 0) j = text.length - 1;
      out += '<span class="tok-tag">' + escapeHtml(text.slice(i, j + 1)) + '</span>';
      i = j + 1;
      continue;
    }
    out += escapeHtml(ch);
    i += 1;
  }
  return out + '\n';
}

export class EditorPanel {
  constructor(options) {
    this.dom = options.dom;
    this.toast = options.toast || (() => {});
    this.onActiveFile = options.onActiveFile || (() => {});
    this.onStatus = options.onStatus || (() => {});
    this.tabs = [];
    this.activeKey = '';
    this.bindTabs();
  }

  bindTabs() {
    this.dom.tabs.addEventListener('click', (event) => {
      const close = event.target.closest('[data-tab-close]');
      if (close) { event.stopPropagation(); void this.closeTab(close.dataset.tabClose); return; }
      const tab = event.target.closest('[data-tab-key]');
      if (tab) this.activate(tab.dataset.tabKey);
    });
    this.dom.tabs.addEventListener('mousedown', (event) => {
      if (event.button !== 1) return;
      const tab = event.target.closest('[data-tab-key]');
      if (tab) { event.preventDefault(); void this.closeTab(tab.dataset.tabKey); }
    });
  }

  activeTab() { return this.tabs.find((tab) => tab.key === this.activeKey) || null; }

  firstTab() { return this.tabs[0] || null; }

  hasDirtyActive() {
    const tab = this.activeTab();
    return Boolean(tab && tab.kind === 'file' && tab.content !== tab.original);
  }

  show() {
    this.dom.panel.classList.remove('is-hidden');
    this.onStatus('context', true);
    setTimeout(() => window.dispatchEvent(new Event('resize')), 150);
  }

  hide() {
    this.dom.panel.classList.add('is-hidden');
    this.onStatus('context', false);
    setTimeout(() => window.dispatchEvent(new Event('resize')), 150);
  }

  async openFile(filePath) {
    if (!filePath) return;
    const key = 'file:' + filePath;
    if (this.tabs.some((tab) => tab.key === key)) { this.activate(key); return; }
    try {
      const file = await window.qoder.workspace.read(filePath);
      this.tabs.push({
        key, kind: 'file', path: filePath, name: basename(filePath),
        language: file.language || languageLabel(filePath),
        original: file.content, content: file.content, selection: 0, scroll: 0
      });
      this.activate(key);
    } catch (error) {
      this.toast(error.message, 'error', { title: basename(filePath) });
    }
  }

  openChange(change) {
    if (!change) return;
    const key = 'diff:' + change.id;
    if (this.tabs.some((tab) => tab.key === key)) { this.activate(key); return; }
    this.tabs.push({
      key, kind: 'diff', name: basename(change.path) + ' (diff)', path: change.path,
      before: change.before || '', after: change.after || '', changeId: change.id
    });
    this.activate(key);
  }

  openEnvironment(name, render) {
    const key = 'environment';
    const existing = this.tabs.find((tab) => tab.key === key);
    if (existing) {
      existing.name = name;
      existing.render = render;
      this.activate(key);
      return;
    }
    this.tabs.push({ key, kind: 'environment', name, render });
    this.activate(key);
  }

  refreshActive() {
    const tab = this.activeTab();
    if (!tab) return;
    this.renderTabs();
    this.renderBody(tab);
  }

  openWorkingDiff(path) {
    const key = 'diff:working:' + path;
    if (this.tabs.some((tab) => tab.key === key)) { this.activate(key); return; }
    const tab = this.tabs.find((entry) => entry.kind === 'file' && entry.path === path);
    if (!tab) return;
    this.tabs.push({ key, kind: 'diff', name: tab.name + ' (working)', path, before: tab.original, after: tab.content });
    this.activate(key);
  }

  split() {
    const tab = this.activeTab();
    if (!tab) { this.toast('Open a file first', 'info'); return; }
    if (tab.kind === 'file') { this.openWorkingDiff(tab.path); return; }
    const file = this.tabs.find((entry) => entry.kind === 'file' && entry.path === tab.path);
    if (file) this.activate(file.key);
    else void this.openFile(tab.path);
  }

  activate(key) {
    const tab = this.tabs.find((entry) => entry.key === key);
    if (!tab) return;
    const previous = this.tabs.find((entry) => entry.key === this.activeKey);
    if (previous && previous.kind === 'file') {
      const input = this.dom.body.querySelector('.editor-input');
      if (input) { previous.selection = input.selectionStart; previous.scroll = input.scrollTop; }
    }
    this.activeKey = key;
    this.show();
    this.renderTabs();
    this.renderBody(tab);
    this.onActiveFile(tab.kind === 'file' ? tab.path : '');
    this.onStatus('tab', tab);
    if (tab.kind === 'file') {
      requestAnimationFrame(() => {
        const input = this.dom.body.querySelector('.editor-input');
        if (!input) return;
        input.focus();
        const at = Math.min(tab.selection || 0, input.value.length);
        input.setSelectionRange(at, at);
        input.scrollTop = tab.scroll || 0;
        this.syncScroll(input);
        this.position();
      });
    }
  }

  renderTabs() {
    this.dom.tabs.innerHTML = this.tabs.map((tab) => {
      const dirty = tab.kind === 'file' && tab.content !== tab.original;
      return '<div class="context-tab ' + (tab.key === this.activeKey ? 'active' : '') + '" data-tab-key="' + escapeHtml(tab.key) + '" title="' + escapeHtml(tab.path || tab.name) + '">' +
        (dirty ? '<span class="tab-dot"></span>' : '') + '<span class="tab-label">' + escapeHtml(tab.name) + '</span>' +
        '<button type="button" class="tab-x" data-tab-close="' + escapeHtml(tab.key) + '" title="Close">' + icon('close', 10) + '</button></div>';
    }).join('');
  }

  renderBody(tab) {
    this.dom.body.innerHTML = '';
    if (tab.kind === 'file') this.renderEditor(tab);
    else if (tab.kind === 'environment') {
      tab.render?.(this.dom.body);
      this.dom.foot.innerHTML = '<span id="editor-position">Workspace</span><span id="editor-meta">' + escapeHtml(tab.name) + '</span>';
    } else this.renderDiff(tab);
  }

  renderEditor(tab) {
    const wrap = document.createElement('div');
    wrap.className = 'editor-wrap';
    const gutter = document.createElement('div');
    gutter.className = 'editor-gutter';
    const gutterInner = document.createElement('div');
    gutterInner.className = 'editor-gutter-inner';
    gutter.appendChild(gutterInner);
    const main = document.createElement('div');
    main.className = 'editor-main';
    const highlight = document.createElement('pre');
    highlight.className = 'editor-highlight';
    highlight.setAttribute('aria-hidden', 'true');
    const input = document.createElement('textarea');
    input.className = 'editor-input';
    input.spellcheck = false;
    input.autocomplete = 'off';
    input.setAttribute('wrap', 'off');
    input.setAttribute('aria-label', 'File editor');
    input.value = tab.content;
    highlight.innerHTML = highlightSource(tab.content, tab.language);
    const lines = Math.max(1, tab.content.split('\n').length);
    gutterInner.textContent = Array.from({ length: Math.min(lines, 12000) }, (_, index) => index + 1).join('\n');
    main.appendChild(highlight);
    main.appendChild(input);
    wrap.appendChild(gutter);
    wrap.appendChild(main);
    this.dom.body.appendChild(wrap);
    this.dom.foot.innerHTML = '<span id="editor-position">Ln 1, Col 1</span><span id="editor-meta">' + escapeHtml(tab.language || 'Text') + ' · ' + escapeHtml(tab.content === tab.original ? 'Saved' : 'Modified') + '</span>';
    input.addEventListener('input', () => {
      tab.content = input.value;
      // Re-highlighting the whole file on every keystroke is the main source of
      // editor lag; coalesce it to one paint per frame.
      this.scheduleRender(tab);
      this.renderTabs();
      this.onStatus('dirty', tab.content !== tab.original);
    });
    input.addEventListener('scroll', () => {
      tab.scroll = input.scrollTop;
      this.syncScroll(input);
    });
    input.addEventListener('keyup', () => this.position());
    input.addEventListener('click', () => this.position());
    input.addEventListener('keydown', (event) => {
      if (event.key === 'Tab') {
        event.preventDefault();
        const start = input.selectionStart;
        const end = input.selectionEnd;
        input.setRangeText('  ', start, end, 'end');
        input.dispatchEvent(new Event('input'));
      }
    });
    requestAnimationFrame(() => {
      input.scrollTop = tab.scroll || 0;
      this.syncScroll(input);
      this.position();
    });
  }

  updateHighlightAndGutter(tab, content) {
    const highlight = this.dom.body.querySelector('.editor-highlight');
    const gutter = this.dom.body.querySelector('.editor-gutter-inner');
    if (!highlight || !gutter) return;
    if (content.length <= 160000) highlight.innerHTML = highlightSource(content, tab.language);
    else highlight.textContent = content + '\n';
    const count = Math.max(1, content.split('\n').length);
    gutter.textContent = Array.from({ length: Math.min(count, 12000) }, (_, index) => index + 1).join('\n');
  }

  scheduleRender(tab) {
    if (tab.renderFrame) return;
    tab.renderFrame = requestAnimationFrame(() => {
      tab.renderFrame = 0;
      const input = this.dom.body.querySelector('.editor-input');
      if (!input || this.activeKey !== tab.key) return;
      this.updateHighlightAndGutter(tab, input.value);
      this.position();
    });
  }

  // Keep an open, clean file tab in step with writes made by the agent or
  // another process. Dirty tabs are left alone so local edits are never lost.
  applyExternalContent(tab, content) {
    if (tab.content !== tab.original) return false;
    tab.original = tab.content = content;
    if (this.activeKey !== tab.key) return true;
    const input = this.dom.body.querySelector('.editor-input');
    if (!input) { this.renderBody(tab); return true; }
    const start = input.selectionStart;
    const end = input.selectionEnd;
    const scrollTop = input.scrollTop;
    const scrollLeft = input.scrollLeft;
    input.value = content;
    this.updateHighlightAndGutter(tab, content);
    input.setSelectionRange(Math.min(start, content.length), Math.min(end, content.length));
    input.scrollTop = scrollTop;
    input.scrollLeft = scrollLeft;
    this.syncScroll(input);
    this.position();
    this.renderTabs();
    this.onStatus('saved', tab);
    return true;
  }

  async refreshFileTabs(paths) {
    const changed = new Set(paths.filter(Boolean));
    if (!changed.size) return;
    for (const tab of this.tabs) {
      if (tab.kind !== 'file' || !changed.has(tab.path) || tab.content !== tab.original) continue;
      try {
        const file = await window.qoder.workspace.read(tab.path);
        this.applyExternalContent(tab, file.content);
      } catch { /* the file may have been deleted; leave the tab as-is */ }
    }
  }

  syncScroll(input) {
    const highlight = this.dom.body.querySelector('.editor-highlight');
    const gutter = this.dom.body.querySelector('.editor-gutter-inner');
    if (highlight) { highlight.scrollTop = input.scrollTop; highlight.scrollLeft = input.scrollLeft; }
    if (gutter) gutter.style.transform = 'translateY(' + (-input.scrollTop) + 'px)';
  }

  position() {
    const tab = this.activeTab();
    if (!tab || tab.kind !== 'file') return;
    const input = this.dom.body.querySelector('.editor-input');
    if (!input) return;
    const before = input.value.slice(0, input.selectionStart || 0);
    const parts = before.split('\n');
    const line = parts.length;
    const column = (parts[parts.length - 1] || '').length + 1;
    const positionEl = this.dom.body.parentElement.querySelector('#editor-position') || document.getElementById('editor-position');
    if (positionEl) positionEl.textContent = 'Ln ' + line + ', Col ' + column;
    const metaEl = document.getElementById('editor-meta');
    if (metaEl) metaEl.textContent = (tab.language || 'Text') + ' · ' + (tab.content === tab.original ? 'Saved' : 'Modified') + ' · ' + input.value.length + ' chars';
  }

  renderDiff(tab) {
    const diff = computeDiff(tab.before || '', tab.after || '');
    const wrap = document.createElement('div');
    wrap.className = 'diff-wrap';
    const head = document.createElement('div');
    head.className = 'diff-file-head';
    head.innerHTML = icon('diff', 12) + '<span>' + escapeHtml(tab.path) + '</span><span class="diff-stat additions">+' + diff.additions + '</span><span class="diff-stat deletions">−' + diff.deletions + '</span>';
    wrap.appendChild(head);
    if (!diff.rows.some((row) => row.type !== 'ctx')) {
      const empty = document.createElement('div');
      empty.className = 'diff-empty';
      empty.textContent = 'No changes to show.';
      wrap.appendChild(empty);
    } else {
      const table = document.createElement('table');
      table.className = 'diff-table';
      const body = document.createElement('tbody');
      for (const row of diff.rows) {
        if (row.type === 'ctx') continue;
        const tr = document.createElement('tr');
        tr.className = row.type === 'add' ? 'add' : 'del';
        tr.innerHTML = '<td class="ln">' + (row.oldNo || '') + '</td><td class="ln">' + (row.newNo || '') + '</td>' +
          '<td class="sign">' + (row.type === 'add' ? '+' : '−') + '</td><td class="code">' + escapeHtml(row.text || '') + '</td>';
        body.appendChild(tr);
      }
      if (diff.truncated) {
        const tr = document.createElement('tr');
        tr.className = 'hunk';
        tr.innerHTML = '<td colspan="4">Diff truncated for a very large file.</td>';
        body.appendChild(tr);
      }
      table.appendChild(body);
      wrap.appendChild(table);
    }
    this.dom.body.appendChild(wrap);
    this.dom.foot.innerHTML = '<span id="editor-position">+' + diff.additions + ' −' + diff.deletions + '</span><span id="editor-meta">' + (diff.truncated ? 'Truncated' : 'Working change') + '</span>';
  }

  async save() {
    const tab = this.activeTab();
    if (!tab || tab.kind !== 'file') return;
    if (tab.content === tab.original) return;
    try {
      await window.qoder.workspace.write(tab.path, tab.content);
      tab.original = tab.content;
      this.renderTabs();
      this.position();
      this.toast('Saved ' + tab.name, 'success', { timeout: 1400 });
      this.onStatus('saved', tab);
    } catch (error) {
      this.toast(error.message, 'error');
    }
  }

  async closeTab(key) {
    const index = this.tabs.findIndex((tab) => tab.key === key);
    if (index < 0) return;
    const tab = this.tabs[index];
    if (tab.kind === 'file' && tab.content !== tab.original) {
      const ok = await confirmDialog({ title: 'Discard changes?', message: '“' + tab.name + '” has unsaved changes.', confirmLabel: 'Discard', danger: true });
      if (!ok) return;
    }
    this.tabs.splice(index, 1);
    if (this.activeKey === key) {
      const next = this.tabs[Math.max(0, index - 1)];
      if (next) this.activate(next.key);
      else {
        this.activeKey = '';
        this.dom.tabs.innerHTML = '';
        this.dom.body.innerHTML = '';
        this.hide();
        this.onActiveFile('');
      }
    }
    this.renderTabs();
    this.onStatus('tabs', this.tabs.length);
  }

  closeAll() {
    this.tabs = [];
    this.activeKey = '';
    this.dom.tabs.innerHTML = '';
    this.dom.body.innerHTML = '';
    this.hide();
    this.onActiveFile('');
  }

  closeForPath(filePath) {
    for (const tab of [...this.tabs]) {
      if (tab.kind === 'file' && (tab.path === filePath || tab.path.startsWith(filePath + '/'))) void this.closeTab(tab.key);
    }
  }
}
