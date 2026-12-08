import test from 'node:test';
import assert from 'node:assert/strict';
import { normalizeSdkMessage, permissionDenial, ClaudeAgent } from '../../src/main/services/claude-agent.js';

test('normalizes streaming text, tool lifecycle and result usage', () => {
  const state = { seenTools: new Set() };
  const events = [];
  const messages = [
    { type: 'system', subtype: 'init', session_id: 's1', model: 'claude-sonnet', tools: ['Read'] },
    { type: 'stream_event', event: { type: 'content_block_delta', delta: { type: 'text_delta', text: 'Hello ' } } },
    { type: 'stream_event', event: { type: 'content_block_delta', delta: { type: 'text_delta', text: 'world' } } },
    { type: 'assistant', message: { content: [{ type: 'tool_use', id: 't1', name: 'Read', input: { file_path: 'a.js' } }] } },
    { type: 'assistant', message: { content: [{ type: 'tool_use', id: 't1', name: 'Read', input: { file_path: 'a.js' } }] } },
    { type: 'user', message: { content: [{ type: 'tool_result', tool_use_id: 't1', content: 'file body' }] } },
    { type: 'result', subtype: 'success', session_id: 's1', result: 'done', usage: { input_tokens: 10, output_tokens: 5, cache_read_input_tokens: 3, cache_creation_input_tokens: 2 }, total_cost_usd: 0.01, num_turns: 1 }
  ];
  for (const message of messages) events.push(...normalizeSdkMessage(message, state));
  assert.deepEqual(events.filter((event) => event.type === 'text').map((event) => event.delta), ['Hello ', 'world']);
  assert.equal(events.filter((event) => event.type === 'tool-start').length, 1);
  assert.equal(events.find((event) => event.type === 'tool-end').output, 'file body');
  const result = events.find((event) => event.type === 'result');
  assert.equal(result.usage.inputTokens, 10);
  assert.equal(result.usage.cacheReadTokens, 3);
  assert.equal(result.usage.cacheWriteTokens, 2);
  assert.equal(result.costUsd, 0.01);
});

test('permission mapping follows the access switches', () => {
  const full = { read: true, write: true, commands: true };
  assert.equal(permissionDenial(full, 'Read'), null);
  assert.equal(permissionDenial(full, 'Write'), null);
  assert.equal(permissionDenial(full, 'Bash'), null);
  const readOnly = { read: true, write: false, commands: false };
  assert.equal(permissionDenial(readOnly, 'Read'), null);
  assert.match(permissionDenial(readOnly, 'Write'), /disabled/);
  assert.match(permissionDenial(readOnly, 'Bash'), /disabled/);
});

test('runs through an injected query and forwards settings', async () => {
  const seen = [];
  const queryFn = async function* ({ prompt, options }) {
    seen.push({ prompt, options });
    yield { type: 'stream_event', event: { type: 'content_block_delta', delta: { type: 'text_delta', text: 'hi' } } };
    yield { type: 'result', subtype: 'success', session_id: 's1', result: 'hi', usage: { input_tokens: 1, output_tokens: 1 }, total_cost_usd: 0, num_turns: 1 };
  };
  const agent = new ClaudeAgent({ queryFn });
  const events = [];
  for await (const event of agent.run({
    prompt: 'hello',
    cwd: '/tmp',
    settings: { permissions: { read: true, write: false, commands: false }, claudeModel: 'claude-test', sandbox: false },
    resume: 's0'
  })) events.push(event);
  assert.equal(seen[0].prompt, 'hello');
  assert.equal(seen[0].options.resume, 's0');
  assert.equal(seen[0].options.model, 'claude-test');
  assert.equal(seen[0].options.sandbox, undefined);
  assert.equal((await seen[0].options.canUseTool('Read', {})).behavior, 'allow');
  assert.equal((await seen[0].options.canUseTool('Write', {})).behavior, 'deny');
  assert.deepEqual(events.map((event) => event.type), ['text', 'result']);
});
