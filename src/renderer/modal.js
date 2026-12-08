import { icon } from './icons.js';
import { escapeHtml } from './ui.js';

let activeClose = null;
let activeKey = null;

export function openModal({ title, subtitle = '', body = '', footer = '', className = '', onMount, onClose, flush = false }) {
  const root = document.getElementById('modal-root');
  const modal = document.getElementById('modal');
  if (!root || !modal) return null;
  closeModal();
  root.classList.remove('is-hidden');
  modal.className = 'modal ' + className;
  modal.innerHTML = '<div class="modal-head"><div style="flex:1;min-width:0"><h3>' + escapeHtml(title) + '</h3>' +
    (subtitle ? '<p>' + escapeHtml(subtitle) + '</p>' : '') + '</div>' +
    '<button type="button" class="icon-btn" data-modal-close title="Close">' + icon('close', 14) + '</button></div>' +
    '<div class="modal-body' + (flush ? ' flush' : '') + '">' + body + '</div>' +
    (footer ? '<div class="modal-foot">' + footer + '</div>' : '');
  activeClose = onClose || null;
  const dismiss = () => closeModal();
  modal.querySelector('[data-modal-close]')?.addEventListener('click', dismiss);
  const scrim = root.querySelector('[data-close-modal]');
  if (scrim) scrim.onclick = dismiss;
  activeKey = (event) => {
    if (event.key !== 'Escape') return;
    event.preventDefault();
    event.stopPropagation();
    dismiss();
  };
  document.addEventListener('keydown', activeKey, true);
  if (onMount) onMount(modal);
  return modal;
}

export function closeModal() {
  const root = document.getElementById('modal-root');
  const modal = document.getElementById('modal');
  if (!root || !modal) return;
  if (root.classList.contains('is-hidden')) return;
  root.classList.add('is-hidden');
  modal.innerHTML = '';
  if (activeKey) document.removeEventListener('keydown', activeKey, true);
  activeKey = null;
  const close = activeClose;
  activeClose = null;
  if (close) close();
}

export function isModalOpen() {
  const root = document.getElementById('modal-root');
  return Boolean(root && !root.classList.contains('is-hidden'));
}

export function confirmDialog({ title = 'Are you sure?', message = '', confirmLabel = 'Confirm', danger = false }) {
  return new Promise((resolve) => {
    let settled = false;
    const finish = (value) => { if (settled) return; settled = true; closeModal(); resolve(value); };
    openModal({
      title,
      subtitle: message,
      className: 'narrow',
      onClose: () => finish(false),
      body: '<p style="margin:0;color:var(--text-secondary);font-size:12px;line-height:1.65">' + escapeHtml(message) + '</p>',
      footer: '<button type="button" class="btn btn-ghost" data-cancel>Cancel</button>' +
        '<button type="button" class="btn ' + (danger ? 'btn-danger' : 'btn-primary') + '" data-confirm>' + escapeHtml(confirmLabel) + '</button>',
      onMount: (modal) => {
        modal.querySelector('[data-cancel]').addEventListener('click', () => finish(false));
        modal.querySelector('[data-confirm]').addEventListener('click', () => finish(true));
      }
    });
  });
}

export function promptDialog({ title = 'Rename', label = 'Name', value = '', confirmLabel = 'Save' }) {
  return new Promise((resolve) => {
    let settled = false;
    const finish = (result) => { if (settled) return; settled = true; closeModal(); resolve(result); };
    openModal({
      title,
      className: 'narrow',
      onClose: () => finish(null),
      body: '<div class="field"><label>' + escapeHtml(label) + '</label><input class="input" data-prompt-input value="' + escapeHtml(value) + '"></div>',
      footer: '<button type="button" class="btn btn-ghost" data-cancel>Cancel</button><button type="button" class="btn btn-primary" data-confirm>' + escapeHtml(confirmLabel) + '</button>',
      onMount: (modal) => {
        const input = modal.querySelector('[data-prompt-input]');
        input.focus(); input.select();
        input.addEventListener('keydown', (event) => { if (event.key === 'Enter') finish(input.value.trim() || null); });
        modal.querySelector('[data-cancel]').addEventListener('click', () => finish(null));
        modal.querySelector('[data-confirm]').addEventListener('click', () => finish(input.value.trim() || null));
      }
    });
  });
}
