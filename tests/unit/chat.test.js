import test from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';
import { once } from 'node:events';
import { ChatService, outboundMessages } from '../../src/main/services/chat.js';

async function startServer() {
  const state = { bodies: [] };
  const server = http.createServer(async (req, res) => {
    if (req.url.endsWith('/models')) {
      if (req.headers.authorization === 'Bearer bad') {
        res.writeHead(401, { 'content-type': 'application/json' });
        res.end('{"error":{"message":"bad key"}}');
        return;
      }
      res.writeHead(200, { 'content-type': 'application/json' });
      res.end(JSON.stringify({ data: [{ id: 'mock-model' }, { id: 'other' }] }));
      return;
    }
    let raw = '';
    for await (const chunk of req) raw += chunk;
    const body = JSON.parse(raw);
    state.bodies.push(body);
    if (body.model === 'json-model') {
      res.writeHead(200, { 'content-type': 'application/json' });
      res.end(JSON.stringify({ choices: [{ message: { content: 'plain response' } }] }));
      return;
    }
    res.writeHead(200, { 'content-type': 'text/event-stream', 'cache-control': 'no-cache' });
    res.write('data: {"choices":[{"delta":{"content":"Hello "}}]}\n\n');
    res.write('data: {"choices":[{"delta":{"content":"world"}}]}\n\n');
    res.write('data: [DONE]\n\n');
    res.end();
  });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const port = server.address().port;
  return {
    state,
    settings: { apiKey: 'good', baseUrl: 'http://127.0.0.1:' + port + '/v1', model: 'mock-model', temperature: 0.1 },
    close: () => new Promise((resolve) => server.close(resolve))
  };
}

test('tests an OpenAI-compatible endpoint', async () => {
  const server = await startServer();
  try {
    const chat = new ChatService();
    const ok = await chat.testConnection(server.settings);
    assert.equal(ok.ok, true);
    assert.deepEqual(ok.models, ['mock-model', 'other']);
    const bad = await chat.testConnection({ ...server.settings, apiKey: 'bad' });
    assert.equal(bad.ok, false);
    assert.match(bad.error, /Authentication/);
  } finally {
    await server.close();
  }
});

test('streams deltas and sends system, context and history', async () => {
  const server = await startServer();
  try {
    const chat = new ChatService();
    const deltas = [];
    const full = await chat.send({
      settings: server.settings,
      messages: [{ role: 'user', content: 'hi' }, { role: 'assistant', content: 'hello' }, { role: 'user', content: 'again' }],
      context: 'File: a.js\ncontent here',
      onDelta: (d) => deltas.push(d)
    });
    assert.equal(full, 'Hello world');
    assert.deepEqual(deltas, ['Hello ', 'world']);
    const body = server.state.bodies[0];
    assert.equal(body.stream, true);
    assert.equal(body.messages[0].role, 'system');
    assert.match(body.messages[0].content, /Qoder/);
    assert.match(body.messages[1].content, /File: a\.js/);
    assert.equal(body.messages.at(-1).content, 'again');
  } finally {
    await server.close();
  }
});

test('falls back to a non-streaming JSON response', async () => {
  const server = await startServer();
  try {
    const chat = new ChatService();
    const deltas = [];
    const full = await chat.send({
      settings: { ...server.settings, model: 'json-model' },
      messages: [{ role: 'user', content: 'hi' }],
      onDelta: (d) => deltas.push(d)
    });
    assert.equal(full, 'plain response');
    assert.deepEqual(deltas, ['plain response']);
  } finally {
    await server.close();
  }
});

test('keeps assistant tool calls and tool results in the outbound transcript', () => {
  const { out } = outboundMessages([
    { role: 'user', content: 'make a file' },
    { role: 'assistant', content: null, tool_calls: [{ id: 'call_1', type: 'function', function: { name: 'write_file', arguments: '{"path":"a.js"}' } }] },
    { role: 'tool', tool_call_id: 'call_1', content: '{"ok":true}' },
    { role: 'assistant', content: 'Done.' }
  ], '');
  assert.equal(out.length, 4);
  assert.equal(out[1].role, 'assistant');
  assert.equal(out[1].content, null);
  assert.equal(out[1].tool_calls[0].id, 'call_1');
  assert.deepEqual(out[2], { role: 'tool', tool_call_id: 'call_1', content: '{"ok":true}' });
  assert.deepEqual(out[3], { role: 'assistant', content: 'Done.' });
});

