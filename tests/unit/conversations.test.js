import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { ConversationStore } from '../../src/main/services/conversations.js';

const dir = () => fs.mkdtempSync(path.join(os.tmpdir(), 'qoder-chats-'));

test('creates and lists sessions newest first', () => {
  const store = new ConversationStore(dir());
  const first = store.create({ title: 'First' });
  const second = store.create({ title: 'Second' });
  const list = store.list();
  assert.equal(list.length, 2);
  assert.equal(list[0].id, second.id);
  assert.equal(list[1].id, first.id);
  assert.equal(list[0].messageCount, 0);
});

test('append auto-titles a new chat and persists', () => {
  const directory = dir();
  const store = new ConversationStore(directory);
  const session = store.create({});
  store.append(session.id, { id: 'm1', role: 'user', content: '  Explain   the parser  ', createdAt: 1 });
  const reloaded = new ConversationStore(directory);
  const loaded = reloaded.get(session.id);
  assert.equal(loaded.title, 'Explain the parser');
  assert.equal(loaded.messages.length, 1);
});

test('truncates long titles to 60 characters', () => {
  const store = new ConversationStore(dir());
  const session = store.create({ title: 'x'.repeat(100) });
  assert.equal(store.get(session.id).title.length, 60);
  assert.throws(() => store.rename(session.id, '   '), /empty/);
});

test('a no-op rewrite keeps the earlier recorded change', () => {
  const store = new ConversationStore(dir());
  const session = store.create({ title: 'Changes' });
  const first = store.addChange(session.id, { path: 'src/a.js', before: '', after: 'export const a = 1;\n', created: true });
  // A repeated tool call writes identical content: before === after.
  const second = store.addChange(session.id, { path: 'src/a.js', before: 'export const a = 1;\n', after: 'export const a = 1;\n' });
  assert.equal(second.id, first.id);
  assert.equal(store.get(session.id).changes.length, 1);
  assert.equal(store.get(session.id).changes[0].before, '');
  // A real edit still replaces the entry.
  const third = store.addChange(session.id, { path: 'src/a.js', before: 'export const a = 1;\n', after: 'export const a = 2;\n' });
  assert.notEqual(third.id, first.id);
  assert.equal(store.get(session.id).changes[0].after, 'export const a = 2;\n');
});

test('caps stored messages without splitting a turn', () => {
  const store = new ConversationStore(dir());
  const session = store.create({ title: 'Long' });
  for (let i = 0; i < 600; i += 1) {
    store.append(session.id, { id: 'u' + i, role: 'user', content: 'msg ' + i, createdAt: i });
    store.append(session.id, { id: 'a' + i, role: 'assistant', content: 'reply ' + i, createdAt: i });
  }
  const messages = store.get(session.id).messages;
  assert.ok(messages.length <= 1001, 'kept ' + messages.length);
  assert.equal(messages[0].trimNote, true);
  assert.equal(messages[1].role, 'user');
  assert.equal(messages.at(-1).content, 'reply 599');
});

test('selects the newest active goal for restart resume', () => {
  const store = new ConversationStore(dir());
  const running = store.create({ title: 'Running' });
  store.append(running.id, { id: 'r1', role: 'user', content: 'work', createdAt: 1 });
  store.setGoal(running.id, { objective: 'Finish the task', maxRounds: 3 });
  const paused = store.create({ title: 'Paused' });
  store.append(paused.id, { id: 'p1', role: 'user', content: 'work', createdAt: 2 });
  store.setGoal(paused.id, { objective: 'Paused task', maxRounds: 3 });
  store.updateGoal(paused.id, { phase: 'paused' });
  const capped = store.create({ title: 'Capped' });
  store.append(capped.id, { id: 'c1', role: 'user', content: 'work', createdAt: 3 });
  store.setGoal(capped.id, { objective: 'Capped task', maxRounds: 1 });
  store.updateGoal(capped.id, { roundsStarted: 1 });
  assert.equal(store.resumeCandidate()?.id, running.id);
  store.clearGoal(running.id);
  assert.equal(store.resumeCandidate(), null);
});

test('updates, renames and removes sessions', () => {
  const store = new ConversationStore(dir());
  const session = store.create({});
  store.append(session.id, { id: 'm1', role: 'assistant', content: 'partial', createdAt: 1 });
  store.updateMessage(session.id, 'm1', 'complete');
  assert.equal(store.get(session.id).messages[0].content, 'complete');
  store.rename(session.id, 'Renamed');
  assert.equal(store.get(session.id).title, 'Renamed');
  store.remove(session.id);
  assert.equal(store.get(session.id), null);
  assert.throws(() => store.remove(session.id), /not found/);
});

test('survives a corrupt store file', () => {
  const directory = dir();
  fs.writeFileSync(path.join(directory, 'conversations.json'), '{bad json');
  const store = new ConversationStore(directory);
  assert.deepEqual(store.list(), []);
});

test('goal lifecycle is persisted and validated', () => {
  const store = new ConversationStore(dir());
  const session = store.create({ title: 'Goal task' });
  const goal = store.setGoal(session.id, { objective: 'Ship the goal feature', maxRounds: 3 });
  assert.equal(goal.phase, 'active');
  assert.equal(goal.maxRounds, 3);
  assert.equal(goal.roundsStarted, 0);
  assert.throws(() => store.setGoal(session.id, { objective: 'another' }), /Clear or complete/);
  const updated = store.updateGoal(session.id, { roundsStarted: 1, phase: 'paused' });
  assert.equal(updated.roundsStarted, 1);
  assert.equal(updated.phase, 'paused');
  const reloaded = new ConversationStore(path.dirname(store.file));
  assert.equal(reloaded.get(session.id).goal.phase, 'paused');
  store.updateGoal(session.id, { phase: 'complete', completionSummary: 'done' });
  assert.equal(store.get(session.id).goal.phase, 'complete');
  store.clearGoal(session.id);
  assert.equal(store.get(session.id).goal, null);
});

test('repairs interrupted streaming messages and running tools on load', () => {
  const directory = dir();
  const store = new ConversationStore(directory);
  const session = store.create({ title: 'Interrupted' });
  store.append(session.id, {
    id: 'a1',
    role: 'assistant',
    content: 'Working...',
    streaming: true,
    toolCalls: [{ id: 't1', name: 'run_command', args: { command: 'sleep 10' }, status: 'running', startedAt: 100 }]
  });
  const reloaded = new ConversationStore(directory);
  const msg = reloaded.get(session.id).messages[0];
  assert.equal(msg.streaming, false);
  assert.equal(msg.canContinue, true);
  assert.match(msg.error, /Interrupted/);
  assert.equal(msg.toolCalls[0].status, 'failed');
  assert.match(msg.toolCalls[0].output, /interrupted/i);
});

test('clear resets messages, goal and bound engine session ids', () => {
  const store = new ConversationStore(dir());
  const session = store.create({ title: 'Used' });
  store.append(session.id, { id: 'u1', role: 'user', content: 'hi', createdAt: 1 });
  store.setGoal(session.id, { objective: 'Do thing', maxRounds: 3 });
  session.claudeSessionId = 'c1';
  session.opencodeAcpSessionId = 'o1';
  session.antigravityAcpSessionId = 'a1';
  store.save();

  const cleared = store.clear(session.id);
  assert.equal(cleared.messages.length, 0);
  assert.equal(cleared.goal, null);
  assert.equal(cleared.claudeSessionId, null);
  assert.equal(cleared.opencodeAcpSessionId, null);
  assert.equal(cleared.antigravityAcpSessionId, null);
});

