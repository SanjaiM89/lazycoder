import test from 'node:test';
import assert from 'node:assert/strict';
import { createSSEParser, chunkText } from '../../src/main/services/sse.js';

test('parses events split across chunks', () => {
  const events = [];
  const parser = createSSEParser((e) => events.push(e));
  parser.push('data: {"choices":[{"delta":{"content":"Hel');
  parser.push('lo"}}]}\n\n');
  parser.push('data: [DONE]\n\n');
  assert.equal(events.length, 2);
  assert.equal(events[0].type, 'data');
  assert.equal(chunkText(events[0].data), 'Hello');
  assert.equal(events[1].type, 'done');
});

test('reports malformed JSON blocks', () => {
  const events = [];
  const parser = createSSEParser((e) => events.push(e));
  parser.push('data: {not json}\n\n');
  assert.equal(events[0].type, 'error');
});

test('ignores comments and blank heartbeats', () => {
  const events = [];
  const parser = createSSEParser((e) => events.push(e));
  parser.push(': keep-alive\n\n');
  assert.deepEqual(events, []);
});

test('flush emits a trailing block without a blank line', () => {
  const events = [];
  const parser = createSSEParser((e) => events.push(e));
  parser.push('data: {"choices":[{"delta":{"content":"tail"}}]}');
  parser.flush();
  assert.equal(events.length, 1);
  assert.equal(chunkText(events[0].data), 'tail');
});

test('chunkText reads non-stream message content', () => {
  assert.equal(chunkText({ choices: [{ message: { content: 'done' } }] }), 'done');
  assert.equal(chunkText({}), '');
});
