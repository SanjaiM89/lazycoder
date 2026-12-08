import test from 'node:test';
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { mkdtempSync, rmSync } from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { startToolBridge, mcpToolDefinitions } from '../../src/main/services/mcp-tools.js';
import { AGENT_TOOLS, GOAL_MANAGE_TOOLS, GOAL_TOOL } from '../../src/main/services/chat.js';

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

class McpClient {
  constructor(child) {
    this.child = child;
    this.buffer = '';
    this.messages = [];
    this.nextId = 1;
    child.stdout.setEncoding('utf8');
    child.stdout.on('data', (chunk) => {
      this.buffer += chunk;
      let index;
      while ((index = this.buffer.indexOf('\n')) !== -1) {
        const line = this.buffer.slice(0, index).trim();
        this.buffer = this.buffer.slice(index + 1);
        if (line) this.messages.push(JSON.parse(line));
      }
    });
  }

  write(message) {
    this.child.stdin.write(JSON.stringify(message) + '\n');
  }

  notify(method, params) {
    this.write({ jsonrpc: '2.0', method, params });
  }

  async request(method, params) {
    const id = this.nextId;
    this.nextId += 1;
    this.write({ jsonrpc: '2.0', id, method, params });
    const deadline = Date.now() + 5000;
    while (Date.now() < deadline) {
      const found = this.messages.find((message) => message.id === id);
      if (found) return found;
      await sleep(10);
    }
    throw new Error('MCP server did not answer ' + method);
  }
}

function startClient(server, env) {
  const child = spawn(process.execPath, [server.args[0]], {
    stdio: ['pipe', 'pipe', 'pipe'],
    env: { ...process.env, ...env }
  });
  return { child, client: new McpClient(child) };
}

test('MCP bridge exposes the app tools and runs calls through the executor', async () => {
  const dir = mkdtempSync(path.join(os.tmpdir(), 'lazycoder-mcp-'));
  const calls = [];
  const bridge = await startToolBridge({
    userDataDir: dir,
    tools: mcpToolDefinitions([...AGENT_TOOLS, ...GOAL_MANAGE_TOOLS, GOAL_TOOL]),
    executeTool: async (sessionId, name, args) => {
      calls.push({ sessionId, name, args });
      if (name === 'explode') throw new Error('tool refused');
      return 'ran ' + name + ' in ' + sessionId;
    }
  });
  const entry = bridge.mcpServerFor('session-a', process.execPath);
  const env = Object.fromEntries(entry.env.map((item) => [item.name, item.value]));
  const { child, client } = startClient(entry, env);
  try {
    assert.equal(entry.name, 'lazycoder');
    assert.equal(entry.command, process.execPath);

    const init = await client.request('initialize', { protocolVersion: '2024-11-05', capabilities: {}, clientInfo: { name: 'test' } });
    assert.equal(init.result.protocolVersion, '2024-11-05');
    assert.deepEqual(init.result.capabilities.tools, {});
    client.notify('notifications/initialized', {});

    const list = await client.request('tools/list', {});
    const names = list.result.tools.map((tool) => tool.name);
    assert.ok(names.includes('write_file'), 'write_file is exposed');
    assert.ok(names.includes('goal_complete'), 'goal_complete is exposed');
    assert.ok(list.result.tools.every((tool) => tool.inputSchema && tool.inputSchema.type === 'object'));

    const ok = await client.request('tools/call', { name: 'write_file', arguments: { path: 'a.js', content: 'x' } });
    assert.equal(ok.result.isError, false);
    assert.equal(ok.result.content[0].text, 'ran write_file in session-a');
    assert.deepEqual(calls[0], { sessionId: 'session-a', name: 'write_file', args: { path: 'a.js', content: 'x' } });

    const failed = await client.request('tools/call', { name: 'explode', arguments: {} });
    assert.equal(failed.result.isError, true);
    assert.match(failed.result.content[0].text, /tool refused/);
  } finally {
    try { child.kill('SIGKILL'); } catch { /* gone */ }
    bridge.stop();
    rmSync(dir, { recursive: true, force: true });
  }
});

test('MCP bridge rejects an unknown token', async () => {
  const dir = mkdtempSync(path.join(os.tmpdir(), 'lazycoder-mcp-'));
  const bridge = await startToolBridge({
    userDataDir: dir,
    tools: mcpToolDefinitions([GOAL_TOOL]),
    executeTool: async () => 'never'
  });
  const entry = bridge.mcpServerFor('session-b', process.execPath);
  const env = Object.fromEntries(entry.env.map((item) => [item.name, item.value]));
  env.LAZYCODER_MCP_TOKEN = 'wrong-token';
  const { child, client } = startClient(entry, env);
  try {
    const response = await client.request('tools/call', { name: 'goal_complete', arguments: {} });
    assert.equal(response.result.isError, true);
    assert.match(response.result.content[0].text, /Unknown tool bridge token/);

    const validEntry = bridge.mcpServerFor('session-c', process.execPath);
    const validToken = validEntry.env.find((item) => item.name === 'LAZYCODER_MCP_TOKEN').value;
    bridge.revokeSession('session-c');
    assert.notEqual(bridge.tokenFor('session-c'), validToken);
  } finally {
    try { child.kill('SIGKILL'); } catch { /* gone */ }
    bridge.stop();
    rmSync(dir, { recursive: true, force: true });
  }
});