test('trims the transcript by size without splitting a tool exchange', () => {
  const messages = [];
  for (let i = 0; i < 30; i += 1) {
    messages.push({ role: 'user', content: 'turn ' + i });
    messages.push({ role: 'assistant', content: 'calling', tool_calls: [{ id: 'call_' + i, type: 'function', function: { name: 'read_file', arguments: '{}' } }] });
    messages.push({ role: 'tool', tool_call_id: 'call_' + i, content: 'x'.repeat(20000) });
    messages.push({ role: 'assistant', content: 'done ' + i });
  }
  const { out } = outboundMessages(messages, '');
  assert.ok(out.length < messages.length, 'old turns were dropped');
  assert.equal(out[0].role, 'user');
  assert.equal(out.at(-1).content, 'done 29');
  const known = new Set();
  for (const message of out) {
    if (message.role === 'assistant') for (const call of message.tool_calls || []) known.add(call.id);
    if (message.role === 'tool') assert.ok(known.has(message.tool_call_id), 'tool result kept its assistant call');
  }
});

test('stops instead of running tools when the response was truncated', async () => {
  const chat = new ChatService();
  let executed = 0;
  chat.request = async () => ({
    content: 'partial',
    toolCalls: [{ id: 'call_1', type: 'function', function: { name: 'write_file', arguments: '{"path":"a.js","content":"half' } }],
    finishReason: 'length'
  });
  const result = await chat.runAgent({
    settings: { enableTools: true },
    messages: [{ role: 'user', content: 'write it' }],
    signal: new AbortController().signal,
    onDelta: () => {},
    executeTool: async () => { executed += 1; return 'ok'; }
  });
  assert.equal(result.truncated, true);
  assert.equal(result.finishReason, 'length');
  assert.equal(executed, 0);
});

test('reports malformed tool arguments instead of running the tool', async () => {
  const chat = new ChatService();
  let executed = 0;
  let seen = null;
  chat.request = async () => {
    if (!seen) {
      seen = true;
      return { content: '', toolCalls: [{ id: 'call_1', type: 'function', function: { name: 'write_file', arguments: '{oops' } }] };
    }
    return { content: 'retried', toolCalls: [] };
  };
  await chat.runAgent({
    settings: { enableTools: true },
    messages: [{ role: 'user', content: 'write it' }],
    signal: new AbortController().signal,
    onDelta: () => {},
    executeTool: async () => { executed += 1; return 'ok'; }
  });
  assert.equal(executed, 0);
});

test('honours the configured tool-round limit', async () => {
  const chat = new ChatService();
  chat.request = async () => ({ content: '', toolCalls: [{ id: 'call_x', type: 'function', function: { name: 'read_file', arguments: '{"path":"a"}' } }] });
  let executed = 0;
  const result = await chat.runAgent({
    settings: { enableTools: true, maxToolRounds: 2 },
    messages: [{ role: 'user', content: 'loop' }],
    signal: new AbortController().signal,
    onDelta: () => {},
    executeTool: async () => { executed += 1; return 'ok'; }
  });
  assert.equal(executed, 2);
  assert.equal(result.exhausted, true);
});

test('runs a tool round and returns the final assistant text', async () => {
  const chat = new ChatService();
  const seen = [];
  chat.request = async ({ messages }) => {
    seen.push(messages);
    if (seen.length === 1) {
      return { content: '', toolCalls: [{ id: 'call_1', type: 'function', function: { name: 'write_file', arguments: '{"path":"a.js","content":"x"}' } }] };
    }
    return { content: 'Finished.', toolCalls: [] };
  };
  const tools = [];
  const result = await chat.runAgent({
    settings: { enableTools: true },
    messages: [{ role: 'user', content: 'make a file' }],
    signal: new AbortController().signal,
    onDelta: () => {},
    onTool: (event) => tools.push(event),
    executeTool: async (name, args) => ({ name, path: args.path, ok: true })
  });
  assert.equal(result.content, 'Finished.');
  assert.equal(seen.length, 2);
  assert.equal(seen[1][1].role, 'assistant');
  assert.equal(seen[1][1].tool_calls[0].id, 'call_1');
  assert.equal(seen[1][2].role, 'tool');
  assert.match(seen[1][2].content, /a\.js/);
  assert.deepEqual(tools.map((event) => event.phase), ['start', 'end']);
});

test('keeps pasted image attachments when running an agent round', async () => {
  const chat = new ChatService();
  let seen = null;
  chat.request = async ({ messages }) => {
    seen = messages;
    return { content: 'Looks good.', toolCalls: [] };
  };
  const attachment = { name: 'pasted.png', type: 'image/png', size: 12, dataUrl: 'data:image/png;base64,aGVsbG8=' };
  await chat.runAgent({
    settings: { enableTools: true },
    messages: [{ role: 'user', content: 'describe this', attachments: [attachment] }],
    signal: new AbortController().signal,
    onDelta: () => {}
  });
  assert.equal(seen[0].attachments[0].dataUrl, attachment.dataUrl);
  const { out } = outboundMessages(seen, '');
  assert.ok(out[0].content.some((part) => part.type === 'image_url' && part.image_url.url === attachment.dataUrl));
});

