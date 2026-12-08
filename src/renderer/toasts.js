import { icon } from './icons.js';

const ICONS = { success: 'check', error: 'alert', warning: 'alert', info: 'info' };

export function toast(message, type = 'info', options = {}) {
  const host = document.getElementById('toasts');
  if (!host) return () => {};
  const kind = ['success', 'error', 'warning', 'info'].includes(type) ? type : 'info';
  const title = typeof options === 'string' ? options : options.title;
  const timeout = typeof options === 'number' ? options : (options.timeout ?? 3600);
  const el = document.createElement('div');
  el.className = 'toast ' + kind;
  el.innerHTML = '<span class="toast-icon">' + icon(ICONS[kind], 11) + '</span><div class="toast-body">' +
    (title ? '<strong>' + escape(title) + '</strong>' : '') + '<span>' + escape(message) + '</span></div>' +
    '<button type="button" aria-label="Dismiss">' + icon('close', 11) + '</button>';
  host.appendChild(el);
  let done = false;
  const close = () => {
    if (done) return;
    done = true;
    el.classList.add('out');
    setTimeout(() => el.remove(), 200);
  };
  el.querySelector('button').addEventListener('click', close);
  if (timeout > 0) setTimeout(close, timeout);
  return close;
}

function escape(value) {
  return String(value ?? '').replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
}
