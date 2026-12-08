import test from 'node:test';
import assert from 'node:assert/strict';
import { renderMarkdown, escapeHtml } from '../../src/renderer/markdown.js';

test('escapes HTML and script injection', () => {
  assert.equal(escapeHtml('<script>alert(1)</script>'), '&lt;script&gt;alert(1)&lt;/script&gt;');
  const html = renderMarkdown('Hello <img src=x onerror=alert(1)>');
  assert.ok(!html.includes('<img'));
  assert.ok(html.includes('&lt;img'));
});

test('renders fenced code with language and copy bar', () => {
  const html = renderMarkdown('Before\n\n```js\nconst a = 1 < 2;\n```\n\nAfter');
  assert.match(html, /code-head/);
  assert.match(html, /<span>js<\/span>/);
  assert.ok(html.includes('const a = 1 &lt; 2;'));
  assert.match(html, /<p>Before<\/p>/);
  assert.match(html, /<p>After<\/p>/);
});

test('renders headings, lists, quotes and inline styles', () => {
  const html = renderMarkdown('# Title\n\n- one\n- two\n\n> quote\n\n**bold** and *italic* and `code`');
  assert.match(html, /<h1>Title<\/h1>/);
  assert.match(html, /<ul>\s*<li>one<\/li>\s*<li>two<\/li>\s*<\/ul>/);
  assert.match(html, /<blockquote><p>quote<\/p><\/blockquote>/);
  assert.match(html, /<strong>bold<\/strong>/);
  assert.match(html, /<em>italic<\/em>/);
  assert.match(html, /<code>code<\/code>/);
});

test('only links http(s) URLs', () => {
  const safe = renderMarkdown('[docs](https://example.com/a)');
  assert.match(safe, /href="https:\/\/example.com\/a"/);
  const unsafe = renderMarkdown('[x](javascript:alert(1))');
  assert.ok(!unsafe.includes('href="javascript'));
});

test('keeps fenced code readable inside the rendered block', () => {
  const html = renderMarkdown('```js\nconst ok = true;\n```');
  assert.match(html, /code-head/);
  assert.ok(html.includes('const ok = true;'));
});

test('renders GFM tables with alignment and inline styles', () => {
  const html = renderMarkdown('| Layer | Files | Role |\n| --- | :---: | ---: |\n| Main | `src/main.js` | orchestration |\n| Renderer | `app.js` | **UI** |');
  assert.match(html, /<div class="md-table-wrap"><table>/);
  assert.match(html, /<th>Layer<\/th><th style="text-align:center">Files<\/th><th style="text-align:right">Role<\/th>/);
  assert.match(html, /<td>Main<\/td><td style="text-align:center"><code>src\/main.js<\/code><\/td><td style="text-align:right">orchestration<\/td>/);
  assert.match(html, /<strong>UI<\/strong>/);
});

test('a pipe inside a code span does not split a table cell', () => {
  const html = renderMarkdown('| a | b |\n| --- | --- |\n| `x | y` | z |');
  assert.match(html, /<td><code>x \| y<\/code><\/td><td>z<\/td>/);
});

test('renders nested lists inside the parent list', () => {
  const html = renderMarkdown('- one\n  - child\n  - second\n- two');
  assert.match(html, /<ul><li>one<ul><li>child<\/li><li>second<\/li><\/ul><\/li><li>two<\/li><\/ul>/);
});

test('protects code spans from inline formatting', () => {
  const html = renderMarkdown('`**not bold**` and **bold**');
  assert.match(html, /<code>\*\*not bold\*\*<\/code>/);
  assert.match(html, /<strong>bold<\/strong>/);
});

test('renders images only from http(s)', () => {
  assert.match(renderMarkdown('![shot](https://example.com/a.png)'), /<img class="md-image" src="https:\/\/example.com\/a.png"/);
  assert.ok(!renderMarkdown('![x](javascript:alert(1))').includes('<img'));
});
