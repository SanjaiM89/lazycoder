import { icon } from './icons.js';
import { escapeHtml, openContextMenu } from './ui.js';

const FILE_ICONS = { js: 'file', mjs: 'file', cjs: 'file', ts: 'code', tsx: 'code', jsx: 'code', json: 'brackets', md: 'file', css: 'file', html: 'code', py: 'file', go: 'file', rs: 'file', svg: 'image', png: 'image', jpg: 'image', jpeg: 'image', webp: 'image', gif: 'image' };

export class FileExplorer {
  constructor(options) {
    this.mount = options.mount;
    this.onOpen = options.onOpen;
    this.onAction = options.onAction || (() => {});
    this.expanded = new Set();
    this.children = new Map();
    this.active = '';
    this.changed = new Set();
    this.filter = '';
    this.loading = false;
    this.rendered = false;
  }

  setChanged(paths) {
    this.changed = new Set(paths || []);
    if (this.rendered) this.render();
  }

  setActive(filePath) {
    this.active = filePath || '';
    if (this.rendered) this.render();
  }

  async load() {
    this.loading = true;
    if (!this.rendered) this.mount.innerHTML = '<div class="tree-loading"><span class="tool-spinner"></span><span>Listing files…</span></div>';
    try {
      const info = await window.qoder.workspace.info();
      if (!info) { this.mount.innerHTML = emptyTree(); this.rendered = false; return; }
      const root = await window.qoder.workspace.list('');
      this.children.set('', root);
      this.rendered = true;
      this.render();
    } catch (error) {
      this.mount.innerHTML = '<div class="tree-empty">' + icon('alert', 14) + '<span>' + escapeHtml(error.message) + '</span></div>';
    } finally { this.loading = false; }
  }

  async expand(path) {
    if (this.children.has(path)) return;
    const children = await window.qoder.workspace.list(path);
    this.children.set(path, children);
  }

  async toggle(path) {
    if (this.expanded.has(path)) this.expanded.delete(path);
    else {
      this.expanded.add(path);
      try { await this.expand(path); } catch (error) { this.onAction('error', { message: error.message }); }
    }
    this.render();
  }

  async search(query) {
    this.filter = query || '';
    if (!this.filter) { this.render(); return; }
    try {
      const results = await window.qoder.workspace.search(this.filter);
      this.mount.innerHTML = '<div class="tree-search-head"><span>Results for “' + escapeHtml(this.filter) + '”</span><span class="count">' + results.length + '</span></div>' +
        (results.length ? results.slice(0, 80).map((item) => '<button type="button" class="tree-row file search-result" data-file="' + escapeHtml(item.path) + '">' + icon('file', 12) + '<span class="tree-name">' + escapeHtml(item.path) + '</span>' + (item.line ? '<span class="search-line">' + item.line + '</span>' : '') + '</button>').join('') : '<div class="tree-empty">No matches</div>');
      for (const button of this.mount.querySelectorAll('[data-file]')) button.addEventListener('click', () => this.onOpen(button.dataset.file));
    } catch (error) {
      this.mount.innerHTML = '<div class="tree-empty">' + escapeHtml(error.message) + '</div>';
    }
  }

  render() {
    const rows = [];
    const walk = (path, depth) => {
      const entries = this.children.get(path) || [];
      for (const entry of entries) {
        rows.push(rowHtml(entry, depth, this.active, this.changed, this.expanded.has(entry.path)));
        if (entry.type === 'directory' && this.expanded.has(entry.path)) walk(entry.path, depth + 1);
      }
    };
    walk('', 0);
    this.rendered = true;
    this.mount.innerHTML = '<div class="tree-root">' + rows.join('') + '</div>' + (rows.length ? '' : '<div class="tree-empty">This folder is empty.</div>');
    for (const row of this.mount.querySelectorAll('[data-dir]')) {
      row.addEventListener('click', () => void this.toggle(row.dataset.dir));
    }
    for (const row of this.mount.querySelectorAll('[data-file]')) {
      row.addEventListener('click', () => this.onOpen(row.dataset.file));
      row.addEventListener('contextmenu', (event) => {
        event.preventDefault();
        this.menu(row.dataset.file, row.dataset.kind, event.clientX, event.clientY);
      });
    }
    for (const row of this.mount.querySelectorAll('[data-dir]')) {
      row.addEventListener('contextmenu', (event) => {
        event.preventDefault();
        this.menu(row.dataset.dir, 'directory', event.clientX, event.clientY);
      });
    }
  }

  menu(path, kind, x, y) {
    const items = [{ id: 'open', icon: kind === 'directory' ? 'folder' : 'file', label: kind === 'directory' ? 'Open folder' : 'Open file' },
      { id: 'reveal', icon: 'external', label: 'Reveal in file manager' }];
    items.push({ separator: true });
    items.push({ id: 'rename', icon: 'edit', label: 'Rename…' });
    items.push({ id: 'delete', icon: 'trash', label: 'Move to trash', danger: true });
    openContextMenu(x, y, items, (item) => {
      if (item.id === 'open') { if (kind === 'directory') void this.toggle(path); else this.onOpen(path); return; }
      this.onAction(item.id, { path, kind });
    });
  }
}

function rowHtml(entry, depth, active, changed, open) {
  const isDir = entry.type === 'directory';
  const cls = 'tree-row ' + (isDir ? 'dir' : 'file') + (active === entry.path ? ' active' : '') + (changed.has(entry.path) ? ' changed' : '');
  const attrib = isDir ? 'data-dir="' + escapeHtml(entry.path) + '"' : 'data-file="' + escapeHtml(entry.path) + '" data-kind="file"';
  return '<button type="button" class="' + cls + '" ' + attrib + ' style="padding-left:' + (8 + depth * 13) + 'px" title="' + escapeHtml(entry.path) + '">' +
    (isDir ? '<span class="tree-arrow ' + (open ? 'open' : '') + '">' + icon('chevron-right', 10) + '</span>' + icon('folder', 13) : '<span class="tree-arrow"></span>' + icon(FILE_ICONS[entry.extension] || 'file', 12)) +
    '<span class="tree-name">' + escapeHtml(entry.name) + '</span>' + (changed.has(entry.path) ? '<span class="tree-dot" title="Modified by Qoder"></span>' : '') + '</button>';
}

function emptyTree() {
  return '<div class="tree-empty"><div class="tree-empty-icon">' + icon('folder', 18) + '</div><strong>No folder open</strong><span>Open a project to browse and edit files.</span></div>';
}
