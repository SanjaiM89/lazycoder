import test from 'node:test';
import assert from 'node:assert/strict';
import { backgroundEntries, isShellTool } from '../../src/renderer/background.js';

const shellTool = (overrides = {}) => ({ id: 't1', name: 'shell', args: { command: 'npm run dev' }, status: 'done', ...overrides });

test('isShellTool requires a command argument', () => {
  assert.equal(isShellTool(shellTool()), true);
  assert.equal(isShellTool({ name: 'shell', args: {} }), false);
  assert.equal(isShellTool({ name: 'read', args: { path: 'a.js' } }), false);
  assert.equal(isShellTool(null), false);
});

test('entries come from outputs that moved the command to the background', () => {
  const messages = [{
    id: 'm1',
    toolCalls: [
      shellTool({ id: 'a', output: 'Command moved to the background (shell ID: bash_7). Output is being written to /tmp/x.' }),
      shellTool({ id: 'b', args: { command: 'uvicorn main:app --port 8000' }, output: 'Command ran 30 seconds and was moved to the background. Do not start another copy while it is running.' }),
      shellTool({ id: 'c', output: 'done in 2s' }),
      { id: 'd', name: 'read', args: { path: 'a.js' }, status: 'done', output: 'moved to the background' }
    ]
  }];
  const entries = backgroundEntries(messages);
  assert.equal(entries.length, 2);
  assert.deepEqual(entries.map((entry) => entry.command), ['npm run dev', 'uvicorn main:app --port 8000']);
  assert.equal(entries[0].shellId, 'bash_7');
  assert.equal(entries[1].shellId, null);
  assert.equal(entries[0].status, 'background');
  assert.equal(entries[0].toolId, 'a');
});

test('ignores grep/code output mentioning moved to the background mid-line', () => {
  const messages = [{
    id: 'm2',
    toolCalls: [
      shellTool({ id: 'g1', args: { command: 'grep -n background src/renderer/background.js' }, output: '12: const msg = "Command moved to the background";' }),
      shellTool({ id: 'g2', output: 'Command was moved to the background.' })
    ]
  }];
  const entries = backgroundEntries(messages);
  assert.deepEqual(entries.map((e) => e.toolId), ['g2']);
});

test('running shells are only listed once the turn is over', () => {
  const messages = [{ id: 'm1', toolCalls: [shellTool({ id: 'live', status: 'running', output: '' })] }];
  assert.deepEqual(backgroundEntries(messages), []);
  const entries = backgroundEntries(messages, { includeRunning: true });
  assert.equal(entries.length, 1);
  assert.equal(entries[0].status, 'running');
  assert.equal(entries[0].key, 'shell:live');
});
