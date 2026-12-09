import { icon } from './icons.js';

export const $ = (selector, root = document) => root.querySelector(selector);
export const $$ = (selector, root = document) => [...root.querySelectorAll(selector)];

export function escapeHtml(value) {
  return String(value ?? '')
    .replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;').replace(/'/g, '&#39;');
}

export function debounce(fn, wait = 200) {
  let timer = null;
  return (...args) => {
    clearTimeout(timer);
    timer = setTimeout(() => fn(...args), wait);
  };
}

export function relativeTime(ts) {
  if (!ts) return '';
  const diff = Date.now() - Number(ts);
  if (diff < 60000) return 'now';
  if (diff < 3600000) return Math.floor(diff / 60000) + 'm';
  if (diff < 86400000) return Math.floor(diff / 3600000) + 'h';
  if (diff < 604800000) return Math.floor(diff / 86400000) + 'd';
  return new Date(ts).toLocaleDateString(undefined, { month: 'short', day: 'numeric' });
}

export function formatBytes(bytes) {
  const n = Number(bytes) || 0;
  if (n < 1024) return n + ' B';
  if (n < 1024 * 1024) return (n / 1024).toFixed(n < 10240 ? 1 : 0) + ' KB';
  return (n / 1024 / 1024).toFixed(1) + ' MB';
}

export function basename(filePath) {
  return String(filePath || '').split(/[\\/]/).filter(Boolean).pop() || '';
}

export function dirname(filePath) {
  const clean = String(filePath || '').replace(/\\/g, '/');
  const index = clean.lastIndexOf('/');
  return index > 0 ? clean.slice(0, index) : '';
}

export function languageLabel(name) {
  const ext = String(name || '').toLowerCase().split('.').pop();
  return ({ js: 'JavaScript', mjs: 'JavaScript', cjs: 'JavaScript', ts: 'TypeScript', tsx: 'TypeScript React',
    jsx: 'JavaScript React', json: 'JSON', md: 'Markdown', css: 'CSS', html: 'HTML', py: 'Python', go: 'Go',
    rs: 'Rust', java: 'Java', c: 'C', h: 'C header', cpp: 'C++', sh: 'Shell', yml: 'YAML', yaml: 'YAML',
    toml: 'TOML', sql: 'SQL', svg: 'SVG', txt: 'Text' }[ext] || (ext ? ext.toUpperCase() : 'Text'));
}

export function hostPopover() { return document.getElementById('popover-root'); }

export function closePopover() {
  const host = hostPopover();
  if (!host) return;
  if (host._outside) { document.removeEventListener('mousedown', host._outside, true); host._outside = null; }
  host.classList.add('is-hidden');
  host.innerHTML = '';
  host.onmousedown = null;
}

export function openPopover(anchor, html, options = {}) {
  const host = hostPopover();
  if (!host) return null;
  if (host._outside) { document.removeEventListener('mousedown', host._outside, true); host._outside = null; }
  host.classList.remove('is-hidden');
  host.innerHTML = '<div class="popover" role="menu">' + html + '</div>';
  const pop = host.querySelector('.popover');
  const rect = anchor.getBoundingClientRect();
  const width = pop.offsetWidth;
  const height = pop.offsetHeight;
  let left = rect.left;
  if (options.align === 'right') left = rect.right - width;
  if (left + width > window.innerWidth - 8) left = window.innerWidth - width - 8;
  left = Math.max(8, left);
  let top = rect.bottom + 6;
  if (top + height > window.innerHeight - 8) top = Math.max(8, rect.top - height - 6);
  pop.style.left = left + 'px';
  pop.style.top = top + 'px';
  // The root layer ignores pointer events, so outside clicks are caught at the
  // document level; a click anywhere outside the popover closes it.
  host._outside = (event) => {
    if (pop.contains(event.target)) return;
    closePopover();
  };
  document.addEventListener('mousedown', host._outside, true);
  if (options.onMount) options.onMount(pop);
  return pop;
}

