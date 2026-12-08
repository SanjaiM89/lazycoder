import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { WorkspaceService, languageOf } from '../../src/main/services/workspace.js';

function makeTree() {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'qoder-ws-'));
  fs.mkdirSync(path.join(root, 'src'));
  fs.mkdirSync(path.join(root, 'node_modules'));
  fs.mkdirSync(path.join(root, '.git'));
  fs.writeFileSync(path.join(root, 'README.md'), '# Hello\n');
  fs.writeFileSync(path.join(root, 'src', 'math.js'), 'export const add = (a, b) => a + b;\n');
  fs.writeFileSync(path.join(root, 'src', 'data.bin'), Buffer.from([0, 1, 2, 3]));
  fs.writeFileSync(path.join(root, 'node_modules', 'skip.js'), 'ignored');
  fs.writeFileSync(path.join(root, '.git', 'config'), 'ignored');
  return root;
}

test('lists directories first and skips ignored folders', async () => {
  const root = makeTree();
  const ws = new WorkspaceService(root);
  const entries = await ws.list('');
  assert.deepEqual(entries.map((e) => e.name), ['src', 'README.md']);
  const src = await ws.list('src');
  assert.deepEqual(src.map((e) => e.name), ['data.bin', 'math.js']);
});

test('reads text files with language metadata', async () => {
  const ws = new WorkspaceService(makeTree());
  const file = await ws.read('src/math.js');
  assert.equal(file.language, 'javascript');
  assert.match(file.content, /add/);
  assert.equal(file.lines, 2);
  await assert.rejects(() => ws.read('src/data.bin'), /Binary/);
});

test('blocks traversal, outside symlinks and directories as files', async () => {
  const root = makeTree();
  const outside = path.join(path.dirname(root), 'outside-' + Date.now() + '.txt');
  fs.writeFileSync(outside, 'outside');
  fs.symlinkSync(outside, path.join(root, 'leak.txt'));
  const ws = new WorkspaceService(root);
  await assert.rejects(() => ws.read('../' + path.basename(outside)), /escapes/);
  await assert.rejects(() => ws.read('/etc/passwd'), /escapes/);
  await assert.rejects(() => ws.read('leak.txt'), /escapes/);
  await assert.rejects(() => ws.read('src'), /Not a file/);
  fs.unlinkSync(outside);
});

test('searches file names case-insensitively', async () => {
  const ws = new WorkspaceService(makeTree());
  const results = await ws.search('MATH');
  assert.equal(results.length, 1);
  assert.equal(results[0].path, path.join('src', 'math.js'));
  assert.deepEqual(await ws.search(''), []);
});

test('rejects invalid roots and requires an open workspace', async () => {
  const root = makeTree();
  assert.throws(() => new WorkspaceService(path.join(root, 'missing')), /ENOENT|no such/i);
  const ws = new WorkspaceService();
  await assert.rejects(() => ws.list(''), /No workspace/);
  assert.equal(ws.info(), null);
});

test('languageOf covers common extensions', () => {
  assert.equal(languageOf('a.ts'), 'typescript');
  assert.equal(languageOf('a.tsx'), 'tsx');
  assert.equal(languageOf('Dockerfile'), 'dockerfile');
  assert.equal(languageOf('a.unknown'), 'text');
});

test('reports git state asynchronously and tolerates a non-repository', async () => {
  const ws = new WorkspaceService(makeTree());
  const git = await ws.git();
  assert.equal(git.available, false);
  assert.equal(await new WorkspaceService().git(), null);
});

test('snapshot diff detects engine-side writes, creations and deletions', async () => {
  const root = makeTree();
  const ws = new WorkspaceService(root);
  const snapshot = await ws.snapshot();
  assert.ok(snapshot.files.has('src/math.js'));
  assert.ok(!snapshot.files.has('node_modules/skip.js'), 'ignored directories are not snapshot');

  fs.writeFileSync(path.join(root, 'src', 'math.js'), 'export const add = (a, b) => b + a;\n');
  // The rewrite keeps the size: force a later mtime so the fast path cannot
  // mistake it for an untouched file within the same millisecond.
  const later = new Date(Date.now() + 5000);
  fs.utimesSync(path.join(root, 'src', 'math.js'), later, later);
  fs.writeFileSync(path.join(root, 'src', 'new.js'), 'export const fresh = true;\n');
  fs.unlinkSync(path.join(root, 'README.md'));

  const changes = await ws.diffSince(snapshot);
  const byPath = new Map(changes.map((change) => [change.path, change]));
  assert.equal(byPath.get('src/math.js').before, 'export const add = (a, b) => a + b;\n');
  assert.equal(byPath.get('src/math.js').created, false);
  assert.equal(byPath.get('src/new.js').created, true);
  assert.equal(byPath.get('src/new.js').before, '');
  assert.equal(byPath.get('README.md').deleted, true);
  assert.equal(byPath.get('README.md').after, '');
  assert.equal(byPath.get('src/data.bin'), undefined, 'binary files are skipped');

  // Nothing changes between two snapshots taken back to back.
  const quiet = await ws.snapshot();
  assert.deepEqual(await ws.diffSince(quiet), []);
  // A snapshot from another workspace is not comparable.
  assert.deepEqual(await ws.diffSince({ root: '/elsewhere', files: new Map() }), []);
});

test('list omits symlinks pointing outside the workspace and write rejects root target', async () => {
  const root = makeTree();
  const outside = fs.mkdtempSync(path.join(os.tmpdir(), 'qoder-out-'));
  fs.writeFileSync(path.join(outside, 'secret.txt'), 'secret');
  fs.symlinkSync(outside, path.join(root, 'outside-link'));
  const ws = new WorkspaceService(root);
  const entries = await ws.list('');
  assert.ok(!entries.some((e) => e.name === 'outside-link'));
  await assert.rejects(() => ws.write('', 'nope'), /Invalid relative path/);
  await assert.rejects(() => ws.mkdir('.'), /Invalid relative path/);
});
