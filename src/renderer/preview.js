// Multi-tab Chromium browser panel docked on the right of the shell.
//
// Each tab hosts its own sandboxed <webview> inside #preview-body (created only
// when navigated to a valid http/https address) and is torn down when closed.
// Both the user and the AI agent (via preview_* tools) can open, inspect,
// interact with, and close as many tabs as needed.

import { icon } from './icons.js';
import { escapeHtml } from './ui.js';

export const DEFAULT_PREVIEW_URL = 'http://localhost:3000';

/** Whether an agent command looks like a test run. */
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

function tabLabel(tab) {
  const title = String(tab.title || '').trim();
  if (title) return title;
  if (tab.url) {
    try { return new URL(tab.url).host || tab.url; } catch { return tab.url; }
  }
  return 'New tab';
}

function waitForLoadSettle(tab, timeoutMs = 10000) {
  if (!tab?.view) return Promise.resolve();
  return new Promise((resolve) => {
    const waiters = tab.waiters || (tab.waiters = []);
    let done = false;
    const finish = () => {
      if (done) return;
      done = true;
      clearTimeout(timer);
      const idx = waiters.indexOf(finish);
      if (idx !== -1) waiters.splice(idx, 1);
      resolve();
    };
    const timer = setTimeout(finish, timeoutMs);
    waiters.push(finish);
  });
}

function settleTabWaiters(tab) {
  if (!tab?.waiters?.length) return;
  for (const fn of [...tab.waiters]) fn();
}

export class BrowserPreview {
  constructor({ dom, onToast = () => {}, onVisibleChange = () => {} } = {}) {
    this.dom = dom;
    this.onToast = onToast;
    this.onVisibleChange = onVisibleChange;
    this.visible = false;
    this.tabs = new Map();
    this.activeTabId = null;
    this._seq = 0;
    this.bind();
  }

  bind() {
    const { form, input, back, forward, reload, external, close, newTab, tabList } = this.dom;
    form?.addEventListener('submit', (event) => {
      event.preventDefault();
      this.navigate(input?.value);
    });
    back?.addEventListener('click', () => {
      const view = this.activeTab()?.view;
      try { if (view?.canGoBack()) view.goBack(); } catch { /* gone */ }
    });
    forward?.addEventListener('click', () => {
      const view = this.activeTab()?.view;
      try { if (view?.canGoForward()) view.goForward(); } catch { /* gone */ }
    });
    reload?.addEventListener('click', () => {
      const tab = this.activeTab();
      if (!tab) return;
      if (tab.view) { try { tab.view.reload(); } catch { /* gone */ } }
      else if (tab.url) this.loadTab(tab, tab.url);
    });
    external?.addEventListener('click', () => {
      const url = this.activeTab()?.url;
      if (url) window.qoder.app.openExternal(url);
    });
    close?.addEventListener('click', () => this.close());
    newTab?.addEventListener('click', () => {
      this.createTab({ url: '', open: true, owner: 'user', activate: true });
      setTimeout(() => this.dom.input?.focus(), 40);
    });
    tabList?.addEventListener('click', (event) => {
      const closeBtn = event.target.closest('[data-close-tab]');
      if (closeBtn) {
        event.stopPropagation();
        this.closeTab(closeBtn.dataset.closeTab);
        return;
      }
      const tabBtn = event.target.closest('[data-tab-id]');
      if (tabBtn) this.activateTab(tabBtn.dataset.tabId);
    });
    input?.addEventListener('focus', () => input.select());
    input?.addEventListener('keydown', (event) => {
      if (event.key === 'Escape') {
        input.value = this.activeTab()?.url || '';
        input.blur();
      }
    });
  }

  activeTab() {
    return this.activeTabId ? this.tabs.get(this.activeTabId) || null : null;
  }

  toggle() {
    if (this.visible) {
      this.close();
      return;
    }
    if (!this.tabs.size) {
      this.createTab({ url: '', open: true, owner: 'user', activate: true });
    } else {
      this.show();
    }
  }

  // Never auto-open the preview browser from shell tool commands.
  noteToolStart() {}
  noteToolEnd() {}
  noteTurnEnd() {}

