import test from 'node:test';
import assert from 'node:assert/strict';
import {
  AUTO_COMPACT_AT, CONTEXT_WINDOW, estimateContextTokens, shouldAutoCompact, compactionCutIndex, importantFacts
} from '../../src/shared/compaction.js';

const turn = (role, content = '', extra = {}) => ({ id: role + content, role, content, ...extra });

test('context size prefers the provider usage of the latest turn', () => {
  const messages = [
    turn('user', 'older prompt that was long'),
    turn('assistant', '', { usage: { inputTokens: 120000, outputTokens: 800 } }),
    turn('user', 'short follow-up'),
    turn('assistant', '', { usage: { inputTokens: 140000, cacheReadTokens: 4000, outputTokens: 300 } })
  ];
  assert.equal(estimateContextTokens(messages), 144300);
});

test('context size falls back to a character estimate without usage', () => {
  const messages = [turn('user', 'a'.repeat(4000)), turn('assistant', 'b'.repeat(4000))];
  assert.equal(estimateContextTokens(messages), 2000);
});

test('automatic compaction needs a long session over the threshold', () => {
  const big = [];
  for (let i = 0; i < 8; i += 1) big.push(turn(i % 2 ? 'assistant' : 'user', 'text ' + i));
  big[7].usage = { inputTokens: AUTO_COMPACT_AT, outputTokens: 10 };
  assert.equal(AUTO_COMPACT_AT, Math.round(CONTEXT_WINDOW * 0.75));
  assert.equal(shouldAutoCompact(big), true);

  const small = big.map((message) => ({ ...message, usage: { inputTokens: 500, outputTokens: 10 } }));
  assert.equal(shouldAutoCompact(small), false);
  assert.equal(shouldAutoCompact(big.slice(0, 6)), false, 'short sessions are left alone');
  assert.equal(shouldAutoCompact([]), false);
});

test('compaction keeps recent turns and cuts at a user message', () => {
  const messages = [];
  for (let i = 0; i < 4; i += 1) {
    messages.push(turn('user', 'q' + i), turn('assistant', 'a' + i));
  }
  assert.equal(compactionCutIndex(messages), 6);
  assert.equal(messages[compactionCutIndex(messages)].role, 'user');
  assert.equal(compactionCutIndex(messages.slice(0, 4)), 0);
  // Goal-round prompts are skipped when possible, then used as a fallback so a
  // long goal run still compacts instead of growing without bound.
  const allGoal = messages.map((message) => ({ ...message, goalRound: message.role === 'user' }));
  assert.equal(compactionCutIndex(allGoal), 6);
  assert.equal(compactionCutIndex(messages.map((message) => ({ ...message, role: 'assistant' }))), 0, 'no user boundary means nothing safe to cut');
});

test('important facts keep links, credentials and paths verbatim', () => {
  const messages = [
    turn('user', 'Deploy is at https://app.example.com/hook and the token is: sk-live-1234567890.'),
    turn('assistant', 'Use DB_PASSWORD="s3cret value" with /home/sanjaim/Desktop/Learn/app.js when testing.'),
    turn('user', 'The same link https://app.example.com/hook again.')
  ];
  const facts = importantFacts(messages);
  assert.ok(facts.includes('https://app.example.com/hook'));
  assert.equal(facts.filter((fact) => fact === 'https://app.example.com/hook').length, 1, 'deduplicated');
  assert.ok(facts.some((fact) => /DB_PASSWORD=/.test(fact)));
  assert.ok(facts.some((fact) => fact.includes('/home/sanjaim/Desktop/Learn/app.js')));
  assert.ok(facts.includes('sk-live-1234567890'));
  assert.deepEqual(importantFacts([]), []);
});
