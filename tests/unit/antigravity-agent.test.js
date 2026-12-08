import test from 'node:test';
import assert from 'node:assert/strict';
import { parseAntigravityEvent } from '../../src/main/services/antigravity-agent.js';

// Lines captured from agy 1.5.25 stream-json output.
const INIT = '{"event":"init","conversation_id":"conv-1","init":{"model":"gemini-4-hydrogen-low","cwd":"/tmp","tools":["view_file"],"permission_mode":"request-review"}}';
const TEXT = '{"event":"step_update","step_update":{"conversation_id":"conv-1","step_index":1,"state":"ACTIVE","step_type":"agent_response","text_delta":"Hello"}}';
const TOOL_START = '{"event":"step_update","step_update":{"conversation_id":"conv-1","step_index":2,"state":"ACTIVE","step_type":"tool","tool_name":"read_file","tool_info":{"name":"read_file","parameters":{"Path":"/tmp/note.txt"}}}}';
const TOOL_END = '{"event":"step_update","step_update":{"conversation_id":"conv-1","step_index":2,"state":"DONE","step_type":"tool","tool_name":"read_file","duration_seconds":0.2,"tool_info":{"name":"read_file","parameters":{"Path":"/tmp/note.txt"},"output":"1 lines, 16 bytes"}}}';
const RESULT = '{"event":"result","result":{"conversation_id":"conv-1","status":"SUCCESS","response":"done","num_turns":1,"usage":{"input_tokens":100,"output_tokens":20,"thinking_tokens":5,"cache_read_tokens":40,"total_tokens":120}}}';

test('antigravity init yields the conversation id', () => {
  const events = parseAntigravityEvent(INIT);
  assert.deepEqual(events, [{ type: 'session', sessionId: 'conv-1' }, { type: 'model', model: 'gemini-4-hydrogen-low' }]);
});

test('antigravity streams text deltas', () => {
  assert.deepEqual(parseAntigravityEvent(TEXT), [{ type: 'text', delta: 'Hello' }]);
});

test('antigravity maps a tool step to start then end exactly once', () => {
  const state = { tools: new Map() };
  assert.deepEqual(parseAntigravityEvent(TOOL_START, state), [
    { type: 'tool-start', id: 'agy-2', name: 'read_file', input: { Path: '/tmp/note.txt' } }
  ]);
  // A repeated ACTIVE line does not emit a second start.
  assert.deepEqual(parseAntigravityEvent(TOOL_START, state), []);
  assert.deepEqual(parseAntigravityEvent(TOOL_END, state), [
    { type: 'tool-end', id: 'agy-2', output: '1 lines, 16 bytes', isError: false }
  ]);
  assert.equal(state.tools.size, 0);
});

test('antigravity normalizes result usage', () => {
  const events = parseAntigravityEvent(RESULT);
  assert.equal(events.length, 1);
  assert.equal(events[0].type, 'usage');
  assert.deepEqual(events[0].usage, {
    inputTokens: 100, outputTokens: 20, totalTokens: 120, cacheReadTokens: 40, reasoningTokens: 5
  });
});

test('antigravity ignores malformed lines and reports a failed result', () => {
  assert.deepEqual(parseAntigravityEvent('not json'), []);
  const failed = parseAntigravityEvent('{"event":"result","result":{"status":"ERROR","error":"quota exhausted"}}');
  assert.deepEqual(failed, [{ type: 'error', message: 'quota exhausted' }]);
});
