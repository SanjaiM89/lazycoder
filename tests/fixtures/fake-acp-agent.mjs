// Minimal ACP agent used by the unit tests. It speaks newline-delimited
// JSON-RPC on stdio and, on `session/prompt`, asks the client to write a file,
// streams text, reports a tool call and finishes.
import readline from 'node:readline';

const mode = process.env.FAKE_ACP_MODE || 'normal';
const out = (message) => process.stdout.write(JSON.stringify(message) + '\n');
let promptId = null;

const rl = readline.createInterface({ input: process.stdin });
rl.on('line', (line) => {
  let message;
  try { message = JSON.parse(line); } catch { return; }

  if (message.method === 'initialize') {
    const result = { protocolVersion: 1, agentCapabilities: {}, agentInfo: { name: 'Fake ACP', version: '1.0.0' } };
    // agy omits the id on its initialize response.
    out(mode === 'noid' ? { jsonrpc: '2.0', result } : { jsonrpc: '2.0', id: message.id, result });
    return;
  }
  if (message.method === 'session/new') {
    out({
      jsonrpc: '2.0', id: message.id,
      result: { sessionId: 'sess_1', configOptions: [{ id: 'model', type: 'select', currentValue: 'fake/model' }] }
    });
    out({
      jsonrpc: '2.0', method: 'session/update',
      params: { sessionId: 'sess_1', update: { sessionUpdate: 'agent_message_chunk', content: { type: 'text', text: 'Hello ' } } }
    });
    return;
  }
  if (message.method === 'session/set_config_option') {
    out({
      jsonrpc: '2.0', method: 'session/update',
      params: { sessionId: 'sess_1', update: { sessionUpdate: 'agent_message_chunk', content: { type: 'text', text: '[model:' + (message.params?.value ?? '') + ']' } } }
    });
    out({ jsonrpc: '2.0', id: message.id, result: {} });
    return;
  }
  if (message.method === 'session/prompt') {
    if (mode === 'hang') {
      out({
        jsonrpc: '2.0', method: 'session/update',
        params: { sessionId: 'sess_1', update: { sessionUpdate: 'agent_message_chunk', content: { type: 'text', text: 'partial' } } }
      });
      return;
    }
    promptId = message.id;
    out({
      jsonrpc: '2.0', id: 900, method: 'fs/write_text_file',
      params: { sessionId: 'sess_1', path: process.env.FAKE_ACP_FILE, content: 'written by the agent' }
    });
    return;
  }
  if (message.method === 'session/cancel') {
    out({ jsonrpc: '2.0', id: promptId, result: { stopReason: 'cancelled' } });
    return;
  }
  if (message.id === 900) {
    out({
      jsonrpc: '2.0', method: 'session/update',
      params: { sessionId: 'sess_1', update: { sessionUpdate: 'agent_message_chunk', content: { type: 'text', text: 'world' } } }
    });
    out({
      jsonrpc: '2.0', method: 'session/update',
      params: {
        sessionId: 'sess_1',
        update: {
          sessionUpdate: 'tool_call', toolCallId: 't1', title: 'read_file',
          kind: 'read', status: 'in_progress', rawInput: { path: 'a.js' }
        }
      }
    });
    out({
      jsonrpc: '2.0', method: 'session/update',
      params: {
        sessionId: 'sess_1',
        update: { sessionUpdate: 'tool_call_update', toolCallId: 't1', status: 'completed', rawOutput: 'file body' }
      }
    });
    out({ jsonrpc: '2.0', id: promptId, result: { stopReason: 'end_turn' } });
    return;
  }
  if (message.id !== undefined) out({ jsonrpc: '2.0', id: message.id, result: {} });
});
