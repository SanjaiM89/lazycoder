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
