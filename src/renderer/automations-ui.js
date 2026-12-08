import { icon } from './icons.js';
import { escapeHtml, relativeTime } from './ui.js';
import { openModal, closeModal, confirmDialog } from './modal.js';
import { toast } from './toasts.js';

const SCHEDULES = [
  ['manual', 'On demand'],
  ['hourly', 'Every hour'],
  ['daily', 'Every day'],
  ['weekly', 'Every week']
];

export class AutomationsUI {
  constructor(options) {
    this.mount = options.mount;
    this.emptyEl = options.emptyEl;
    this.onRun = options.onRun || (() => {});
    this.items = [];
    this.busy = false;
  }

  scheduleLabel(schedule) {
    return (SCHEDULES.find((entry) => entry[0] === schedule) || SCHEDULES[0])[1];
  }

  async load() {
    try {
      this.items = await window.qoder.automations.list();
    } catch {
      this.items = [];
    }
    this.render();
  }

  render() {
    if (!this.mount) return;
    this.mount.innerHTML = this.items.map((item) =>
      '<button type="button" class="automation-item" data-automation="' + escapeHtml(item.id) + '">' +
      '<span class="automation-icon">' + icon('bolt', 13) + '</span>' +
      '<span class="automation-copy"><strong>' + escapeHtml(item.name) + '</strong>' +
      '<small>' + escapeHtml(this.scheduleLabel(item.schedule)) + ' · ' + escapeHtml(item.lastRun ? relativeTime(item.lastRun) : 'never run') + '</small></span>' +
      (item.enabled ? '<span class="automation-state"></span>' : '') + '</button>').join('');
    this.emptyEl?.classList.toggle('is-hidden', this.items.length > 0);
    for (const button of this.mount.querySelectorAll('.automation-item')) {
      button.addEventListener('click', () => {
        const item = this.items.find((entry) => entry.id === button.dataset.automation);
        if (item) this.openEditor(item);
      });
    }
  }

  openEditor(item) {
    const record = item || { id: '', name: '', prompt: '', schedule: 'manual', enabled: true };
    const body = '<div class="automation-form">' +
      '<div class="field"><label for="auto-name">Name</label><input class="input" id="auto-name" maxlength="80" placeholder="Morning project review" value="' + escapeHtml(record.name) + '"></div>' +
      '<div class="field"><label for="auto-prompt">Prompt</label><textarea class="textarea" id="auto-prompt" rows="5" placeholder="Review open changes and summarise what needs attention.">' + escapeHtml(record.prompt) + '</textarea><small>Runs in a new task with your current project and model.</small></div>' +
      '<div class="field"><label for="auto-schedule">When</label><select class="select" id="auto-schedule">' +
      SCHEDULES.map(([value, label]) => '<option value="' + value + '"' + (record.schedule === value ? ' selected' : '') + '>' + label + '</option>').join('') +
      '</select></div>' +
      '<label class="switch-row"><span><strong>Enabled</strong><small>Allow this automation to run</small></span><input type="checkbox" id="auto-enabled"' + (record.enabled ? ' checked' : '') + '></label>' +
      '</div>';
    const footer = (item ? '<button type="button" class="btn btn-danger" data-auto-delete>Delete</button>' : '') +
      '<span style="flex:1"></span><button type="button" class="btn btn-ghost" data-modal-close>Cancel</button>' +
      '<button type="button" class="btn btn-outline" data-auto-run>Save &amp; run</button>' +
      '<button type="button" class="btn btn-primary" data-auto-save>Save</button>';
    let busy = false;
    openModal({
      title: item ? 'Edit automation' : 'New automation',
      subtitle: 'Reuse a prompt as a repeatable task.',
      body,
      footer,
      className: 'automation-modal',
      onMount: (node) => {
        const collect = () => ({
          name: node.querySelector('#auto-name').value.trim() || 'Untitled automation',
          prompt: node.querySelector('#auto-prompt').value.trim(),
          schedule: node.querySelector('#auto-schedule').value,
          enabled: node.querySelector('#auto-enabled').checked
        });
        const saveRecord = async () => {
          const patch = collect();
          if (!patch.prompt) { toast('Add a prompt first', 'error'); throw new Error('Prompt required'); }
          if (item?.id) patch.id = item.id;
          return window.qoder.automations.save(patch);
        };
        node.querySelector('[data-auto-save]')?.addEventListener('click', async (event) => {
          if (busy) return;
          busy = true; event.currentTarget.disabled = true;
          try {
            await saveRecord();
            await this.load();
            closeModal();
            toast('Automation saved', 'success');
          } catch (error) {
            if (error.message !== 'Prompt required') toast(error.message, 'error');
          } finally {
            busy = false;
            if (event.currentTarget) event.currentTarget.disabled = false;
          }
        });
        node.querySelector('[data-auto-run]')?.addEventListener('click', async (event) => {
          if (busy) return;
          busy = true; event.currentTarget.disabled = true;
          try {
            const saved = await saveRecord();
            await this.load();
            closeModal();
            await this.onRun(saved);
          } catch (error) {
            if (error.message !== 'Prompt required') toast(error.message, 'error');
          } finally {
            busy = false;
            if (event.currentTarget) event.currentTarget.disabled = false;
          }
        });
        node.querySelector('[data-auto-delete]')?.addEventListener('click', async () => {
          if (!item?.id) return;
          const ok = await confirmDialog({ title: 'Delete automation?', message: 'Saved runs are not affected.', confirmLabel: 'Delete', danger: true });
          if (!ok) return;
          try {
            await window.qoder.automations.remove(item.id);
            await this.load();
            closeModal();
            toast('Automation deleted', 'success');
          } catch (error) {
            toast(error.message, 'error');
          }
        });
        node.querySelectorAll('[data-modal-close]').forEach((button) => button.addEventListener('click', () => closeModal()));
        requestAnimationFrame(() => node.querySelector('#auto-name')?.focus());
      }
    });
  }
}
