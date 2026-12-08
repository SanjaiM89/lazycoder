import test from 'node:test';
import assert from 'node:assert/strict';
import { EventEmitter } from 'node:events';
import { OpenCodeAgent, parseOpenCodeEvent, openCodeErrorMessage } from '../../src/main/services/opencode-agent.js';

// Captured shape from `opencode run --format json`: the provider message is
// nested under error.data.message, not on part.message or event.message.
const NESTED_ERROR = JSON.stringify({
  type: 'error',
  timestamp: 1767036065000,
  sessionID: 'ses_494719016ffe85dkDMj0FPRbHK',
  error: {
    name: 'APIError',
    data: {
      message: 'Free usage limit reached. Connect a provider or subscribe to OpenCode Go to keep going, or switch models.',
      statusCode: 429,
      isRetryable: true
    }
  }
});

test('opencode surfaces the provider message nested under error.data', () => {
  assert.deepEqual(parseOpenCodeEvent(NESTED_ERROR), [
    { type: 'session', sessionId: 'ses_494719016ffe85dkDMj0FPRbHK' },
    { type: 'error', message: 'Free usage limit reached. Connect a provider or subscribe to OpenCode Go to keep going, or switch models.' }
  ]);
});

test('opencode falls back to flat messages, error names and status codes', () => {
  assert.equal(
    openCodeErrorMessage({ type: 'error', error: { type: 'unknown', message: 'Model not found: foo' } }),
    'Model not found: foo'
  );
  assert.equal(
    openCodeErrorMessage({ type: 'error', error: { name: 'APIError', data: { statusCode: 401 } } }),
    'APIError (HTTP 401)'
  );
  assert.equal(openCodeErrorMessage({ type: 'error' }), 'OpenCode reported an error without details');
  assert.equal(openCodeErrorMessage({ type: 'error', error: 'Connect a provider to keep going.' }), 'Connect a provider to keep going.');
  assert.equal(
    openCodeErrorMessage({ type: 'error', part: { state: { error: { message: 'Tool failed: command not found' } } } }),
    'Tool failed: command not found'
  );
});

function fakeChild() {
  const child = new EventEmitter();
  child.stdout = new EventEmitter();
  child.stderr = new EventEmitter();
  child.stdout.setEncoding = () => {};
  child.stderr.setEncoding = () => {};
  child.kill = () => {};
  return child;
}

test('opencode turn ends on exit even when a grandchild keeps stdout open', async () => {
  const child = fakeChild();
  const agent = new OpenCodeAgent({ spawnFn: () => child });
  const events = [];
  const consume = (async () => {
    for await (const event of agent.run({ prompt: 'hi', cwd: '/tmp', model: 'test/model', executable: '/fake/opencode' })) {
      events.push(event);
    }
  })();
  child.stdout.emit('data', JSON.stringify({ type: 'text', part: { id: 't1', text: 'hello' } }) + '\n');
  // The CLI exits, but the pipe stays open (a dev server inherited it), so no
  // 'close' event arrives: the turn must still finish.
  child.emit('exit', 0);
  await consume;
  assert.deepEqual(events, [{ type: 'text', delta: 'hello' }]);
});
