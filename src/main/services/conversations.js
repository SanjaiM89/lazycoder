import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';

const MAX_SESSIONS = 200;
const MAX_MESSAGES = 400;
const MAX_TITLE = 60;

function normalize(session) {
  if (!session || typeof session !== 'object') return session;
  session.messages = Array.isArray(session.messages) ? session.messages : [];
  session.changes = Array.isArray(session.changes) ? session.changes : [];
  session.attachments = Array.isArray(session.attachments) ? session.attachments : [];
  session.pinned = Boolean(session.pinned);
  session.archived = Boolean(session.archived);
  session.mode = session.mode === 'ask' ? 'ask' : 'agent';
  session.model = session.model || '';
  if (session.goal && typeof session.goal === 'object') {
    const phase = ['active', 'paused', 'blocked', 'complete'].includes(session.goal.phase) ? session.goal.phase : 'active';
    session.goal = {
      id: session.goal.id || crypto.randomUUID(),
      objective: String(session.goal.objective || '').slice(0, 4000),
      phase,
      blockedReason: session.goal.blockedReason || null,
      completionSummary: session.goal.completionSummary || '',
      maxRounds: Math.max(1, Math.min(50, Number(session.goal.maxRounds) || 8)),
      roundsStarted: Math.max(0, Number(session.goal.roundsStarted) || 0),
      createdAt: Number(session.goal.createdAt) || Date.now(),
      updatedAt: Number(session.goal.updatedAt) || Date.now()
    };
  } else {
    session.goal = null;
  }
  return session;
}

export class ConversationStore {
  constructor(dir) {
    this.file = path.join(dir, 'conversations.json');
    this.sessions = [];
    this.load();
  }

  load() {
    try {
      const raw = JSON.parse(fs.readFileSync(this.file, 'utf8'));
      if (Array.isArray(raw.sessions)) this.sessions = raw.sessions.map(normalize);
    } catch { this.sessions = []; }
  }

  save() {
    fs.mkdirSync(path.dirname(this.file), { recursive: true });
    const tmp = this.file + '.tmp';
    fs.writeFileSync(tmp, JSON.stringify({ sessions: this.sessions }, null, 2));
    fs.renameSync(tmp, this.file);
  }

  list() {
    return this.sessions
      .filter((s) => !s.archived)
      .map(({ id, title, createdAt, updatedAt, workspace, messages, pinned, mode, model, changes }) => ({
        id, title, createdAt, updatedAt, workspace, messageCount: messages.length,
        pinned: Boolean(pinned), mode, model: model || '', changeCount: changes.length
      }))
      .sort((a, b) => Number(b.pinned) - Number(a.pinned) || b.updatedAt - a.updatedAt);
  }

  listArchived() {
    return this.sessions
      .filter((s) => s.archived)
      .map(({ id, title, createdAt, updatedAt, workspace, messages }) => ({
        id, title, createdAt, updatedAt, workspace, messageCount: messages.length
      }))
      .sort((a, b) => b.updatedAt - a.updatedAt);
  }

  get(id) {
    return this.sessions.find((s) => s.id === id) || null;
  }

  create({ title = 'New task', workspace = null, mode = 'agent', model = '' } = {}) {
    const now = Date.now();
    const session = {
      id: crypto.randomUUID(),
      title: String(title).slice(0, MAX_TITLE) || 'New task',
      workspace,
      mode,
      model,
      createdAt: now,
      updatedAt: now,
      pinned: false,
      archived: false,
      draft: '',
      attachments: [],
      changes: [],
      messages: []
    };
    this.sessions.unshift(session);
    if (this.sessions.length > MAX_SESSIONS) {
      const remove = this.sessions
        .filter((s) => !s.pinned)
        .sort((a, b) => a.updatedAt - b.updatedAt)[0];
      if (remove) this.sessions = this.sessions.filter((s) => s !== remove);
      if (this.sessions.length > MAX_SESSIONS) this.sessions.length = MAX_SESSIONS;
    }
    this.save();
    return session;
  }

  rename(id, title) {
    const session = this.get(id);
    if (!session) throw new Error('Chat not found');
    const clean = String(title).trim().slice(0, MAX_TITLE);
    if (!clean) throw new Error('Title cannot be empty');
    session.title = clean;
    session.updatedAt = Date.now();
    this.save();
    return session;
  }

  update(id, patch = {}) {
    const session = this.get(id);
    if (!session) throw new Error('Chat not found');
    if (patch.title !== undefined) {
      const clean = String(patch.title).trim().slice(0, MAX_TITLE);
      if (!clean) throw new Error('Title cannot be empty');
      session.title = clean;
    }
    if (patch.pinned !== undefined) session.pinned = Boolean(patch.pinned);
    if (patch.archived !== undefined) session.archived = Boolean(patch.archived);
    if (patch.mode !== undefined) session.mode = patch.mode === 'ask' ? 'ask' : 'agent';
    if (patch.model !== undefined) session.model = String(patch.model).slice(0, 120);
    if (patch.draft !== undefined) session.draft = String(patch.draft).slice(0, 20000);
    if (patch.workspace !== undefined) session.workspace = patch.workspace ? String(patch.workspace) : null;
    if (Array.isArray(patch.attachments)) session.attachments = patch.attachments.slice(0, 20);
    session.updatedAt = Date.now();
    this.save();
    return session;
  }