export function menuHtml(items) {
  return items.map((item) => {
    if (item.separator) return '<div class="popover-sep"></div>';
    return '<button type="button" class="popover-item ' + (item.active ? 'active ' : '') + (item.danger ? 'danger' : '') + '" data-menu-id="' + escapeHtml(item.id) + '">' +
      (item.icon ? '<span data-icon="' + escapeHtml(item.icon) + '"></span>' : '') +
      '<span class="pi-main">' + escapeHtml(item.label) + (item.hint ? '<small>' + escapeHtml(item.hint) + '</small>' : '') + '</span>' +
      (item.active ? '<span class="pi-check">' + icon('check', 13) + '</span>' : '') + '</button>';
  }).join('');
}

export function wireMenu(pop, items, onPick) {
  for (const button of pop.querySelectorAll('[data-menu-id]')) {
    button.addEventListener('click', () => {
      const item = items.find((entry) => entry.id === button.dataset.menuId);
      closePopover();
      if (item && onPick) onPick(item);
    });
  }
}

export function openContextMenu(x, y, items, onPick) {
  const host = document.getElementById('context-menu');
  if (!host) return;
  host.classList.remove('is-hidden');
  host.innerHTML = items.map((item) => item.separator
    ? '<div class="separator"></div>'
    : '<button type="button" class="' + (item.danger ? 'danger' : '') + '" data-id="' + escapeHtml(item.id) + '">' + (item.icon ? icon(item.icon, 13) : '') + '<span>' + escapeHtml(item.label) + '</span></button>').join('');
  host.style.left = Math.min(x, window.innerWidth - 180) + 'px';
  host.style.top = Math.min(y, window.innerHeight - host.offsetHeight - 8) + 'px';
  const close = (event) => {
    if (event && host.contains(event.target)) return;
    host.classList.add('is-hidden'); host.innerHTML = '';
    document.removeEventListener('mousedown', close, true);
    window.removeEventListener('blur', close);
  };
  host.querySelectorAll('[data-id]').forEach((button) => {
    button.addEventListener('click', () => {
      const item = items.find((entry) => entry.id === button.dataset.id);
      close();
      if (item && onPick) onPick(item);
    });
  });
  setTimeout(() => document.addEventListener('mousedown', close, true), 0);
  window.addEventListener('blur', close);
}

const TOKEN_UNITS = ['', 'k', 'M', 'B', 'T', 'P', 'E'];

export function formatTokens(value) {
  const n = Number(value);
  if (!Number.isFinite(n) || n <= 0) return '0';
  let scaled = n;
  let unit = 0;
  while (scaled >= 1000 && unit < TOKEN_UNITS.length - 1) { scaled /= 1000; unit += 1; }
  if (unit === 0) return String(Math.round(scaled));
  if (unit === 1) return (scaled >= 100 ? Math.round(scaled) : scaled.toFixed(1).replace(/\.0$/, '')) + 'k';
  return (scaled >= 100 ? Math.round(scaled) : scaled.toFixed(2).replace(/0$/, '').replace(/\.$/, '')) + TOKEN_UNITS[unit];
}

export function formatExactTokens(value) {
  const n = Number(value);
  return Number.isFinite(n) ? Math.round(n).toLocaleString('en-US') : '0';
}

export function formatUsd(value) {
  const n = Number(value) || 0;
  if (n === 0) return '$0.00';
  if (n < 0.01) return '$' + n.toFixed(4);
  return '$' + n.toFixed(2);
}

export function windowControls() {
  for (const host of document.querySelectorAll('[data-window-controls]')) {
    const onboarding = !!host.closest('.onboarding-controls');
    const html = '<button type="button" class="win-btn" data-win="minimize" title="Minimize">' + icon('minimize', 12) + '</button>' +
      (onboarding ? '' : '<button type="button" class="win-btn" data-win="maximize" title="Maximize">' + icon('maximize', 12) + '</button>') +
      '<button type="button" class="win-btn close" data-win="close" title="Close">' + icon('close', 12) + '</button>';
    host.innerHTML = html;
    host.addEventListener('click', (event) => {
      const button = event.target.closest('[data-win]');
      if (!button) return;
      const action = button.dataset.win;
      if (action === 'minimize') window.qoder.window.minimize();
      else if (action === 'maximize') window.qoder.window.maximize();
      else window.qoder.window.close();
    });
  }
}
