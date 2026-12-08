// Live preview panel: one Chromium <webview> docked on the right of the shell.
//
// The view only exists while the panel is open. Closing it removes the element,
// which tears down its guest process, so an idle app carries no browser cost.
// Test commands run by the agent open it automatically and close it again when
// the command finishes, so a test run never leaves a renderer behind.

export const DEFAULT_PREVIEW_URL = 'http://localhost:3000';
const STORAGE_KEY = 'preview.url';

/** Whether an agent command looks like a test run that wants a live browser. */
export function looksLikeTestCommand(command) {
  const text = String(command || '');
  if (!text.trim()) return false;
  if (/\b(npm|pnpm|yarn|bun|deno)\s+(run\s+)?(test|tests|spec|specs|e2e)\b/.test(text)) return true;
  if (/\b(vitest|jest|mocha|playwright|cypress|puppeteer|pytest|phpunit|rspec|tox|nox)\b/.test(text)) return true;
  if (/\b(go|cargo|dotnet|mvn|gradle|swift)\s+test\b/.test(text)) return true;
  if (/\b(make|just)\s+(test|tests|check)\b/.test(text)) return true;
  return false;
}

/** Normalize a typed address into an http(s) URL, or '' when it is unusable. */
export function normalizePreviewUrl(raw) {
  const text = String(raw || '').trim();
  if (!text) return '';
  const withScheme = /^[a-z][a-z0-9+.-]*:\/\//i.test(text) ? text : 'http://' + text;
  let url;
  try { url = new URL(withScheme); } catch { return ''; }
  if (url.protocol !== 'http:' && url.protocol !== 'https:') return '';
  return url.toString();
}

function readSavedUrl() {
  try {
    return normalizePreviewUrl(window.localStorage.getItem(STORAGE_KEY)) || DEFAULT_PREVIEW_URL;
  } catch {
    return DEFAULT_PREVIEW_URL;
  }
}

function saveUrl(url) {
  try { window.localStorage.setItem(STORAGE_KEY, url); } catch { /* storage is optional */ }
}

export class BrowserPreview {
  constructor({ dom, onToast = () => {}, onVisibleChange = () => {} } = {}) {
    this.dom = dom;
    this.onToast = onToast;
    this.onVisibleChange = onVisibleChange;
    this.visible = false;
    this.url = readSavedUrl();
    this.view = null;
    this.loading = false;
    this.autoOpened = false;
    this.bind();
  }

  bind() {
    const { form, input, back, forward, reload, external, close } = this.dom;
    form?.addEventListener('submit', (event) => {
      event.preventDefault();
      this.navigate(input?.value);
    });
    back?.addEventListener('click', () => { try { if (this.view?.canGoBack()) this.view.goBack(); } catch { /* gone */ } });
    forward?.addEventListener('click', () => { try { if (this.view?.canGoForward()) this.view.goForward(); } catch { /* gone */ } });
    reload?.addEventListener('click', () => { try { this.view?.reload(); } catch { /* gone */ } });
    external?.addEventListener('click', () => { if (this.url) window.qoder.app.openExternal(this.url); });
    close?.addEventListener('click', () => this.close());
    input?.addEventListener('focus', () => input.select());
    input?.addEventListener('keydown', (event) => { if (event.key === 'Escape') { input.value = this.url; input.blur(); } });
  }

  toggle() {
    if (this.visible) this.close();
    else this.open(this.url, { auto: false });
  }

  open(url, { auto = false } = {}) {
    const target = normalizePreviewUrl(url) || this.url || DEFAULT_PREVIEW_URL;
    this.url = target;
    this.autoOpened = auto;
    this.show();
    this.load(target);
  }

  /** Open for an agent test run, unless the user already has the panel open. */
  openForTest(command) {
    if (!looksLikeTestCommand(command)) return false;
    if (this.visible) return false;
    this.open(this.url, { auto: true });
    return true;
  }

  /** Close only the browser this panel opened for a test run. */
  closeForTest() {
    if (!this.visible || !this.autoOpened) return false;
    this.close();
    return true;
  }

  /** A test command started: show the preview without stealing a manual panel. */
  noteToolStart(tool) {
    const command = tool?.args?.command;
    if (!tool?.id || !looksLikeTestCommand(command)) return;
    this.testToolId = tool.id;
    if (!this.visible) this.open(this.url, { auto: true });
  }

  /** The test command finished: drop the auto-opened browser and its process. */
  noteToolEnd(tool) {
    if (!this.testToolId || tool?.id !== this.testToolId) return;
    this.testToolId = null;
    this.closeForTest();
  }

  /** A turn ended, so no test can still be running. */
  noteTurnEnd() {
    this.testToolId = null;
    this.closeForTest();
  }

