import test from 'node:test';
import assert from 'node:assert/strict';
import { BrowserPreview, looksLikeTestCommand, normalizePreviewUrl, DEFAULT_PREVIEW_URL } from '../../src/renderer/preview.js';

test('test commands trigger the live preview and other commands do not', () => {
  for (const command of [
    'npm test',
    'npm run test:e2e',
    'pnpm run test -- --watch=false',
    'bun test',
    'yarn e2e',
    'npx vitest run',
    'npx playwright test tests/e2e',
    'pytest -q',
    'go test ./...',
    'cargo test',
    'make test'
  ]) {
    assert.equal(looksLikeTestCommand(command), true, command);
  }
  for (const command of [
    'npm install',
    'npm run build',
    'git status',
    'echo test',
    'ls tests',
    ''
  ]) {
    assert.equal(looksLikeTestCommand(command), false, command);
  }
});

test('preview addresses default to http and reject other schemes', () => {
  assert.equal(normalizePreviewUrl('localhost:5173'), 'http://localhost:5173/');
  assert.equal(normalizePreviewUrl('http://127.0.0.1:3000/app?x=1'), 'http://127.0.0.1:3000/app?x=1');
  assert.equal(normalizePreviewUrl('https://example.com'), 'https://example.com/');
  assert.equal(normalizePreviewUrl('file:///etc/passwd'), '');
  assert.equal(normalizePreviewUrl('javascript:alert(1)'), '');
  assert.equal(normalizePreviewUrl('   '), '');
  assert.equal(DEFAULT_PREVIEW_URL, 'http://localhost:3000');
});

test('BrowserPreview never auto-opens on test commands and supports multi-tab agent RPC', async () => {
  const prevDoc = globalThis.document;
  const makeNode = () => {
    const cls = new Set(['is-hidden']);
    const children = [];
    return {
      dataset: {},
      style: {},
      children,
      disabled: false,
      value: '',
      textContent: '',
      innerHTML: '',
      className: '',
      isConnected: true,
      attributes: new Map(),
      classList: {
        add: (...c) => c.forEach((x) => cls.add(x)),
        remove: (...c) => c.forEach((x) => cls.delete(x)),
        toggle: (c, f) => (f === undefined ? (cls.has(c) ? cls.delete(c) : cls.add(c)) : (f ? cls.add(c) : cls.delete(c))),
        contains: (c) => cls.has(c)
      },
      addEventListener() {},
      setAttribute(k, v) { this.attributes.set(k, v); },
      getAttribute(k) { return this.attributes.get(k) ?? null; },
      appendChild(el) { children.push(el); el.isConnected = true; },
      remove() { this.isConnected = false; },
      stop() {}
    };
  };
  const body = makeNode();
  const panel = makeNode();
  globalThis.document = {
    body: makeNode(),
    activeElement: null,
    createElement: () => makeNode()
  };
  try {
    const preview = new BrowserPreview({
      dom: {
        panel, body, status: makeNode(), form: makeNode(), input: makeNode(),
        title: makeNode(), tabList: makeNode(), newTab: makeNode(), empty: makeNode(),
        back: makeNode(), forward: makeNode(), reload: makeNode(), external: makeNode(), close: makeNode()
      }
    });
    // Test commands never auto-open localhost:3000 anymore.
    preview.noteToolStart({ id: 't1', args: { command: 'npm test' } });
    assert.equal(preview.visible, false);
    assert.equal(preview.tabs.size, 0);

    // Agent opens multiple tabs without waiting forever in fake DOM (don't await loading event).
    const t1 = preview.createTab({ url: 'https://example.com', open: true, owner: 'agent', activate: true });
    const t2 = preview.createTab({ url: 'http://127.0.0.1:4100/health', open: true, owner: 'agent', activate: false });
    t1.loading = false;
    t2.loading = false;
    assert.equal(preview.visible, true);
    assert.equal(preview.tabs.size, 2);

    const listed = await preview.handleRpc({ op: 'preview_list' });
    assert.equal(listed.tabs.length, 2);
    assert.equal(listed.activeTabId, t1.id);

    await preview.handleRpc({ op: 'preview_close', params: { tabId: 'agent' } });
    assert.equal(preview.tabs.size, 0);
    assert.equal(preview.visible, false);
  } finally {
    globalThis.document = prevDoc;
  }
});
