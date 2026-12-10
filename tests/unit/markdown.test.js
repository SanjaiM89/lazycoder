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

test('renders underscore emphasis without breaking snake_case identifiers', () => {
  const html = renderMarkdown('_italic_ and __bold__ and ___both___ and my_snake_case_var');
  assert.match(html, /<em>italic<\/em>/);
  assert.match(html, /<strong>bold<\/strong>/);
  assert.match(html, /<strong><em>both<\/em><\/strong>/);
  assert.ok(html.includes('my_snake_case_var'));
});

test('renders indented fences, extended info strings, tildes, and streaming fences', () => {
  const indented = renderMarkdown('1. First step\n\n   ```ts title="main.ts"\n   const x = 1;\n   ```\n\n2. Second step');
  assert.match(indented, /<ol><li>First step<pre><div class="code-head"><span>ts<\/span>/);
  assert.match(indented, /<li>Second step<\/li><\/ol>/);

  const nested = renderMarkdown('````markdown\n```js\nhello()\n```\n````');
  assert.match(nested, /<div class="code-head"><span>markdown<\/span>/);
  assert.ok(nested.includes('```js'));

  const tilde = renderMarkdown('~~~tsconfig.json\n{"a": 1}\n~~~');
  assert.match(tilde, /<div class="code-head"><span>tsconfig.json<\/span>/);

  const streaming = renderMarkdown('```python\nprint(1)');
  assert.match(streaming, /<div class="code-head"><span>python<\/span>/);
});

test('renders balanced URLs, autolinks, code links, references, and GitHub alerts', () => {
  const wiki = renderMarkdown('[Wiki](https://en.wikipedia.org/wiki/Foo_(bar))');
  assert.match(wiki, /href="https:\/\/en\.wikipedia\.org\/wiki\/Foo_\(bar\)"/);

  const codeLink = renderMarkdown('[`app.js`](file:///tmp/app.js)');
  assert.match(codeLink, /class="md-file-link" href="file:\/\/\/tmp\/app\.js".*<code>app\.js<\/code>/);

  const auto = renderMarkdown('See https://example.com/a_b_(c).');
  assert.match(auto, /<a href="https:\/\/example\.com\/a_b_\(c\)"[^>]*>https:\/\/example\.com\/a_b_\(c\)<\/a>\./);

  const ref = renderMarkdown('Check [the guide][1].\n\n[1]: https://example.com/guide');
  assert.match(ref, /href="https:\/\/example\.com\/guide"[^>]*>the guide<\/a>/);

  const alert = renderMarkdown('> [!NOTE]\n> Keep **this** safe.');
  assert.match(alert, /md-alert md-alert-note/);
  assert.match(alert, /<strong>this<\/strong>/);
});
