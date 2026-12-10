import test from 'node:test';
import assert from 'node:assert/strict';

// Minimal DOM shim sufficient to exercise thread.js incremental stream updates.
function installDomShim() {
  class ClassList {
    constructor(el) { this.el = el; this.set = new Set(); }
    syncFromString(str) { this.set = new Set(String(str || '').split(/\s+/).filter(Boolean)); }
    add(...names) { for (const n of names) if (n) this.set.add(n); this.el._className = [...this.set].join(' '); }
    remove(...names) { for (const n of names) this.set.delete(n); this.el._className = [...this.set].join(' '); }
    toggle(name, force) {
      const has = this.set.has(name);
      const next = force === undefined ? !has : Boolean(force);
      if (next) this.set.add(name); else this.set.delete(name);
      this.el._className = [...this.set].join(' ');
      return next;
    }
    contains(name) { return this.set.has(name); }
  }

  class MiniElement {
    constructor(tagName) {
      this.tagName = String(tagName || 'div').toUpperCase();
      this.children = [];
      this.parentNode = null;
      this.dataset = {};
      this.style = { setProperty() {} };
      this.attributes = new Map();
      this.listeners = new Map();
      this._className = '';
      this.classList = new ClassList(this);
      this._textContent = '';
      this._innerHTML = '';
    }
    get className() { return this._className; }
    set className(val) { this._className = String(val || ''); this.classList.syncFromString(this._className); }
    get firstChild() { return this.children[0] || null; }
    get lastElementChild() { return this.children[this.children.length - 1] || null; }
    get textContent() {
      if (this.children.length) return this.children.map((c) => c.textContent).join('');
      return this._textContent;
    }
    set textContent(val) {
      this.children = [];
      this._textContent = String(val ?? '');
      this._innerHTML = this._textContent;
    }
    get innerHTML() { return this._innerHTML || this.children.map((c) => c.outerHTML).join(''); }
    set innerHTML(html) {
      this._innerHTML = String(html || '');
      this._textContent = '';
      this.children = [];
      if (!this._innerHTML) return;
      parseHtmlInto(this._innerHTML, this);
    }
    get outerHTML() {
      const tag = this.tagName.toLowerCase();
      return '<' + tag + '>' + this.innerHTML + '</' + tag + '>';
    }
    setAttribute(k, v) {
      this.attributes.set(k, String(v));
      if (k.startsWith('data-')) {
        const key = k.slice(5).replace(/-([a-z])/g, (_, c) => c.toUpperCase());
        this.dataset[key] = String(v);
      }
      if (k === 'class') this.className = v;
    }
    getAttribute(k) { return this.attributes.get(k) ?? null; }
    addEventListener(type, fn) { this.listeners.set(type, fn); }
    appendChild(child) { return this.insertBefore(child, null); }
    insertBefore(child, ref) {
      if (child.tagName === '#FRAGMENT') {
        for (const nested of [...child.children]) this.insertBefore(nested, ref);
        return child;
      }
      if (child.parentNode) child.remove();
      child.parentNode = this;
      const idx = ref ? this.children.indexOf(ref) : -1;
      if (idx === -1) this.children.push(child);
      else this.children.splice(idx, 0, child);
      return child;
    }
    remove() {
      if (!this.parentNode) return;
      const idx = this.parentNode.children.indexOf(this);
      if (idx !== -1) this.parentNode.children.splice(idx, 1);
      this.parentNode = null;
    }
    replaceChildren(...nodes) {
      for (const old of [...this.children]) old.parentNode = null;
      this.children = [];
      for (const n of nodes) this.appendChild(n);
    }
    insertAdjacentHTML(pos, html) {
      const box = new MiniElement('div');
      box.innerHTML = html;
      const first = this.children[0] || null;
      for (const child of [...box.children]) {
        if (pos === 'afterbegin') this.insertBefore(child, first);
        else this.appendChild(child);
      }
    }
    matches(sel) {
      for (const part of sel.split(',')) {
        const s = part.trim();
        if (!s) continue;
        if (s.startsWith('[data-')) {
          const inner = s.slice(1, -1);
          const [attr, val] = inner.split('=');
          const key = attr.slice(5).replace(/-([a-z])/g, (_, c) => c.toUpperCase());
          if (val !== undefined) {
            const cleaned = val.replace(/^["']|["']$/g, '');
            if (this.dataset[key] === cleaned) return true;
          } else if (key in this.dataset) {
            return true;
          }
          continue;
        }
        const classes = [...s.matchAll(/\.([\w-]+)/g)].map((m) => m[1]);
        const tag = s.match(/^[a-zA-Z]+/)?.[0]?.toUpperCase();
        if (tag && this.tagName !== tag) continue;
        if (classes.length && classes.every((c) => this.classList.contains(c))) return true;
        if (tag && !classes.length) return true;
      }
      return false;
    }
    querySelectorAll(sel) {
      const hits = [];
      const walk = (node) => {
        for (const child of node.children) {
          if (child.matches(sel)) hits.push(child);
          walk(child);
        }
      };
      walk(this);
      return hits;
    }
    querySelector(sel) { return this.querySelectorAll(sel)[0] || null; }
  }

  function parseHtmlInto(html, root) {
    const stack = [root];
    const tokenRe = /<(\/?)([a-zA-Z][\w-]*)([^>]*)>|([^<]+)/g;
    let match;
    while ((match = tokenRe.exec(html))) {
      const top = stack[stack.length - 1];
      if (match[4] !== undefined) {
        if (!top.children.length) top._textContent += match[4];
        continue;
      }
      const closing = match[1] === '/';
      const tag = match[2].toLowerCase();
      if (closing) {
        if (stack.length > 1) stack.pop();
        continue;
      }
      const el = new MiniElement(tag);
      const attrs = match[3] || '';
      for (const attr of attrs.matchAll(/([\w-]+)(?:="([^"]*)")?/g)) {
        el.setAttribute(attr[1], attr[2] ?? '');
      }
      top.appendChild(el);
      if (!['i', 'img', 'hr', 'br', 'input'].includes(tag) && !attrs.endsWith('/')) {
        stack.push(el);
      }
    }
  }

  globalThis.document = {
    createElement: (tag) => new MiniElement(tag),
    createDocumentFragment: () => new MiniElement('#fragment')
  };
}

installDomShim();
const { renderAssistantStream, renderMessage, updateAssistantStream } = await import('../../src/renderer/thread.js');

test('updateAssistantStream keeps existing tool step DOM nodes, spinners, and terminal lines in place across deltas', () => {
  const article = renderAssistantStream({ id: 'msg-1', role: 'assistant', streaming: true });
  const tool1 = { id: 't1', name: 'shell', args: { command: 'npm test' }, status: 'running', output: 'line 1\n' };
  const parts = [{ type: 'tool', id: 't1' }];
  const tools = [tool1];

  updateAssistantStream(article, parts, tools);
  const step1 = article.querySelector('[data-step-key="tool:t1"]');
  const spin1 = step1.querySelector('.thinking-spin');
  const firstOutLine = step1.querySelector('.tt-term-out').children[0];
  assert.ok(step1, 'tool step 1 mounted');
  assert.ok(spin1, 'running spinner mounted');
  assert.equal(firstOutLine.textContent, 'line 1');

  // Stream incremental shell output and add a second tool call + assistant text.
  tool1.output = 'line 1\n✓ 2 tests passed';
  const tool2 = { id: 't2', name: 'read', args: { path: 'src/app.js' }, status: 'running', output: '' };
  tools.push(tool2);
  parts.push({ type: 'tool', id: 't2' }, { type: 'text', text: 'Checking **code**' });

  updateAssistantStream(article, parts, tools);
  assert.equal(article.querySelector('[data-step-key="tool:t1"]'), step1, 'step 1 node must not be replaced');
  assert.equal(step1.querySelector('.thinking-spin'), spin1, 'running spinner must not restart');
  assert.equal(step1.querySelector('.tt-term-out').children[0], firstOutLine, 'existing terminal lines must not be recreated');
  assert.equal(step1.querySelector('.tt-term-out').children[1].classList.contains('g'), true);
  assert.ok(article.querySelector('[data-step-key="tool:t2"]'), 'tool step 2 added');

  // Complete tool 1 without touching tool 2's active spinner.
  const spin2 = article.querySelector('[data-step-key="tool:t2"]').querySelector('.thinking-spin');
  tool1.status = 'done';
  tool1.exitCode = 0;
  updateAssistantStream(article, parts, tools);

  assert.equal(article.querySelector('[data-step-key="tool:t1"]'), step1);
  assert.equal(step1.classList.contains('done'), true);
  assert.equal(step1.querySelector('.tt-exit')?.textContent, 'exit 0');
  assert.equal(article.querySelector('[data-step-key="tool:t2"]').querySelector('.thinking-spin'), spin2, 'step 2 spinner untouched');
});

test('updateAssistantStream renders all >8 steps inline with interleaved reasoning, narration, retries, and provider errors', () => {
  const article = renderAssistantStream({ id: 'msg-2', role: 'assistant', streaming: true });
  const tools = [];
  const parts = [];
  for (let i = 1; i <= 10; i++) {
    tools.push({ id: `cmd-${i}`, name: 'bash', args: { command: `echo step-${i}` }, status: i === 10 ? 'running' : 'done', output: i === 10 ? '' : `step-${i}`, exitCode: i === 10 ? undefined : 0 });
  }
  parts.push({ type: 'reasoning', text: 'Inspecting project files' });
  parts.push({ type: 'tool', id: 'cmd-1' });
  parts.push({ type: 'text', text: 'First command succeeded, checking remaining modules.' });
  parts.push({ type: 'retry', attempt: 2, message: 'Rate limited', delayMs: 1500 });
  for (let i = 2; i <= 10; i++) parts.push({ type: 'tool', id: `cmd-${i}` });
  parts.push({ type: 'text', text: 'Final answer summary' });

  updateAssistantStream(article, parts, tools);
  const renderedTools = article.querySelectorAll('.tt');
  assert.equal(renderedTools.length, 10, 'all 10 commands must render with zero hidden steps');
  assert.equal(article.querySelector('.thinking-more'), null, 'no +N earlier steps truncation');
  assert.ok(article.querySelector('.thinking-note'), 'interleaved narration renders between tools');
  assert.ok(article.querySelector('.thinking-retry'), 'retry notice renders inline');
  const activeCmdTxt = article.querySelector('[data-step-key="tool:cmd-10"]')?.querySelector('.tt-cmd-txt');
  const activeSkel = article.querySelector('[data-step-key="tool:cmd-10"]')?.querySelector('.tt-skel');
  assert.ok(activeCmdTxt && activeCmdTxt.textContent.includes('echo step-10'), 'running shell shows command immediately');
  assert.ok(activeSkel, 'running shell shows scan skeleton while waiting for output');

  const errMsg = renderMessage({
    id: 'msg-err',
    role: 'assistant',
    content: '',
    error: 'OpenCode reported: API limit reached',
    parts: [{ type: 'retry', attempt: 1, message: 'Retrying after 429', delayMs: 2000 }]
  });
  assert.ok(errMsg.querySelector('.retry-inline'), 'persisted retry notice renders');
  assert.ok(errMsg.querySelector('.error-card')?.textContent.includes('API limit reached'), 'provider error card renders visibly');

  // Tool steps, reasoning steps, finished tool outputs/diffs, and reasoning blocks
  // start collapsed by default and open only when clicked.
  const reasonBox = article.querySelector('.thinking-reason-box');
  assert.ok(reasonBox && !reasonBox.classList.contains('open'), 'streaming reasoning starts collapsed');
  const firstTool = article.querySelector('.tt');
  assert.ok(firstTool && !firstTool.classList.contains('open'), 'streaming tool step starts collapsed');

  const doneMsg = renderMessage({
    id: 'msg-done',
    role: 'assistant',
    content: 'Finished.',
    parts: [{ type: 'reasoning', text: 'Thought process' }, { type: 'tool', id: 'w1' }, { type: 'text', text: 'Finished.' }],
    toolCalls: [{
      id: 'w1',
      name: 'edit',
      args: { path: 'a.js' },
      status: 'done',
      output: 'Updated',
      diff: { path: 'a.js', before: 'a', after: 'b', created: false }
    }]
  });
  assert.equal(Boolean(doneMsg.querySelector('.reasoning-block')?.open), false, 'finished reasoning starts collapsed');
  assert.equal(Boolean(doneMsg.querySelector('.tool-diff')?.open), false, 'finished diff starts collapsed');
  assert.equal(Boolean(doneMsg.querySelector('.tool-output')?.open), false, 'finished output starts collapsed');
});
