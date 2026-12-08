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

test('caps stored messages at 400', () => {
  const store = new ConversationStore(dir());
  const session = store.create({ title: 'Long' });
  for (let i = 0; i < 405; i += 1) store.append(session.id, { id: 'm' + i, role: 'user', content: 'msg ' + i, createdAt: i });
  const messages = store.get(session.id).messages;
  assert.equal(messages.length, 400);
  assert.equal(messages[0].content, 'msg 5');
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

