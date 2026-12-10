import test from 'node:test';
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { AcpAgent, choosePermissionOption, normalizeAcpUpdate } from '../../src/main/services/acp-agent.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const fakeAgent = path.join(here, '..', 'fixtures', 'fake-acp-agent.mjs');

function agentFor(env = {}) {
  return new AcpAgent({
    spawnFn: (command, args, options) => spawn(process.execPath, [fakeAgent, ...args], {
      ...options,
      env: { ...options.env, ...env }
    })
  });
}

async function collect(run) {
  const events = [];
  for await (const event of run) events.push(event);
  return events;
}

test('ACP host streams text, relays file writes and tracks tool calls', async () => {
  const dir = mkdtempSync(path.join(os.tmpdir(), 'lazycoder-acp-'));
  const target = path.join(dir, 'written.txt');
  const written = [];
  try {
    const events = await collect(agentFor({ FAKE_ACP_FILE: target }).run({
      kind: 'opencode',
      prompt: 'make a file',
      cwd: dir,
      executable: 'opencode',
      model: 'fake/model',
      sandboxEnabled: false,
      handlers: {
        writeTextFile: async (params) => { written.push(params); writeFileSync(params.path, params.content); return {}; }
      }
    }));

    assert.equal(readFileSync(target, 'utf8'), 'written by the agent');
    assert.equal(written.length, 1);
    assert.equal(written[0].path, target);

    const session = events.find((event) => event.type === 'session');
    assert.equal(session.sessionId, 'sess_1');
    assert.equal(
      events.filter((event) => event.type === 'text').map((event) => event.delta).join(''),
      'Hello [model:fake/model]world'
    );
    const start = events.find((event) => event.type === 'tool-start');
    assert.equal(start.id, 't1');
    assert.equal(start.name, 'read_file');
    const end = events.find((event) => event.type === 'tool-end');
    assert.equal(end.output, 'file body');
    assert.equal(end.isError, false);
    assert.equal(events.at(-1).type, 'result');
    assert.equal(events.at(-1).stopReason, 'end_turn');
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

test('ACP host tolerates an initialize response without an id (agy)', async () => {
  const dir = mkdtempSync(path.join(os.tmpdir(), 'lazycoder-acp-'));
  try {
    const events = await collect(agentFor({ FAKE_ACP_MODE: 'noid', FAKE_ACP_FILE: path.join(dir, 'f.txt') }).run({
      kind: 'antigravity',
      prompt: 'hi',
      cwd: dir,
      executable: 'agy',
      sandboxEnabled: false,
      handlers: { writeTextFile: async () => ({}) }
    }));
    assert.equal(events.find((event) => event.type === 'session').sessionId, 'sess_1');
    assert.equal(events.at(-1).stopReason, 'end_turn');
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

test('ACP host reports a missing CLI as an unavailable engine', async () => {
  await assert.rejects(
    collect(agentFor().run({ kind: 'opencode', prompt: 'hi', cwd: process.cwd(), executable: null })),
    (error) => error.code === 'acp_unavailable'
  );
});

test('ACP host stops a hung turn when aborted', async () => {
  const dir = mkdtempSync(path.join(os.tmpdir(), 'lazycoder-acp-'));
  const controller = new AbortController();
  try {
    const started = Date.now();
    const events = [];
    const run = agentFor({ FAKE_ACP_MODE: 'hang' }).run({
      kind: 'opencode',
      prompt: 'hi',
      cwd: dir,
      executable: 'opencode',
      sandboxEnabled: false,
      signal: controller.signal,
      handlers: {}
    });
    setTimeout(() => controller.abort(), 150);
    await assert.rejects(async () => {
      for await (const event of run) events.push(event);
    }, (error) => error.name === 'AbortError');
    assert.ok(Date.now() - started < 8000);
    assert.ok(events.some((event) => event.type === 'text' && event.delta === 'partial'));
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

test('choosePermissionOption follows the access permission gates', () => {
  const options = [
    { optionId: 'reject', kind: 'reject_once' },
    { optionId: 'once', kind: 'allow_once' },
    { optionId: 'always', kind: 'allow_always' }
  ];
  assert.deepEqual(
    choosePermissionOption({ read: true, write: true, commands: true }, { kind: 'read' }, options),
    { outcome: 'selected', optionId: 'once' }
  );
  assert.deepEqual(
    choosePermissionOption({ read: true, write: false, commands: true }, { kind: 'edit' }, options),
    { outcome: 'selected', optionId: 'reject' }
  );
  assert.deepEqual(
    choosePermissionOption({ read: true, write: true, commands: false }, { kind: 'execute' }, options),
    { outcome: 'selected', optionId: 'reject' }
  );
  assert.deepEqual(
    choosePermissionOption({ read: false }, { kind: 'read' }, []),
    { outcome: 'cancelled' }
  );
});

test('normalizeAcpUpdate pairs tool calls with their updates', () => {
  const state = { tools: new Map() };
  const started = normalizeAcpUpdate({ sessionUpdate: 'tool_call', toolCallId: 'x', title: 'Write', kind: 'edit', rawInput: { path: 'a' } }, state);
  assert.equal(started.length, 1);
  assert.deepEqual(started[0], { type: 'tool-start', id: 'x', name: 'Write', input: { path: 'a' } });
  const finished = normalizeAcpUpdate({ sessionUpdate: 'tool_call_update', toolCallId: 'x', status: 'failed', rawOutput: 'nope' }, state);
  assert.deepEqual(finished, [{ type: 'tool-end', id: 'x', output: 'nope', isError: true }]);
  assert.equal(state.tools.size, 0);
  assert.deepEqual(normalizeAcpUpdate(null), []);
  assert.deepEqual(normalizeAcpUpdate({ sessionUpdate: 'available_commands_update' }), []);
});

test('normalizeAcpUpdate handles direct completed tools, full messages, and OpenCode envelopes', () => {
  const state = { tools: new Map(), text: new Map() };
  const oneshot = normalizeAcpUpdate({
    sessionUpdate: 'tool_call',
    toolCallId: 'r1',
    title: 'read',
    kind: 'read',
    status: 'completed',
    rawInput: { path: 'src/a.js' },
    rawOutput: '<path>src/a.js</path>\n<type>file</type>\n<content>\nconsole.log(1)\n</content>'
  }, state);
  assert.equal(oneshot.length, 2);
  assert.equal(oneshot[0].type, 'tool-start');
  assert.equal(oneshot[1].type, 'tool-end');
  assert.equal(oneshot[1].output, 'console.log(1)');

  const fullMsg1 = normalizeAcpUpdate({
    sessionUpdate: 'agent_message',
    messageId: 'm1',
    content: [{ type: 'text', text: 'Hello ' }]
  }, state);
  const fullMsg2 = normalizeAcpUpdate({
    sessionUpdate: 'agent_message',
    messageId: 'm1',
    content: [{ type: 'text', text: 'Hello world' }]
  }, state);
  assert.deepEqual(fullMsg1, [{ type: 'text', delta: 'Hello ' }]);
  assert.deepEqual(fullMsg2, [{ type: 'text', delta: 'world' }]);
});

test('ACP host fails fast on an already aborted signal', async () => {
  const controller = new AbortController();
  controller.abort();
  let spawned = false;
  const agent = new AcpAgent({
    spawnFn: () => { spawned = true; throw new Error('should not spawn'); }
  });
  await assert.rejects(
    collect(agent.run({
      kind: 'opencode',
      prompt: 'hi',
      cwd: process.cwd(),
      executable: 'opencode',
      signal: controller.signal
    })),
    (error) => error.name === 'AbortError'
  );
  assert.equal(spawned, false);
});

test('normalizeAcpUpdate preserves canonical tool name across title updates, unwraps metadata output, and emits retries', () => {
  const state = { tools: new Map(), text: new Map() };
  const started = normalizeAcpUpdate({
    sessionUpdate: 'tool_call',
    toolCallId: 'cmd1',
    title: 'bash',
    kind: 'execute',
    rawInput: {}
  }, state);
  assert.deepEqual(started, [{ type: 'tool-start', id: 'cmd1', name: 'bash', input: {} }]);

  const updated = normalizeAcpUpdate({
    sessionUpdate: 'tool_call_update',
    toolCallId: 'cmd1',
    title: 'echo hi_acp',
    status: 'in_progress',
    rawInput: { command: 'echo hi_acp' }
  }, state);
  assert.deepEqual(updated, [{
    type: 'tool-update',
    id: 'cmd1',
    title: 'echo hi_acp',
    input: { command: 'echo hi_acp' }
  }]);
  assert.equal(state.tools.get('cmd1').name, 'bash');

  const ended = normalizeAcpUpdate({
    sessionUpdate: 'tool_call_update',
    toolCallId: 'cmd1',
    title: 'echo hi_acp',
    status: 'completed',
    content: [{ type: 'content', content: { type: 'text', text: 'hi_acp\n' } }],
    rawOutput: { metadata: { status: 0, truncated: false, exit: 0 } }
  }, state);
  assert.equal(ended.length, 1);
  assert.equal(ended[0].type, 'tool-end');
  assert.equal(ended[0].output, 'hi_acp');
  assert.equal(ended[0].exitCode, 0);

  const retried = normalizeAcpUpdate({
    sessionUpdate: 'session_retry',
    attempt: 2,
    reason: 'Temporary 429',
    delayMs: 2500
  }, state);
  assert.deepEqual(retried, [{ type: 'retry', attempt: 2, message: 'Temporary 429', delayMs: 2500 }]);
});
