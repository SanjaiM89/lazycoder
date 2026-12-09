import { toast } from './toasts.js';

const ANSI = /[\u001B\u009B][[\]()#;?]*(?:(?:(?:[a-zA-Z\d]*(?:;[-a-zA-Z\d\/#&.:=?%@~_]+)*)?\u0007)|(?:(?:\d{1,4}(?:;\d{0,4})*)?[\dA-PR-TZcf-nq-uy=><~]))/g;

function clean(text) {
  return String(text || '').replace(ANSI, '').replace(/\r\n/g, '\n').replace(/\r/g, '\n');
}

export class TerminalPanel {
  constructor(options) {
    this.dom = options.dom;
    this.onVisible = options.onVisible || (() => {});
    this.id = null;
    this.cwd = '';
    this.buffer = '';
    this.history = [];
    this.index = 0;
    this.visible = false;
    this.starting = false;
    this.bind();
    window.qoder.terminal.onData((payload) => this.onData(payload));
    window.qoder.terminal.onExit((payload) => this.onExit(payload));
    window.addEventListener('beforeunload', () => { if (this.id) window.qoder.terminal.stop(this.id); });
  }

  bind() {
    this.dom.close.addEventListener('click', () => this.toggle(false));
    this.dom.restart.addEventListener('click', () => this.restart());
    this.dom.screen.addEventListener('click', () => this.dom.input.focus());
    this.dom.input.addEventListener('keydown', (event) => this.onKey(event));
    this.dom.input.addEventListener('input', () => {
      if (this.dom.input.value.length > 4000) this.dom.input.value = this.dom.input.value.slice(0, 4000);
    });
  }

  async toggle(force) {
    const visible = typeof force === 'boolean' ? force : !this.visible;
    this.visible = visible;
    this.dom.panel.classList.toggle('is-hidden', !visible);
    this.onVisible(visible);
    if (!visible) { await this.close(); return; }
    if (!this.id) {
      const started = await this.start();
      if (!started) return;
    }
    requestAnimationFrame(() => this.dom.input.focus());
  }

  // Closing the terminal ends its shell: reopening starts a clean session
  // instead of resurrecting a terminal the user already closed.
  async close() {
    if (this.id) {
      try { await window.qoder.terminal.stop(this.id); } catch { /* already gone */ }
    }
    this.id = null;
    this.buffer = '';
    this.dom.output.textContent = '';
    this.dom.input.disabled = true;
    this.dom.cwd.textContent = '';
    this.onVisible(false);
  }

  async start() {
    if (this.starting) return false;
    this.starting = true;
    this.dom.output.textContent = 'Starting terminal…\n';
    try {
      const started = await window.qoder.terminal.start();
      this.id = started.id;
      this.cwd = started.cwd || '';
      this.buffer = '';
      this.dom.cwd.textContent = this.cwd;
      this.dom.prompt.textContent = '$';
      this.dom.output.textContent = '';
      this.dom.input.disabled = false;
      this.onVisible(true);
      return true;
    } catch (error) {
      this.dom.output.textContent = 'Terminal unavailable: ' + error.message + '\n';
      toast(error.message, 'error');
      return false;
    } finally {
      this.starting = false;
    }
  }

  async restart() {
    if (this.id) {
      try { await window.qoder.terminal.stop(this.id); } catch { /* ignore */ }
    }
    this.id = null;
    this.buffer = '';
    await this.start();
  }

  async run(command) {
    await this.toggle(true);
    if (!this.id) return false;
    this.history.push(command);
    this.history = this.history.slice(-80);
    this.index = this.history.length;
    await window.qoder.terminal.input({ id: this.id, data: command + '\n' });
    return true;
  }

  onData(payload) {
    if (!payload || payload.id !== this.id) return;
    this.buffer += clean(payload.data || '');
    if (this.buffer.length > 400000) this.buffer = this.buffer.slice(-300000);
    this.dom.output.textContent = this.buffer;
    this.dom.screen.scrollTop = this.dom.screen.scrollHeight;
  }

  onExit(payload) {
    if (payload?.id !== this.id) return;
    this.buffer += '\n[terminal exited' + (payload.code !== undefined ? ' with code ' + payload.code : '') + ']\n';
    this.dom.output.textContent = this.buffer;
    this.id = null;
    this.dom.input.disabled = true;
    this.onVisible(this.visible);
  }

  onKey(event) {
    if (!this.id) return;
    if (event.key === 'Enter') {
      event.preventDefault();
      const value = this.dom.input.value;
      this.history.push(value);
      this.history = this.history.slice(-80);
      this.index = this.history.length;
      this.dom.input.value = '';
      void window.qoder.terminal.input({ id: this.id, data: value + '\n' });
    } else if (event.key === 'ArrowUp') {
      event.preventDefault();
      if (!this.history.length) return;
      this.index = Math.max(0, this.index - 1);
      this.dom.input.value = this.history[this.index] || '';
    } else if (event.key === 'ArrowDown') {
      event.preventDefault();
      this.index = Math.min(this.history.length, this.index + 1);
      this.dom.input.value = this.history[this.index] || '';
    } else if (event.key === 'l' && event.ctrlKey) {
      event.preventDefault();
      this.buffer = '';
      this.dom.output.textContent = '';
    } else if (event.key === 'c' && event.ctrlKey) {
      event.preventDefault();
      this.dom.input.value = '';
      if (this.id) void window.qoder.terminal.input({ id: this.id, data: '\u0003' });
    }
  }
}
