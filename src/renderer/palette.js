import { icon } from './icons.js';
import { escapeHtml } from './ui.js';

export class CommandPalette {
  constructor(options = {}) {
    this.root = document.getElementById('palette');
    this.input = document.getElementById('palette-input');
    this.results = document.getElementById('palette-results');
    this.getCommands = options.getCommands || (() => []);
    this.getDynamic = options.getDynamic || null;
    this.onClose = options.onClose || null;
    this.active = 0;
    this.items = [];
    this.open = false;
    this.queryTimer = null;

    this.input?.addEventListener('input', () => this.refresh());
    this.input?.addEventListener('keydown', (event) => this.onKeyDown(event));
    this.root?.querySelector('[data-close-palette]')?.addEventListener('click', () => this.close());
    this.root?.addEventListener('mousedown', (event) => { if (event.target === this.root) this.close(); });
  }

  show() {
    if (!this.root) return;
    this.root.classList.remove('is-hidden');
    this.open = true;
    this.input.value = '';
    this.active = 0;
    this.refresh();
    requestAnimationFrame(() => this.input.focus());
  }

  close() {
    if (!this.root || !this.open) return;
    this.root.classList.add('is-hidden');
    this.open = false;
    this.input.blur();
    this.onClose?.();
  }

  refresh() {
    const query = this.input.value.trim();
    const base = this.getCommands().filter((command) => matches(command, query));
    this.items = base;
    this.render(query);
    clearTimeout(this.queryTimer);
    if (this.getDynamic) {
      this.queryTimer = setTimeout(async () => {
        try {
          const extra = await this.getDynamic(query);
          if (!this.open) return;
          if (extra?.length) {
            this.items = [...base, ...extra.filter((item) => !base.some((entry) => entry.id === item.id))];
            this.render(query);
          }
        } catch { /* dynamic providers are best effort */ }
      }, 120);
    }
  }

  render(query) {
    if (!this.results) return;
    if (!this.items.length) {
      this.results.innerHTML = '<div class="palette-empty">No matching commands' + (query ? ' for “' + escapeHtml(query) + '”' : '') + '</div>';
      return;
    }
    this.active = Math.min(this.active, this.items.length - 1);
    let section = '';
    this.results.innerHTML = this.items.map((item, index) => {
      let header = '';
      if (item.group && item.group !== section) { section = item.group; header = '<div class="palette-group">' + escapeHtml(item.group) + '</div>'; }
      return header + '<button type="button" class="palette-item ' + (index === this.active ? 'active' : '') + '" data-index="' + index + '">' +
        '<span class="palette-icon">' + icon(item.icon || 'command', 14) + '</span><span class="palette-copy"><span>' + highlight(item.label, query) + '</span>' +
        (item.hint ? '<small>' + escapeHtml(item.hint) + '</small>' : '') + '</span>' +
        (item.shortcut ? '<kbd>' + escapeHtml(item.shortcut) + '</kbd>' : '') + '</button>';
    }).join('');
    for (const button of this.results.querySelectorAll('[data-index]')) {
      button.addEventListener('mousemove', () => { this.active = Number(button.dataset.index); this.paintActive(); });
      button.addEventListener('click', () => this.choose(Number(button.dataset.index)));
    }
  }

  paintActive() {
    for (const button of this.results.querySelectorAll('.palette-item')) button.classList.toggle('active', Number(button.dataset.index) === this.active);
    this.results.querySelector('.palette-item.active')?.scrollIntoView({ block: 'nearest' });
  }

  onKeyDown(event) {
    if (event.key === 'Escape') { event.preventDefault(); this.close(); }
    else if (event.key === 'ArrowDown') { event.preventDefault(); this.active = Math.min(this.active + 1, this.items.length - 1); this.paintActive(); }
    else if (event.key === 'ArrowUp') { event.preventDefault(); this.active = Math.max(this.active - 1, 0); this.paintActive(); }
    else if (event.key === 'Enter') { event.preventDefault(); this.choose(this.active); }
  }

  choose(index) {
    const item = this.items[index];
    if (!item) return;
    this.close();
    setTimeout(() => item.run?.(), 0);
  }
}

function matches(item, query) {
  if (!query) return true;
  const haystack = (item.label + ' ' + (item.keywords || '') + ' ' + (item.hint || '')).toLowerCase();
  return query.toLowerCase().split(/\s+/).every((word) => haystack.includes(word));
}

function highlight(label, query) {
  if (!query) return escapeHtml(label);
  const index = label.toLowerCase().indexOf(query.toLowerCase().split(/\s+/)[0]);
  if (index < 0) return escapeHtml(label);
  const length = query.split(/\s+/)[0].length;
  return escapeHtml(label.slice(0, index)) + '<mark>' + escapeHtml(label.slice(index, index + length)) + '</mark>' + escapeHtml(label.slice(index + length));
}
