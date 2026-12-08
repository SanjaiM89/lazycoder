import test from 'node:test';
import assert from 'node:assert/strict';
import { looksLikeTestCommand, normalizePreviewUrl, DEFAULT_PREVIEW_URL } from '../../src/renderer/preview.js';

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
