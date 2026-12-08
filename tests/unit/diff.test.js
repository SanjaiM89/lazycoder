import test from 'node:test';
import assert from 'node:assert/strict';
import { computeDiff } from '../../src/renderer/diff.js';

test('computeDiff identifies additions and deletions for normal files', () => {
  const result = computeDiff('a\nb\nc', 'a\nx\nc\nd');
  assert.equal(result.additions, 2);
  assert.equal(result.deletions, 1);
  assert.equal(result.truncated, false);
});

test('computeDiff falls back cleanly when LCS matrix exceeds cell budget', () => {
  const before = Array.from({ length: 1600 }, (_, i) => 'old-' + i).join('\n');
  const after = Array.from({ length: 1600 }, (_, i) => 'new-' + i).join('\n');
  const result = computeDiff(before, after);
  assert.equal(result.truncated, true);
  assert.equal(result.deletions, 1600);
  assert.equal(result.additions, 1600);
});