  show() {
    if (!this.visible) {
      this.visible = true;
      this.dom.panel?.classList.remove('is-hidden');
      document.body.classList.add('preview-open');
      this.onVisibleChange(true);
    }
    this.syncActiveChrome();
  }

  createTab({ url = '', open = true, owner = 'user', tabId = null, activate = true } = {}) {
    const target = url ? normalizePreviewUrl(url) : '';
    if (url && !target) throw new Error('Invalid preview URL (only http:// and https:// are supported).');
    const id = tabId && this.tabs.has(tabId) ? tabId : (tabId || ('tab-' + (++this._seq)));
    let tab = this.tabs.get(id);
    if (!tab) {
      tab = { id, url: target, title: '', loading: false, error: '', owner, view: null, waiters: [] };
      this.tabs.set(id, tab);
    } else if (target) {
      tab.url = target;
    }
    if (activate || !this.activeTabId) this.activeTabId = id;
    if (open) this.show();
    if (target) this.loadTab(tab, target);
    this.renderTabs();
    this.syncActiveChrome();
    return tab;
  }

  mountTabView(tab, src) {
    if (tab.view && tab.view.isConnected) return;
    const view = document.createElement('webview');
    // The preview loads untrusted pages: no preload, no Node, sandboxed.
    view.setAttribute('webpreferences', 'contextIsolation=yes,sandbox=yes');
    view.setAttribute('src', src);
    view.className = 'preview-view' + (this.activeTabId === tab.id ? '' : ' is-hidden');
    view.addEventListener('did-start-loading', () => {
      tab.loading = true;
      tab.error = '';
      if (this.activeTabId === tab.id) this.syncActiveChrome();
      this.renderTabs();
    });
    view.addEventListener('did-stop-loading', () => {
      tab.loading = false;
      settleTabWaiters(tab);
      if (this.activeTabId === tab.id) this.syncActiveChrome();
      this.renderTabs();
    });
    view.addEventListener('dom-ready', () => {
      if (this.activeTabId === tab.id) this.syncActiveChrome();
    });
    view.addEventListener('did-navigate', (event) => {
      const next = normalizePreviewUrl(event.url);
      if (next) tab.url = next;
      if (this.activeTabId === tab.id) this.syncActiveChrome();
      this.renderTabs();
    });
    view.addEventListener('did-navigate-in-page', (event) => {
      const next = normalizePreviewUrl(event.url);
      if (next) tab.url = next;
      if (this.activeTabId === tab.id) this.syncActiveChrome();
    });
    view.addEventListener('page-title-updated', (event) => {
      tab.title = String(event.title || '').trim();
      if (this.activeTabId === tab.id) this.syncActiveChrome();
      this.renderTabs();
    });
    view.addEventListener('did-fail-load', (event) => {
      if (!event || event.errorCode === -3 || event.isMainFrame === false) return;
      tab.loading = false;
      tab.error = 'Could not load ' + (event.validatedURL || tab.url) + (event.errorDescription ? ' — ' + event.errorDescription : '');
      settleTabWaiters(tab);
      if (this.activeTabId === tab.id) this.syncActiveChrome();
      this.renderTabs();
    });
    view.addEventListener('render-process-gone', () => {
      tab.loading = false;
      tab.error = 'The preview crashed. Reload to try again.';
      settleTabWaiters(tab);
      if (this.activeTabId === tab.id) this.syncActiveChrome();
      this.renderTabs();
    });
    this.dom.body?.appendChild(view);
    tab.view = view;
  }

  loadTab(tab, url) {
    tab.url = url;
    tab.error = '';
    tab.title = '';
    const fresh = !tab.view || !tab.view.isConnected;
    this.mountTabView(tab, url);
    if (!fresh) {
      try {
        if (tab.view.getAttribute('src') === url) tab.view.reload();
        else tab.view.setAttribute('src', url);
      } catch {
        tab.error = 'The preview could not open ' + url + '.';
      }
    }
    tab.loading = true;
    if (this.activeTabId === tab.id) this.syncActiveChrome();
    this.renderTabs();
  }