  show() {
    if (this.visible) return;
    this.visible = true;
    this.dom.panel?.classList.remove('is-hidden');
    document.body.classList.add('preview-open');
    this.onVisibleChange(true);
    this.paintUrl();
  }

  /** Attach the guest process once; `src` must be set before the element is
   *  attached, because the main process vets the initial address. */
  mount(src) {
    if (this.view && this.view.isConnected) return;
    const view = document.createElement('webview');
    // The preview loads untrusted local pages: no preload, no Node, sandboxed.
    view.setAttribute('webpreferences', 'contextIsolation=yes,sandbox=yes');
    if (src) view.setAttribute('src', src);
    view.className = 'preview-view';
    view.addEventListener('did-start-loading', () => this.setLoading(true));
    view.addEventListener('did-stop-loading', () => { this.setLoading(false); this.paintUrl(); this.paintNav(); });
    view.addEventListener('dom-ready', () => { this.paintUrl(); this.paintNav(); });
    view.addEventListener('did-navigate', (event) => this.adoptUrl(event.url));
    view.addEventListener('did-navigate-in-page', (event) => this.adoptUrl(event.url));
    view.addEventListener('page-title-updated', (event) => this.setTitle(event.title));
    view.addEventListener('did-fail-load', (event) => {
      if (!event || event.errorCode === -3 || event.isMainFrame === false) return;
      this.setLoading(false);
      this.setStatus('Could not load ' + (event.validatedURL || this.url) + (event.errorDescription ? ' — ' + event.errorDescription : ''), 'error');
    });
    view.addEventListener('render-process-gone', () => {
      this.setStatus('The preview crashed. Reload to try again.', 'error');
      this.setLoading(false);
    });
    this.dom.body?.appendChild(view);
    this.view = view;
  }

  /** Create the guest if needed, otherwise reuse it for the new address. */
  load(url) {
    const fresh = !this.view || !this.view.isConnected;
    this.mount(url);
    if (!fresh) { this.setSource(url); return; }
    this.setTitle('');
    this.paintUrl();
    this.setStatus('Loading ' + url + '…');
  }

  setSource(url) {
    this.setStatus('Loading ' + url + '…');
    this.setTitle('');
    this.paintUrl();
    try {
      if (this.view.getAttribute('src') === url) this.view.reload();
      else this.view.setAttribute('src', url);
    } catch {
      this.setStatus('The preview could not open ' + url + '.', 'error');
    }
  }

  navigate(raw) {
    const url = normalizePreviewUrl(raw);
    if (!url) {
      this.onToast('Enter an http:// or https:// address');
      this.paintUrl();
      return;
    }
    this.url = url;
    this.autoOpened = false;
    saveUrl(url);
    this.show();
    this.load(url);
  }

  adoptUrl(url) {
    const next = normalizePreviewUrl(url);
    if (!next) return;
    this.url = next;
    saveUrl(next);
    this.paintUrl();
    this.paintNav();
    if (!this.loading) this.setStatus('');
  }

  setLoading(loading) {
    this.loading = loading;
    this.dom.panel?.classList.toggle('is-loading', loading);
    if (loading) this.setStatus('Loading…');
    else if (this.dom.status?.dataset.kind !== 'error') this.setStatus('');
  }

  setStatus(text, kind = '') {
    const status = this.dom.status;
    if (!status) return;
    status.textContent = text || '';
    status.dataset.kind = kind;
    status.classList.toggle('is-hidden', !text);
  }

  setTitle(title) {
    const label = String(title || '').trim();
    if (this.dom.title) this.dom.title.textContent = label || 'Live preview';
  }

  paintUrl() {
    const input = this.dom.input;
    if (!input || document.activeElement === input) return;
    input.value = this.url || '';
  }

  paintNav() {
    let back = false;
    let forward = false;
    try { back = Boolean(this.view?.canGoBack()); forward = Boolean(this.view?.canGoForward()); } catch { /* gone */ }
    if (this.dom.back) this.dom.back.disabled = !back;
    if (this.dom.forward) this.dom.forward.disabled = !forward;
  }

  close() {
    this.teardown();
    this.visible = false;
    this.autoOpened = false;
    this.dom.panel?.classList.add('is-hidden');
    document.body.classList.remove('preview-open');
    this.onVisibleChange(false);
  }

  teardown() {
    const view = this.view;
    this.view = null;
    if (!view) return;
    // Removing the element detaches the guest, which ends its renderer process.
    try { view.stop?.(); } catch { /* already gone */ }
    try { view.remove(); } catch { /* already gone */ }
    this.setStatus('');
    this.setLoading(false);
    this.setTitle('');
    this.paintNav();
  }

  destroy() {
    this.teardown();
  }
}
