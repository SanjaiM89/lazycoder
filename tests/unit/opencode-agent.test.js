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

test('opencode skips ignored/synthetic parts, handles part deltas, and extracts think tags', async () => {
  const state = { text: new Map(), tools: new Map(), partTypes: new Map() };
  assert.deepEqual(
    parseOpenCodeEvent(JSON.stringify({ type: 'text', part: { id: 'sys', type: 'text', synthetic: true, text: 'hidden' } }), state),
    []
  );
  assert.deepEqual(
    parseOpenCodeEvent(JSON.stringify({ type: 'message.part.updated', properties: { sessionID: 's1', part: { id: 'p1', type: 'reasoning', text: 'think1' } } }), state),
    [{ type: 'session', sessionId: 's1' }, { type: 'thinking', delta: 'think1' }]
  );
  assert.deepEqual(
    parseOpenCodeEvent(JSON.stringify({ type: 'message.part.delta', properties: { partID: 'p1', field: 'text', delta: ' more' } }), state),
    [{ type: 'thinking', delta: ' more' }]
  );

  const child = fakeChild();
  const agent = new OpenCodeAgent({ spawnFn: () => child });
  const events = [];
  const consume = (async () => {
    for await (const event of agent.run({ prompt: 'hi', cwd: '/tmp', model: 'test/model', executable: '/fake/opencode' })) {
      events.push(event);
    }
  })();
  child.stdout.emit('data', JSON.stringify({ type: 'text', part: { id: 't1', text: '<thi' } }) + '\n');
  child.stdout.emit('data', JSON.stringify({ type: 'text', part: { id: 't1', text: '<think>plan step</think>\nFinal' } }) + '\n');
  child.emit('exit', 0);
  await consume;
  assert.deepEqual(events, [
    { type: 'thinking', delta: 'plan step' },
    { type: 'text', delta: 'Final' }
  ]);
});

test('opencode strips read XML envelopes and captures diff and exitCode metadata', () => {
  const state = { text: new Map(), tools: new Map(), partTypes: new Map() };
  const ev = parseOpenCodeEvent(JSON.stringify({
    type: 'tool_use',
    part: {
      callID: 'c1',
      tool: 'read',
      state: {
        status: 'completed',
        input: { filePath: '/tmp/a.js' },
        output: '<path>/tmp/a.js</path>\n<type>file</type>\n<content>\n1: const a = 1;\n</content>\n<system-reminder>ignore</system-reminder>'
      }
    }
  }), state);
  const end = ev.find((e) => e.type === 'tool-end');
  assert.equal(end.output, '1: const a = 1;');

  const editEv = parseOpenCodeEvent(JSON.stringify({
    type: 'tool_use',
    part: {
      callID: 'c2',
      tool: 'edit',
      state: {
        status: 'completed',
        input: { filePath: 'src/a.js', oldString: 'old', newString: 'new' },
        output: 'Edit applied'
      }
    }
  }), state);
  const editEnd = editEv.find((e) => e.type === 'tool-end');
  assert.deepEqual(editEnd.diff, { path: 'src/a.js', created: false, before: 'old', after: 'new' });
});

test('opencode parses retry statuses, message.updated errors, live tool-updates, and passes --thinking', async () => {
  const state = { text: new Map(), tools: new Map(), partTypes: new Map() };
  const retryEv = parseOpenCodeEvent(JSON.stringify({
    type: 'session.status',
    properties: { status: { type: 'retry', attempt: 2, message: 'Rate limited', next: Date.now() + 1500 } }
  }), state);
  assert.equal(retryEv[0].type, 'retry');
  assert.equal(retryEv[0].attempt, 2);
  assert.equal(retryEv[0].message, 'Rate limited');
  assert.ok(retryEv[0].delayMs >= 0);

  const msgErr = parseOpenCodeEvent(JSON.stringify({
    type: 'message.updated',
    properties: { info: { error: { name: 'APIError', data: { message: 'Provider overloaded', statusCode: 503 } } } }
  }), state);
  assert.deepEqual(msgErr, [{ type: 'error', message: 'Provider overloaded' }]);

  const startEv = parseOpenCodeEvent(JSON.stringify({
    type: 'tool_use',
    part: { callID: 'sh1', tool: 'bash', state: { status: 'running', input: {}, output: '' } }
  }), state);
  assert.deepEqual(startEv, [{ type: 'tool-start', id: 'sh1', name: 'bash', input: {} }]);

  const updateEv = parseOpenCodeEvent(JSON.stringify({
    type: 'tool_use',
    part: { callID: 'sh1', tool: 'bash', state: { status: 'running', input: { command: 'echo hi' }, output: 'hi\n' } }
  }), state);
  assert.deepEqual(updateEv, [{ type: 'tool-update', id: 'sh1', input: { command: 'echo hi' }, outputDelta: 'hi\n' }]);

  let seenArgs = null;
  const child = fakeChild();
  const agent = new OpenCodeAgent({
    spawnFn: (_cmd, args) => { seenArgs = args; return child; }
  });
  const consume = (async () => {
    for await (const _e of agent.run({ prompt: 'hi', cwd: '/tmp', model: 'test/model', executable: '/fake/opencode' })) {
      // drain
    }
  })();
  child.emit('exit', 0);
  await consume;
  assert.ok(seenArgs.includes('--thinking'));
});