  navigate(raw, { tabId = null } = {}) {
    const url = normalizePreviewUrl(raw);
    if (!url) {
      this.onToast('Enter an http:// or https:// address');
      this.syncActiveChrome();
      return null;
    }
    const tab = (tabId && this.tabs.get(tabId)) || this.activeTab() || this.createTab({ url, open: true, owner: 'user', activate: true });
    this.show();
    this.loadTab(tab, url);
    return tab;
  }

  activateTab(tabId) {
    if (!this.tabs.has(tabId)) return;
    this.activeTabId = tabId;
    for (const [id, tab] of this.tabs) {
      tab.view?.classList.toggle('is-hidden', id !== tabId);
    }
    this.renderTabs();
    this.syncActiveChrome();
  }

  closeTab(tabId) {
    if (tabId === 'all' || tabId === 'agent') {
      const ids = [...this.tabs.values()]
        .filter((tab) => tabId === 'all' || tab.owner === 'agent')
        .map((tab) => tab.id);
      for (const id of ids) this.destroyTab(id);
    } else {
      this.destroyTab(tabId);
    }
    if (!this.tabs.size) {
      this.close();
      return { closed: true, remaining: 0 };
    }
    if (!this.activeTabId || !this.tabs.has(this.activeTabId)) {
      const last = [...this.tabs.keys()].at(-1);
      this.activateTab(last);
    } else {
      this.renderTabs();
      this.syncActiveChrome();
    }
    return { closed: true, remaining: this.tabs.size };
  }

  destroyTab(tabId) {
    const tab = this.tabs.get(tabId);
    if (!tab) return;
    this.tabs.delete(tabId);
    settleTabWaiters(tab);
    if (tab.view) {
      try { tab.view.stop?.(); } catch { /* gone */ }
      try { tab.view.remove(); } catch { /* gone */ }
      tab.view = null;
    }
    if (this.activeTabId === tabId) this.activeTabId = null;
  }

  renderTabs() {
    const list = this.dom.tabList;
    if (!list) return;
    list.innerHTML = [...this.tabs.values()].map((tab) => {
      const active = tab.id === this.activeTabId;
      return '<div class="preview-tab' + (active ? ' active' : '') + (tab.loading ? ' loading' : '') + '" data-tab-id="' + escapeHtml(tab.id) + '" role="tab" aria-selected="' + active + '">' +
        '<span class="preview-tab-dot"></span>' +
        '<span class="preview-tab-label" title="' + escapeHtml(tab.url || tabLabel(tab)) + '">' + escapeHtml(tabLabel(tab)) + '</span>' +
        '<button class="preview-tab-close" type="button" data-close-tab="' + escapeHtml(tab.id) + '" title="Close tab">' + icon('close', 10) + '</button>' +
      '</div>';
    }).join('');
  }

  syncActiveChrome() {
    const tab = this.activeTab();
    for (const [id, entry] of this.tabs) {
      entry.view?.classList.toggle('is-hidden', id !== this.activeTabId);
    }
    this.dom.empty?.classList.toggle('is-hidden', !this.visible || Boolean(tab?.view));
    this.dom.panel?.classList.toggle('is-loading', Boolean(tab?.loading));
    if (this.dom.title) this.dom.title.textContent = tab ? tabLabel(tab) : 'Live preview';
    const input = this.dom.input;
    if (input && document.activeElement !== input) input.value = tab?.url || '';
    const status = this.dom.status;
    if (status) {
      const text = tab?.error || (tab?.loading ? 'Loading ' + (tab.url || '') + '…' : '');
      const kind = tab?.error ? 'error' : '';
      status.textContent = text;
      status.dataset.kind = kind;
      status.classList.toggle('is-hidden', !text);
    }
    let back = false;
    let forward = false;
    try { back = Boolean(tab?.view?.canGoBack()); forward = Boolean(tab?.view?.canGoForward()); } catch { /* gone */ }
    if (this.dom.back) this.dom.back.disabled = !back;
    if (this.dom.forward) this.dom.forward.disabled = !forward;
  }