test('refuses to send without a key and surfaces HTTP errors', async () => {
  const chat = new ChatService();
  await assert.rejects(
    () => chat.send({ settings: { apiKey: '', baseUrl: 'http://127.0.0.1:1/v1', model: 'x' }, messages: [], onDelta: () => {} }),
    (err) => err.code === 'not_configured'
  );
  await assert.rejects(
    () => chat.send({ settings: { apiKey: 'good', baseUrl: 'http://127.0.0.1:1/v1', model: 'x' }, messages: [], onDelta: () => {} }),
    /Request failed|fetch failed/
  );
});

test('outboundMessages preserves text-only attachments and repairs dangling tool calls', () => {
  const { out } = outboundMessages([
    { role: 'user', content: 'check this', attachments: [{ name: 'notes.txt', type: 'text/plain', text: 'hello notes' }] },
    { role: 'assistant', content: null, tool_calls: [{ id: 'c1', type: 'function', function: { name: 'read_file', arguments: '{}' } }] },
    { role: 'user', content: 'next turn' },
    { role: 'tool', tool_call_id: 'orphan', content: 'stray' }
  ], '');
  assert.equal(out[0].role, 'user');
  assert.match(out[0].content, /Attached file notes\.txt/);
  assert.match(out[0].content, /hello notes/);
  assert.equal(out[1].role, 'assistant');
  assert.deepEqual(out[2], { role: 'tool', tool_call_id: 'c1', content: 'Tool call did not complete.' });
  assert.deepEqual(out[3], { role: 'user', content: 'next turn' });
  assert.equal(out.length, 4);
});

test('marks text-only max-token responses as truncated and preserves reasoning_content across tool calls', async () => {
  const chat = new ChatService();
  chat.request = async () => ({ content: 'cut off', reasoning: '', toolCalls: [], finishReason: 'length' });
  const truncated = await chat.runAgent({
    settings: { enableTools: true },
    messages: [{ role: 'user', content: 'write essay' }],
    signal: new AbortController().signal,
    onDelta: () => {},
    executeTool: async () => 'ok'
  });
  assert.equal(truncated.truncated, true);
  assert.equal(truncated.finishReason, 'length');

  const seen = [];
  chat.request = async ({ messages }) => {
    seen.push(messages);
    if (seen.length === 1) {
      return {
        content: '',
        reasoning: 'step by step',
        toolCalls: [{ id: 'c1', type: 'function', function: { name: 'read_file', arguments: '{"path":"a.js"}' } }],
        finishReason: 'tool_calls'
      };
    }
    return { content: 'Done', reasoning: '', toolCalls: [], finishReason: 'stop' };
  };
  await chat.runAgent({
    settings: { enableTools: true },
    messages: [{ role: 'user', content: 'read a.js' }],
    signal: new AbortController().signal,
    onDelta: () => {},
    executeTool: async () => 'contents'
  });
  assert.equal(seen[1][1].reasoning_content, 'step by step');
});

test('stops doom-looping identical tool calls and supports dynamic goal activation', async () => {
  const chat = new ChatService();
  let calls = 0;
  chat.request = async () => ({
    content: '',
    toolCalls: [{ id: 'c_' + calls, type: 'function', function: { name: 'read_file', arguments: '{"path":"same.js"}' } }]
  });
  const result = await chat.runAgent({
    settings: { enableTools: true, maxToolRounds: 20 },
    messages: [{ role: 'user', content: 'read' }],
    signal: new AbortController().signal,
    onDelta: () => {},
    executeTool: async () => { calls += 1; return 'same'; }
  });
  assert.equal(result.doomLoop, true);
  assert.equal(calls, 2);

  let active = false;
  const toolSets = [];
  let step = 0;
  chat.request = async ({ tools }) => {
    toolSets.push(tools.map((t) => t.function.name));
    step += 1;
    if (step === 1) {
      return { content: '', toolCalls: [{ id: 'g1', type: 'function', function: { name: 'create_goal', arguments: '{"objective":"test"}' } }] };
    }
    return { content: 'done', toolCalls: [] };
  };
  await chat.runAgent({
    settings: { enableTools: true, isGoalActive: () => active },
    messages: [{ role: 'user', content: 'work' }],
    signal: new AbortController().signal,
    onDelta: () => {},
    executeTool: async () => { active = true; return 'ok'; }
  });
  assert.equal(toolSets[0].includes('goal_complete'), false);
  assert.equal(toolSets[1].includes('goal_complete'), true);
});