  setGoal(id, { objective, maxRounds = 8 } = {}) {
    const session = this.get(id);
    if (!session) throw new Error('Chat not found');
    const clean = String(objective || '').trim().slice(0, 4000);
    if (!clean) throw new Error('A goal objective is required');
    if (session.goal && session.goal.phase !== 'complete') throw new Error('Clear or complete the current goal first');
    const now = Date.now();
    session.goal = {
      id: crypto.randomUUID(), objective: clean, phase: 'active', blockedReason: null,
      completionSummary: '', maxRounds: Math.max(1, Math.min(50, Number(maxRounds) || 8)),
      roundsStarted: 0, createdAt: now, updatedAt: now
    };
    session.updatedAt = now;
    this.save();
    return session.goal;
  }

  updateGoal(id, patch = {}) {
    const session = this.get(id);
    if (!session || !session.goal) throw new Error('No goal on this task');
    const goal = session.goal;
    if (patch.phase !== undefined) {
      if (!['active', 'paused', 'blocked', 'complete'].includes(patch.phase)) throw new Error('Unknown goal phase');
      goal.phase = patch.phase;
      if (patch.phase !== 'blocked') goal.blockedReason = null;
    }
    if (patch.objective !== undefined) {
      const clean = String(patch.objective).trim().slice(0, 4000);
      if (!clean) throw new Error('A goal objective is required');
      goal.objective = clean;
    }
    if (patch.maxRounds !== undefined) goal.maxRounds = Math.max(1, Math.min(50, Number(patch.maxRounds) || goal.maxRounds));
    if (patch.roundsStarted !== undefined) goal.roundsStarted = Math.max(0, Number(patch.roundsStarted) || 0);
    if (patch.blockedReason !== undefined) goal.blockedReason = patch.blockedReason;
    if (patch.completionSummary !== undefined) goal.completionSummary = String(patch.completionSummary).slice(0, 4000);
    goal.updatedAt = Date.now();
    session.updatedAt = goal.updatedAt;
    this.save();
    return goal;
  }

  clearGoal(id) {
    const session = this.get(id);
    if (!session) throw new Error('Chat not found');
    session.goal = null;
    session.updatedAt = Date.now();
    this.save();
    return session;
  }

  remove(id) {
    const before = this.sessions.length;
    this.sessions = this.sessions.filter((s) => s.id !== id);
    if (this.sessions.length === before) throw new Error('Chat not found');
    this.save();
  }

  clear(id) {
    const session = this.get(id);
    if (!session) throw new Error('Chat not found');
    session.messages = [];
    session.changes = [];
    session.attachments = [];
    session.title = 'New task';
    session.updatedAt = Date.now();
    this.save();
    return session;
  }

  append(id, message) {
    const session = this.get(id);
    if (!session) throw new Error('Chat not found');
    if (session.messages.length >= MAX_MESSAGES) session.messages.splice(0, session.messages.length - MAX_MESSAGES + 1);
    session.messages.push(message);
    session.updatedAt = Date.now();
    if (message.role === 'user' && (session.title === 'New task' || session.title === 'New chat')) {
      session.title = message.content.replace(/\s+/g, ' ').trim().slice(0, MAX_TITLE) || 'New task';
    }
    this.save();
    return session;
  }

  updateMessage(id, messageId, patch) {
    const session = this.get(id);
    if (!session) throw new Error('Chat not found');
    const message = session.messages.find((m) => m.id === messageId);
    if (!message) throw new Error('Message not found');
    if (typeof patch === 'string') message.content = patch;
    else Object.assign(message, patch);
    session.updatedAt = Date.now();
    this.save();
    return message;
  }

  remove(id) {
    const before = this.sessions.length;
    this.sessions = this.sessions.filter((s) => s.id !== id);
    if (this.sessions.length === before) throw new Error('Chat not found');
    this.save();
  }

  clear(id) {
    const session = this.get(id);
    if (!session) throw new Error('Chat not found');
    session.messages = [];
    session.changes = [];
    session.attachments = [];
    session.title = 'New task';
    session.updatedAt = Date.now();
    this.save();
    return session;
  }

  append(id, message) {
    const session = this.get(id);
    if (!session) throw new Error('Chat not found');
    if (session.messages.length >= MAX_MESSAGES) session.messages.splice(0, session.messages.length - MAX_MESSAGES + 1);
    session.messages.push(message);
    session.updatedAt = Date.now();
    if (message.role === 'user' && (session.title === 'New task' || session.title === 'New chat')) {
      session.title = message.content.replace(/\s+/g, ' ').trim().slice(0, MAX_TITLE) || 'New task';
    }
    this.save();
    return session;
  }

  updateMessage(id, messageId, patch) {
    const session = this.get(id);
    if (!session) throw new Error('Chat not found');
    const message = session.messages.find((m) => m.id === messageId);
    if (!message) throw new Error('Message not found');
    if (typeof patch === 'string') message.content = patch;
    else Object.assign(message, patch);
    session.updatedAt = Date.now();
    this.save();
    return message;
  }

  addChange(id, change) {
    const session = this.get(id);
    if (!session) throw new Error('Chat not found');
    session.changes = session.changes.filter((c) => c.path !== change.path);
    session.changes.push({ ...change, id: crypto.randomUUID(), at: Date.now() });
    session.updatedAt = Date.now();
    this.save();
    return session.changes.at(-1);
  }

  updateChange(id, changeId, patch) {
    const session = this.get(id);
    if (!session) throw new Error('Chat not found');
    const change = session.changes.find((c) => c.id === changeId);
    if (!change) throw new Error('Change not found');
    Object.assign(change, patch);
    session.updatedAt = Date.now();
    this.save();
    return change;
  }
}