  close() {
    for (const id of [...this.tabs.keys()]) this.destroyTab(id);
    this.activeTabId = null;
    this.visible = false;
    this.dom.panel?.classList.add('is-hidden');
    document.body.classList.remove('preview-open');
    this.renderTabs();
    this.syncActiveChrome();
    this.onVisibleChange(false);
  }

  destroy() {
    this.close();
  }

  resolveTab(tabId) {
    const tab = tabId ? this.tabs.get(String(tabId)) : this.activeTab();
    if (!tab) throw new Error(tabId ? 'Browser tab not found: ' + tabId : 'No browser tab is currently open.');
    if (!tab.view) throw new Error('Tab ' + tab.id + ' has no page loaded yet. Call preview_open or preview_navigate with a URL first.');
    return tab;
  }

  listState() {
    return {
      panelVisible: this.visible,
      activeTabId: this.activeTabId,
      tabs: [...this.tabs.values()].map((tab) => ({
        tabId: tab.id,
        url: tab.url || '',
        title: tab.title || tabLabel(tab),
        loading: tab.loading,
        error: tab.error || null,
        owner: tab.owner,
        active: tab.id === this.activeTabId
      }))
    };
  }

  async snapshotTab({ tabId } = {}) {
    const tab = this.resolveTab(tabId);
    const script = `(() => {
      const selectors = 'a[href],button,input,textarea,select,[role="button"],[role="link"],summary,[onclick]';
      const nodes = [...document.querySelectorAll(selectors)].slice(0, 120);
      let idx = 0;
      const elements = [];
      for (const el of nodes) {
        const rect = el.getBoundingClientRect();
        if (rect.width === 0 && rect.height === 0) continue;
        const ref = 'e' + (++idx);
        el.setAttribute('data-lc-ref', ref);
        elements.push({
          ref,
          tag: el.tagName.toLowerCase(),
          role: el.getAttribute('role') || undefined,
          type: el.getAttribute('type') || undefined,
          name: el.getAttribute('name') || undefined,
          label: (el.getAttribute('aria-label') || el.innerText || el.getAttribute('placeholder') || el.value || '').replace(/\\s+/g, ' ').trim().slice(0, 100),
          href: el.getAttribute('href') || undefined,
          value: typeof el.value === 'string' && el.value ? el.value.slice(0, 100) : undefined
        });
      }
      const textPreview = (document.body?.innerText || '').replace(/\\n{3,}/g, '\\n\\n').trim().slice(0, 8000);
      return { url: location.href, title: document.title || '', elements, textPreview };
    })()`;
    const snap = await tab.view.executeJavaScript(script, true);
    return { tabId: tab.id, ...snap };
  }

  async actInTab(params = {}) {
    const tab = this.resolveTab(params.tabId);
    const payload = JSON.stringify({
      action: String(params.action || ''),
      ref: params.ref ? String(params.ref) : '',
      selector: params.selector ? String(params.selector) : '',
      text: params.text !== undefined ? String(params.text) : '',
      clear: Boolean(params.clear),
      value: params.value !== undefined ? String(params.value) : '',
      key: params.key ? String(params.key) : 'Enter',
      deltaX: Number(params.deltaX) || 0,
      deltaY: Number(params.deltaY) || 320
    });
    const script = `((p) => {
      const findTarget = () => {
        if (p.ref) {
          const clean = p.ref.replace(/^aria-ref=/, '');
          const byRef = document.querySelector('[data-lc-ref="' + CSS.escape(clean) + '"]');
          if (byRef) return byRef;
        }
        if (p.selector) return document.querySelector(p.selector);
        return null;
      };
      if (p.action === 'scroll') {
        const box = findTarget();
        if (box) box.scrollBy(p.deltaX, p.deltaY);
        else window.scrollBy(p.deltaX, p.deltaY);
        return { ok: true, action: 'scroll' };
      }
      if (p.action === 'press') {
        const el = findTarget() || document.activeElement || document.body;
        el.focus?.();
        el.dispatchEvent(new KeyboardEvent('keydown', { key: p.key, bubbles: true, cancelable: true }));
        el.dispatchEvent(new KeyboardEvent('keyup', { key: p.key, bubbles: true }));
        if (p.key === 'Enter' && el.form && el.tagName === 'INPUT') el.form.requestSubmit?.();
        return { ok: true, action: 'press', key: p.key };
      }
      const el = findTarget();
      if (!el) throw new Error('Target element not found (' + (p.ref || p.selector || 'missing ref/selector') + '). Run preview_snapshot first.');
      el.scrollIntoView({ block: 'center' });
      if (p.action === 'hover') {
        el.dispatchEvent(new MouseEvent('mouseover', { bubbles: true }));
        el.dispatchEvent(new MouseEvent('mouseenter', { bubbles: true }));
        return { ok: true, action: 'hover', tag: el.tagName.toLowerCase() };
      }
      if (p.action === 'click') {
        el.focus?.();
        el.click();
        return { ok: true, action: 'click', tag: el.tagName.toLowerCase(), label: (el.innerText || el.value || '').trim().slice(0, 80) };
      }
      if (p.action === 'type') {
        el.focus?.();
        const proto = el.tagName === 'TEXTAREA' ? HTMLTextAreaElement.prototype : HTMLInputElement.prototype;
        const desc = Object.getOwnPropertyDescriptor(proto, 'value');
        const nextVal = p.clear ? p.text : ((el.value || '') + p.text);
        if (desc?.set) desc.set.call(el, nextVal);
        else el.value = nextVal;
        el.dispatchEvent(new Event('input', { bubbles: true }));
        el.dispatchEvent(new Event('change', { bubbles: true }));
        return { ok: true, action: 'type', length: nextVal.length };
      }
      if (p.action === 'select') {
        el.focus?.();
        const opt = [...(el.options || [])].find((o) => o.value === p.value || o.text.trim() === p.value);
        if (!opt) throw new Error('Option not found: ' + p.value);
        el.value = opt.value;
        el.dispatchEvent(new Event('change', { bubbles: true }));
        return { ok: true, action: 'select', value: opt.value };
      }
      throw new Error('Unsupported action: ' + p.action);
    })(${payload})`;
    const result = await tab.view.executeJavaScript(script, true);
    return { tabId: tab.id, url: tab.url, title: tab.title || tabLabel(tab), ...result };
  }

  async evaluateInTab(params = {}) {
    const tab = this.resolveTab(params.tabId);
    const expr = String(params.expression || '').trim();
    if (!expr) throw new Error('An expression is required.');
    const value = await tab.view.executeJavaScript(expr, true);
    return { tabId: tab.id, value };
  }

  async handleRpc({ op, params = {} } = {}) {
    if (op === 'preview_open') {
      const reuse = params.reuseExistingTab && this.activeTabId ? this.activeTabId : (params.tabId || null);
      const tab = this.createTab({
        url: params.url ? String(params.url) : '',
        open: params.open !== false,
        owner: 'agent',
        tabId: reuse,
        activate: params.open !== false
      });
      if (tab.url && tab.loading) await waitForLoadSettle(tab);
      return { tabId: tab.id, url: tab.url, title: tab.title || tabLabel(tab), loading: tab.loading, error: tab.error || null };
    }
    if (op === 'preview_list') return this.listState();
    if (op === 'preview_navigate') {
      const url = normalizePreviewUrl(params.url);
      if (!url) throw new Error('A valid http:// or https:// URL is required.');
      const tab = params.tabId ? this.tabs.get(String(params.tabId)) : (this.activeTab() || this.createTab({ url, open: true, owner: 'agent', activate: true }));
      if (!tab) throw new Error('Browser tab not found: ' + params.tabId);
      this.show();
      this.loadTab(tab, url);
      if (tab.loading) await waitForLoadSettle(tab);
      return { tabId: tab.id, url: tab.url, title: tab.title || tabLabel(tab), loading: tab.loading, error: tab.error || null };
    }
    if (op === 'preview_snapshot') return this.snapshotTab(params);
    if (op === 'preview_act') return this.actInTab(params);
    if (op === 'preview_evaluate') return this.evaluateInTab(params);
    if (op === 'preview_close') return this.closeTab(params.tabId || 'all');
    throw new Error('Unknown preview operation: ' + op);
  }
}
