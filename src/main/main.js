import { app, BrowserWindow, ipcMain, dialog, shell, Menu, safeStorage, clipboard, nativeTheme, screen } from 'electron';
import path from 'node:path';
import os from 'node:os';
import fs from 'node:fs';
import fsp from 'node:fs/promises';
import { spawn, execFile } from 'node:child_process';
import { promisify } from 'node:util';
import { randomUUID } from 'node:crypto';
import { fileURLToPath } from 'node:url';
import channels from '../shared/channels.cjs';
import { SettingsService } from './services/settings.js';
import { WorkspaceService } from './services/workspace.js';
import { ConversationStore } from './services/conversations.js';
import { ChatService } from './services/chat.js';
import { TerminalManager } from './services/terminal.js';
import { AutomationStore } from './services/automations.js';
import { UsageService } from './services/usage.js';
import { ClaudeAgent } from './services/claude-agent.js';
import { OpenCodeAgent } from './services/opencode-agent.js';
import { AntigravityAgent, resolveAntigravityExecutable } from './services/antigravity-agent.js';
import { sandboxPlan, sandboxCommand, engineWritableRoots } from './services/sandbox.js';
import { mergeUsage } from '../shared/tokens.js';
const { CH } = channels;
const execFileAsync = promisify(execFile);
let detectedModelsCache = null;
const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(__dirname, '../..');

if (process.env.LAZYCODER_USER_DATA) app.setPath('userData', process.env.LAZYCODER_USER_DATA);

// The app was previously branded "Qoder Rebuild". Keep existing settings and
// conversations by copying them into the new per-product data directory once.
function migrateLegacyUserData() {
  if (process.env.LAZYCODER_USER_DATA) return;
  try {
    const target = app.getPath('userData');
    const legacy = path.join(app.getPath('appData'), 'Qoder Rebuild');
    if (target === legacy || !fs.existsSync(legacy)) return;
    if (fs.existsSync(target) && fs.readdirSync(target).length) return;
    fs.mkdirSync(target, { recursive: true });
    for (const name of ['settings.json', 'conversations.json', 'window-state.json']) {
      const from = path.join(legacy, name);
      if (fs.existsSync(from)) fs.copyFileSync(from, path.join(target, name));
    }
  } catch { /* migration is best effort */ }
}

const secret = {
  available: () => { try { return safeStorage.isEncryptionAvailable(); } catch { return false; } },
  encrypt: (value) => safeStorage.encryptString(value).toString('base64'),
  decrypt: (value) => safeStorage.decryptString(Buffer.from(value, 'base64'))
};

let win = null;
let settings;
let workspace;
let store;
let automations;
let usage;
const chat = new ChatService();
const claudeAgent = new ClaudeAgent();
const opencodeAgent = new OpenCodeAgent();
const antigravityAgent = new AntigravityAgent();
const terminal = new TerminalManager();
const inflight = new Map();
const sessionInflight = new Map();
const cliWorkspace = process.argv.find((arg) => arg.startsWith('--workspace='))?.slice('--workspace='.length) || null;

const EDITOR_CANDIDATES = [
  { id: 'code', label: 'VS Code', bin: 'code' },
  { id: 'code-insiders', label: 'VS Code Insiders', bin: 'code-insiders' },
  { id: 'cursor', label: 'Cursor', bin: 'cursor' },
  { id: 'windsurf', label: 'Windsurf', bin: 'windsurf' },
  { id: 'zed', label: 'Zed', bin: 'zed' },
  { id: 'sublime', label: 'Sublime Text', bin: 'subl' },
  { id: 'intellij', label: 'IntelliJ IDEA', bin: 'idea' },
  { id: 'webstorm', label: 'WebStorm', bin: 'webstorm' },
  { id: 'pycharm', label: 'PyCharm', bin: 'pycharm' },
  { id: 'antigravity', label: 'Antigravity', bin: 'antigravity' }
];

function findOnPath(bin) {
  for (const dir of String(process.env.PATH || '').split(path.delimiter)) {
    if (!dir) continue;
    const candidate = path.join(dir, bin);
    try { fs.accessSync(candidate, fs.constants.X_OK); return candidate; } catch { /* keep looking */ }
  }
  return null;
}

function detectEditors() {
  return EDITOR_CANDIDATES
    .map((editor) => ({ ...editor, executable: findOnPath(editor.bin) }))
    .filter((editor) => editor.executable);
}



function userDir() { return app.getPath('userData'); }
function stateFile() { return path.join(userDir(), 'window-state.json'); }

function readWindowState() {
  try { return JSON.parse(fs.readFileSync(stateFile(), 'utf8')); } catch { return { width: 1360, height: 860 }; }
}

function saveWindowState() {
  if (!win || win.isDestroyed()) return;
  const bounds = win.getNormalBounds();
  const zoom = win.webContents.getZoomFactor();
  try { fs.writeFileSync(stateFile(), JSON.stringify({ ...bounds, maximized: win.isMaximized(), zoom })); } catch { /* best effort */ }
}

function send(channel, payload) {
  if (win && !win.isDestroyed()) win.webContents.send(channel, payload);
}

function broadcastSessions() {
  send(CH.EV_SESSION, { sessions: store.list(), archived: store.listArchived() });
}

// The project sandbox for one workspace: bubblewrap with the workspace
// writable and every other known project root masked.
function projectSandbox(root, engine = null) {
  if (!root) return null;
  const otherRoots = store ? store.sessions.map((session) => session.workspace).filter(Boolean) : [];
  return sandboxPlan({ root, otherRoots, writableRoots: engine ? engineWritableRoots(engine) : [] });
}

function setWorkspace(target) {
  const info = workspace.setRoot(target);
  send(CH.EV_WORKSPACE, { ...info, git: null });
  workspace.git().then((git) => send(CH.EV_WORKSPACE, { ...info, git })).catch(() => {});
  return info;
}

function zoomWindow(action) {
  const wc = win?.webContents;
  if (!wc) return 1;
  const current = wc.getZoomFactor();
  const next = action === 'in' ? current + 0.1 : action === 'out' ? current - 0.1 : 1;
  wc.setZoomFactor(Math.max(0.5, Math.min(3, Math.round(next * 100) / 100)));
  return wc.getZoomFactor();
}

async function openWorkspaceDialog() {
  const result = await dialog.showOpenDialog(win, { title: 'Open project folder', properties: ['openDirectory'] });
  if (result.canceled || !result.filePaths.length) return null;
  return setWorkspace(result.filePaths[0]);
}

function buildMenu() {
  const isMac = process.platform === 'darwin';
  const template = [
    ...(isMac ? [{ role: 'appMenu' }] : []),
    {
      label: 'File',
      submenu: [
        { label: 'New Task', accelerator: 'CmdOrCtrl+N', click: () => send(CH.MENU_ACTION, 'new-task') },
        { label: 'Open Project…', accelerator: 'CmdOrCtrl+O', click: () => openWorkspaceDialog().catch((err) => send(CH.MENU_ACTION, 'error:' + err.message)) },
        { label: 'Open File…', accelerator: 'CmdOrCtrl+P', click: () => send(CH.MENU_ACTION, 'quick-open') },
        { type: 'separator' },
        { label: 'Save File', accelerator: 'CmdOrCtrl+S', click: () => send(CH.MENU_ACTION, 'save-file') },
        { label: 'Close Tab', accelerator: 'CmdOrCtrl+W', click: () => send(CH.MENU_ACTION, 'close-tab') },
        { type: 'separator' },
        { label: 'Settings…', accelerator: 'CmdOrCtrl+,', click: () => send(CH.MENU_ACTION, 'settings') },
        { type: 'separator' },
        isMac ? { role: 'close' } : { role: 'quit' }
      ]
    },
    {
      label: 'Edit',
      submenu: [
        { role: 'undo' }, { role: 'redo' }, { type: 'separator' },
        { role: 'cut' }, { role: 'copy' }, { role: 'paste' }, { role: 'selectAll' },
        { type: 'separator' },
        { label: 'Find in Files', accelerator: 'CmdOrCtrl+Shift+F', click: () => send(CH.MENU_ACTION, 'search-files') }
      ]
    },
    {
      label: 'View',
      submenu: [
        { label: 'Command Palette…', accelerator: 'CmdOrCtrl+K', click: () => send(CH.MENU_ACTION, 'palette') },
        { label: 'Toggle Sidebar', accelerator: 'CmdOrCtrl+B', click: () => send(CH.MENU_ACTION, 'toggle-sidebar') },
        { label: 'Toggle Changes', accelerator: 'CmdOrCtrl+Shift+G', click: () => send(CH.MENU_ACTION, 'toggle-changes') },
        { label: 'Toggle Terminal', accelerator: 'CmdOrCtrl+`', click: () => send(CH.MENU_ACTION, 'toggle-terminal') },
        { label: 'Toggle Theme', accelerator: 'CmdOrCtrl+Shift+T', click: () => send(CH.MENU_ACTION, 'toggle-theme') },
        { type: 'separator' },
        { role: 'reload' }, { role: 'toggleDevTools' }, { type: 'separator' },
        { role: 'togglefullscreen' }
      ]
    },
    {
      label: 'Help',
      submenu: [
        { label: 'Original Qoder Documentation', click: () => shell.openExternal('https://docs.qoder.com/') },
        { label: 'About LazyCoder', click: () => dialog.showMessageBox(win, {
          type: 'info', title: 'About LazyCoder', message: 'LazyCoder ' + app.getVersion(),
          detail: 'LazyCoder is an independent reconstruction of the Qoder 0.6.2 desktop workspace. Not affiliated with the original publisher. Your code and conversations stay on this machine unless you connect a model endpoint.'
        }) },
        { label: 'Open Project README', click: () => shell.openPath(path.join(ROOT, 'README.md')) }
      ]
    }
  ];
  Menu.setApplicationMenu(Menu.buildFromTemplate(template));
}

function createWindow() {
  const state = readWindowState();
  const { workAreaSize } = screen.getPrimaryDisplay();
  win = new BrowserWindow({
    width: Math.min(state.width || 1360, workAreaSize.width),
    height: Math.min(state.height || 860, workAreaSize.height),
    x: state.x,
    y: state.y,
    minWidth: 960,
    minHeight: 640,
    show: false,
    frame: false,
    backgroundColor: '#f2f1ec',
    icon: path.join(ROOT, 'assets/icon.png'),
    title: 'LazyCoder',
    webPreferences: {
      preload: path.join(ROOT, 'src/preload/preload.cjs'),
      contextIsolation: true,
      nodeIntegration: false,
      sandbox: false,
      spellcheck: true
    }
  });

  win.loadFile(path.join(ROOT, 'src/renderer/index.html'));
  win.once('ready-to-show', () => {
    if (state.maximized) win.maximize();
    if (state.zoom) win.webContents.setZoomFactor(Math.max(0.5, Math.min(3, Number(state.zoom) || 1)));
    win.show();
  });
  win.on('maximize', () => send(CH.WINDOW_STATE, true));
  win.on('unmaximize', () => send(CH.WINDOW_STATE, false));
  win.on('close', () => { saveWindowState(); abortAll(); terminal.stopAll(); });
  win.on('closed', () => { win = null; });
  win.webContents.setWindowOpenHandler(({ url }) => {
    if (/^https?:/i.test(url)) shell.openExternal(url);
    return { action: 'deny' };
  });
  win.webContents.on('will-navigate', (event, url) => {
    if (!url.startsWith('file:')) { event.preventDefault(); if (/^https?:/i.test(url)) shell.openExternal(url); }
  });

  if (cliWorkspace) {
    win.webContents.once('did-finish-load', () => {
      try { setWorkspace(cliWorkspace); } catch (err) { send(CH.MENU_ACTION, 'error:' + err.message); }
    });
  }
}

function abortAll() {
  for (const requestId of inflight.keys()) chat.abort(requestId);
  inflight.clear();
}

function safeAttachment(attachment) {
  if (!attachment || typeof attachment !== 'object') return null;
  const name = String(attachment.name || 'attachment').slice(0, 200);
  const type = String(attachment.type || 'application/octet-stream').slice(0, 100);
  const dataUrl = typeof attachment.dataUrl === 'string' && attachment.dataUrl.startsWith('data:') ? attachment.dataUrl.slice(0, 8 * 1024 * 1024) : '';
  const text = typeof attachment.text === 'string' ? attachment.text.slice(0, 60000) : '';
  const attachmentPath = typeof attachment.path === 'string' ? attachment.path.slice(0, 1000) : '';
  return { name, type, dataUrl, text, path: attachmentPath };
}

function buildContext(session) {
  if (!workspace.info()) return '';
  const parts = [];
  parts.push('Workspace: ' + workspace.root);
  const paths = [...new Set(session.changes.map((change) => change.path))].slice(0, 20);
  for (const rel of paths) {
    const change = session.changes.find((c) => c.path === rel);
    const after = String(change?.after || '').slice(0, 6000);
    if (after) parts.push('File changed in this task: ' + rel + '\n' + after);
  }
  return parts.join('\n\n').slice(0, 22000);
}

function commandOutput(command) {
  return new Promise((resolve) => {
    const wrapped = sandboxCommand('/bin/bash', ['-lc', command], projectSandbox(workspace.root), {
      enabled: settings.get().sandbox !== false, privateTmp: true
    });
    const child = spawn(wrapped.command, wrapped.args, {
      cwd: workspace.root,
      env: { ...process.env, TERM: 'dumb', CI: '1' },
      stdio: ['ignore', 'pipe', 'pipe']
    });
    let out = '';
    let err = '';
    let killed = false;
    const timer = setTimeout(() => { killed = true; child.kill('SIGKILL'); }, 20000);
    child.stdout.on('data', (chunk) => { if (out.length < 180000) out += chunk.toString('utf8'); });
    child.stderr.on('data', (chunk) => { if (err.length < 180000) err += chunk.toString('utf8'); });
    child.on('error', (error) => { clearTimeout(timer); resolve('Command could not start: ' + error.message); });
    child.on('close', (code, signal) => {
      clearTimeout(timer);
      const body = [out, err].filter(Boolean).join('\n').slice(0, 180000);
      resolve((killed ? 'Command timed out after 20s.\n' : '') + (body || '(no output)') + '\n[exit ' + (code ?? signal) + ']');
    });
  });
}

async function executeTool(session, name, args) {
  if (name === 'goal_complete') {
    if (!session.goal || session.goal.phase !== 'active') return 'No active goal is set on this task.';
    const summary = String(args?.summary || '').slice(0, 2000);
    const goal = store.updateGoal(session.id, { phase: 'complete', completionSummary: summary });
    send(CH.EV_GOAL, { sessionId: session.id, goal });
    broadcastSessions();
    return 'Goal marked complete.' + (summary ? ' Summary: ' + summary : '');
  }
  if (name === 'get_goal') {
    const goal = session.goal;
    if (!goal) return 'No goal is set on this task.';
    return JSON.stringify({ id: goal.id, objective: goal.objective, phase: goal.phase, roundsStarted: goal.roundsStarted, maxRounds: goal.maxRounds, blockedReason: goal.blockedReason || null, completionSummary: goal.completionSummary || '' });
  }
  if (name === 'create_goal') {
    if (session.goal && session.goal.phase !== 'complete') {
      return 'A goal already exists (' + session.goal.phase + '): ' + session.goal.objective + '. Use update_goal to change or complete it.';
    }
    const objective = String(args?.objective || '').trim();
    if (!objective) return 'An objective is required to create a goal.';
    const maxRounds = Math.max(1, Math.min(50, Number(args?.max_rounds) || settings.get().maxGoalRounds || 8));
    let goal = store.setGoal(session.id, { objective, maxRounds });
    if (goal.phase !== 'active') goal = store.updateGoal(session.id, { phase: 'active' });
    send(CH.EV_GOAL, { sessionId: session.id, goal });
    broadcastSessions();
    return 'Goal created and active: ' + goal.objective + ' (max ' + goal.maxRounds + ' rounds).';
  }
  if (name === 'update_goal') {
    if (!session.goal) return 'No goal is set on this task. Use create_goal first.';
    const action = String(args?.action || '');
    const patch = {};
    if (action === 'edit') {
      if (args?.objective !== undefined) patch.objective = args.objective;
      if (args?.max_rounds !== undefined) patch.maxRounds = args.max_rounds;
    } else if (action === 'resume') patch.phase = 'active';
    else if (action === 'pause') patch.phase = 'paused';
    else if (action === 'complete') { patch.phase = 'complete'; patch.completionSummary = String(args?.reason || 'Completed by the agent.').slice(0, 4000); }
    else if (action === 'blocked') { patch.phase = 'blocked'; patch.blockedReason = String(args?.reason || 'Blocked.').slice(0, 4000); }
    else return 'Unknown goal action: ' + action;
    const goal = store.updateGoal(session.id, patch);
    send(CH.EV_GOAL, { sessionId: session.id, goal });
    broadcastSessions();
    return 'Goal ' + action + ': phase ' + goal.phase + ', rounds ' + goal.roundsStarted + '/' + goal.maxRounds + '.';
  }
  const perms = settings.get().permissions;
  if (!workspace.info()) throw new Error('No project is open. Ask the user to open a folder first.');
  if (!perms.read) throw new Error('Workspace read permission is disabled in Access permissions.');
  if (name === 'list_files') {
    const entries = await workspace.list(String(args.path || ''));
    return entries.map((e) => (e.type === 'directory' ? '[dir] ' : '') + e.path + (e.type === 'file' ? ' (' + e.size + ' bytes)' : '')).join('\n') || '(empty directory)';
  }
  if (name === 'read_file') {
    const file = await workspace.read(String(args.path || ''));
    return file.content.slice(0, 30000) + (file.content.length > 30000 ? '\n... (truncated)' : '');
  }
  if (name === 'search_files') {
    const results = await workspace.search(String(args.query || ''));
    return results.map((r) => r.path + (r.line ? ':' + r.line : '') + (r.preview ? ' — ' + r.preview : '')).join('\n') || 'No matches.';
  }
  if (name === 'write_file') {
    if (!perms.write) throw new Error('Write permission is disabled. Enable it in the composer Access menu.');
    const rel = String(args.path || '');
    if (!rel) throw new Error('A file path is required');
    const content = String(args.content ?? '');
    if (Buffer.byteLength(content, 'utf8') > 2 * 1024 * 1024) throw new Error('File exceeds the 2 MB write limit');
    let before = '';
    let created = false;
    try { before = (await workspace.read(rel)).content; } catch { before = ''; created = true; }
    await workspace.write(rel, content);
    const change = store.addChange(session.id, { path: rel, before, after: content, created, source: 'agent' });
    send(CH.EV_WORKSPACE, { ...workspace.info(), changedPath: rel });
    return 'Wrote ' + rel + ' (' + content.length + ' characters). Change recorded as ' + change.id + '.';
  }
  if (name === 'run_command') {
    if (!perms.commands) throw new Error('Command permission is disabled. Enable it in the composer Access menu.');
    return commandOutput(String(args.command || ''));
  }
  throw new Error('Unknown tool: ' + name);
}

function goalRoundPrompt(goal) {
  return 'Continue toward the goal: ' + goal.objective + '\n\n' +
    'Goal round ' + goal.roundsStarted + ' of ' + goal.maxRounds + '. Keep working until the goal is fully achieved. ' +
    'When it is, call the goal_complete tool with a short summary of what was done (if no goal tool exists, end your final message with the line GOAL_COMPLETE). ' +
    'If you are blocked, explain exactly what is missing instead of claiming success.';
}


// A message that asks for an outcome (rather than a question or greeting) gets
// a goal automatically, shown above the composer. It starts paused: the user
// (or the agent through update_goal) resumes it to enable continuation rounds.
function looksLikeTask(text) {
  const value = String(text || '').trim();
  if (value.length < 10 || value.startsWith('/') || value.endsWith('?')) return false;
  if (/^(hi|hello|hey|thanks|thank you|ok|okay|yes|no)\b/i.test(value)) return false;
  if (/^(what|why|how|who|when|where|which|is|are|was|were|can|could|should|would|do|does|did|explain|tell me)\b/i.test(value)) return false;
  return true;
}

function autoGoalObjective(text) {
  const clean = String(text || '').replace(/\s+/g, ' ').trim();
  return clean.length > 240 ? clean.slice(0, 239).trimEnd() + '…' : clean;
}

const flowLog = (label, extra) => { try { fs.appendFileSync('/tmp/opencode/flow.log', label + ' ' + JSON.stringify(extra || {}) + '\n'); } catch {} };

// Append a reasoning delta to the ordered parts list and stream it to the UI.
function pushReasoning({ sender, sessionId, assistantMessage, requestId, delta }) {
  if (!delta) return;
  const parts = assistantMessage.parts;
  const last = parts[parts.length - 1];
  if (last && last.type === 'reasoning') last.text += delta;
  else parts.push({ type: 'reasoning', text: delta });
  sender.send(CH.EV_REASONING, { requestId, sessionId, messageId: assistantMessage.id, delta });
}

// Wall-clock metrics stored on each assistant message: total turn time, time to
// first token, decode time and output speed. The renderer shows them in the
// per-turn usage pill and the composer stats line.
function computeTiming(message, firstTokenAt) {
  const finishedAt = Date.now();
  const outputTokens = Number(message.usage?.outputTokens) || 0;
  const ttftMs = firstTokenAt ? Math.max(0, firstTokenAt - message.createdAt) : null;
  const decodeMs = firstTokenAt ? Math.max(0, finishedAt - firstTokenAt) : null;
  const tokensPerSecond = decodeMs && outputTokens ? Math.round((outputTokens / (decodeMs / 1000)) * 10) / 10 : null;
  return { startedAt: message.createdAt, finishedAt, durationMs: finishedAt - message.createdAt, ttftMs, decodeMs, tokensPerSecond };
}

async function runChat({ sender, payload, existingUserId = null }) {
  flowLog('enter', { sessionId: payload?.sessionId, hasContent: Boolean(payload?.content) });
  const { sessionId, requestId = randomUUID() } = payload || {};
  const text = String(payload?.content || '').trim();
  if (!text) throw new Error('Message cannot be empty');
  if (text.length > 20000) throw new Error('Message is too long (limit 20,000 characters)');
  const session = store.get(sessionId);
  if (!session) throw new Error('Task not found');

  // A chat belongs to the project it was created in. Run its tools there even
  // when another project is open in the window, and never resume an engine
  // session (OpenCode, Antigravity, Claude) that was created in a different
  // project - engine sessions are bound to their original directory.
  const targetRoot = session.workspace || workspace.root || null;
  if (targetRoot && workspace.root !== targetRoot) {
    try { setWorkspace(targetRoot); }
    catch { throw new Error('The project for this chat is no longer available: ' + targetRoot); }
  }
  const runRoot = workspace.root || null;
  if (runRoot && session.engineWorkspace !== runRoot) {
    session.engineWorkspace = runRoot;
    session.opencodeSessionId = null;
    session.antigravitySessionId = null;
    session.claudeSessionId = null;
    store.save();
  }
  if (!session.workspace && runRoot) { session.workspace = runRoot; store.save(); }
  if ((!session.goal || session.goal.phase === 'complete') && looksLikeTask(text)) {
    try {
      const goal = store.setGoal(sessionId, {
        objective: autoGoalObjective(text),
        maxRounds: Math.min(4, Number(settings.get().maxGoalRounds) || 8)
      });
      const paused = store.updateGoal(sessionId, { phase: 'paused' });
      sender.send(CH.EV_GOAL, { sessionId, goal: paused });
      broadcastSessions();
      void goal;
    } catch { /* a goal is optional */ }
  }

  let userMessage;
  if (existingUserId) {
    userMessage = session.messages.find((m) => m.id === existingUserId);
    if (!userMessage) throw new Error('Message not found');
  } else {
    userMessage = {
      id: randomUUID(), role: 'user', content: text, createdAt: Date.now(), goalRound: Boolean(payload.goalRound),
      attachments: (Array.isArray(payload.attachments) ? payload.attachments : []).map(safeAttachment).filter(Boolean).slice(0, 8)
    };
    store.append(sessionId, userMessage);
  }

  const assistantMessage = { id: randomUUID(), role: 'assistant', content: '', createdAt: Date.now(), toolCalls: [], parts: [], streaming: true };
  store.append(sessionId, assistantMessage);
  sender.send(CH.EV_ASSISTANT_START, { requestId, sessionId, message: assistantMessage, userMessage });

  const controller = new AbortController();
  inflight.set(requestId, controller);
  sessionInflight.set(requestId, sessionId);
  const active = settings.get();
  flowLog('active', { engine: active.agentEngine, model: active.model });
  try { fs.appendFileSync('/tmp/opencode/engine.log', JSON.stringify({ engine: active.agentEngine, model: active.model, key: Boolean(active.apiKey), claudeKey: Boolean(active.claudeApiKey) }) + '\n'); } catch {}
  assistantMessage.model = active.model;
  let firstTokenAt = 0;
  const emitDelta = (delta) => {
    if (!firstTokenAt) firstTokenAt = Date.now();
    const parts = assistantMessage.parts;
    const last = parts[parts.length - 1];
    if (last && last.type === 'text') last.text += delta;
    else parts.push({ type: 'text', text: delta });
    sender.send(CH.EV_CHUNK, { requestId, sessionId, messageId: assistantMessage.id, delta });
  };
  const toolIndex = new Map();

  try {
    const mapHistory = () => store.get(sessionId).messages.filter((m) => m.id !== assistantMessage.id).map((m) => ({
      role: m.role, content: m.content || '', attachments: m.attachments || []
    }));
    let history = mapHistory();
    const askMode = session.mode === 'ask';
    let result;
    while (true) {
      const current = store.get(sessionId);
      const goalActive = Boolean(current?.goal && current.goal.phase === 'active');
      if (active.agentEngine === 'claude') {
        result = await runClaudeRound({ sender, sessionId, assistantMessage, requestId, controller, active, toolIndex, emitDelta });
      } else if (active.agentEngine === 'opencode') {
        result = await runOpenCodeRound({ sender, sessionId, assistantMessage, requestId, controller, active, toolIndex, emitDelta });
      } else if (active.agentEngine === 'antigravity') {
        result = await runAntigravityRound({ sender, sessionId, assistantMessage, requestId, controller, active, toolIndex, emitDelta });
      } else {
      result = await chat.runAgent({
        settings: askMode ? { ...active, tools: ['list_files', 'read_file', 'search_files'] } : { ...active, goalActive },
        messages: history,
        context: buildContext(current),
        signal: controller.signal,
        onDelta: (delta) => {
          assistantMessage.content += delta;
          emitDelta(delta);
        },
        onReasoning: (delta) => pushReasoning({ sender, sessionId, assistantMessage, requestId, delta }),
        onTool: (tool) => {
          if (tool.phase === 'start') {
            const record = { id: tool.id, name: tool.name, args: tool.args, status: 'running', startedAt: Date.now() };
            toolIndex.set(tool.id, record);
            assistantMessage.toolCalls.push(record);
            assistantMessage.parts.push({ type: 'tool', id: tool.id });
            sender.send(CH.EV_TOOL, { requestId, sessionId, messageId: assistantMessage.id, phase: 'start', tool: record });
          } else {
            const record = toolIndex.get(tool.id);
            if (record) {
              record.status = 'done';
              record.output = tool.output;
              record.finishedAt = Date.now();
              if (record.name === 'write_file') {
                const change = store.get(sessionId)?.changes?.find((entry) => entry.path === record.args?.path);
                if (change) record.diff = {
                  path: change.path, created: Boolean(change.created),
                  before: String(change.before || '').slice(0, 16000), after: String(change.after || '').slice(0, 16000)
                };
              }
            }
            sender.send(CH.EV_TOOL, { requestId, sessionId, messageId: assistantMessage.id, phase: 'end', tool: record || tool });
          }
        },
        executeTool: (name, args) => {
          if (askMode && (name === 'write_file' || name === 'run_command')) {
            throw new Error('Ask mode is read-only. Switch to Agent mode to edit files or run commands.');
          }
          return executeTool(store.get(sessionId), name, args);
        }
      });
      }
      if (!assistantMessage.content && result.content) assistantMessage.content = result.content;
      const after = store.get(sessionId);
      let goal = after?.goal;
      if (goal && goal.phase === 'active' && /(^|\n)GOAL_COMPLETE\b/.test(String(result.content || ''))) {
        goal = store.updateGoal(sessionId, { phase: 'complete', completionSummary: 'Completed by the agent.' });
        sender.send(CH.EV_GOAL, { sessionId, goal });
      }
      if (!goal || goal.phase !== 'active' || goal.roundsStarted >= goal.maxRounds || result.exhausted) break;
      const nextGoal = store.updateGoal(sessionId, { roundsStarted: goal.roundsStarted + 1 });
      sender.send(CH.EV_GOAL, { sessionId, goal: nextGoal });
      broadcastSessions();
      store.append(sessionId, {
        id: randomUUID(), role: 'user', goalRound: true,
        content: goalRoundPrompt(nextGoal), createdAt: Date.now()
      });
      history = mapHistory();
    }
    if (!assistantMessage.content && result.content) assistantMessage.content = result.content;
    if (result.exhausted) {
      assistantMessage.content += '\n\n_Stopped after the maximum number of tool rounds._';
      assistantMessage.canContinue = true;
    }
    flowLog('rounds-done', { content: String(assistantMessage.content || '').length });
    if (result.usage) assistantMessage.usage = result.usage;
    assistantMessage.timing = computeTiming(assistantMessage, firstTokenAt);
    store.updateMessage(sessionId, assistantMessage.id, { content: assistantMessage.content, toolCalls: assistantMessage.toolCalls, parts: assistantMessage.parts, canContinue: Boolean(assistantMessage.canContinue), usage: assistantMessage.usage || null, timing: assistantMessage.timing, streaming: false });
    const fresh = store.get(sessionId);
    sender.send(CH.EV_DONE, { requestId, sessionId, message: assistantMessage, session: fresh, changes: fresh.changes });
    return assistantMessage;
  } catch (err) {
    flowLog('error', { message: err.message, stack: String(err.stack || '').slice(0, 300) });
    const aborted = err.name === 'AbortError';
    assistantMessage.error = aborted ? 'Generation stopped' : err.message;
    if (aborted) assistantMessage.canContinue = true;
    assistantMessage.timing = computeTiming(assistantMessage, firstTokenAt);
    store.updateMessage(sessionId, assistantMessage.id, {
      content: assistantMessage.content, toolCalls: assistantMessage.toolCalls, parts: assistantMessage.parts, error: assistantMessage.error, canContinue: Boolean(assistantMessage.canContinue), timing: assistantMessage.timing, streaming: false
    });
    sender.send(CH.EV_ERROR, {
      requestId, sessionId, messageId: assistantMessage.id,
      message: assistantMessage.error,
      code: aborted ? 'aborted' : (err.code || 'error'),
      partial: assistantMessage.content
    });
    return null;
  } finally {
    inflight.delete(requestId);
    sessionInflight.delete(requestId);
  }
}



async function runOpenCodeRound({ sender, sessionId, assistantMessage, requestId, controller, active, toolIndex, emitDelta }) {
  const session = store.get(sessionId);
  const lastUser = [...session.messages].reverse().find((m) => m.role === 'user');
  const permissions = active.permissions || {};
  const autoApprove = Boolean(permissions.write && permissions.commands);
  let text = '';
  let usage = null;
  for await (const event of opencodeAgent.run({
    prompt: String(lastUser?.content || ''),
    cwd: workspace.root || process.cwd(),
    model: active.opencodeModel,
    sessionId: session.opencodeSessionId || null,
    autoApprove,
    sandbox: projectSandbox(workspace.root, 'opencode'),
    sandboxEnabled: active.sandbox !== false,
    signal: controller.signal
  })) {
    if (event.type === 'session') {
      session.opencodeSessionId = event.sessionId;
      store.save();
    } else if (event.type === 'text') {
      text += event.delta;
      assistantMessage.content += event.delta;
      emitDelta(event.delta);
    } else if (event.type === 'thinking') {
      pushReasoning({ sender, sessionId, assistantMessage, requestId, delta: event.delta });
    } else if (event.type === 'tool-start') {
      const record = { id: event.id, name: event.name, args: event.input, status: 'running', startedAt: Date.now() };
      toolIndex.set(event.id, record);
      assistantMessage.toolCalls.push(record);
      assistantMessage.parts.push({ type: 'tool', id: event.id });
      sender.send(CH.EV_TOOL, { requestId, sessionId, messageId: assistantMessage.id, phase: 'start', tool: record });
    } else if (event.type === 'tool-end') {
      const record = toolIndex.get(event.id);
      if (record) { record.status = event.isError ? 'failed' : 'done'; record.output = event.output; record.finishedAt = Date.now(); }
      sender.send(CH.EV_TOOL, { requestId, sessionId, messageId: assistantMessage.id, phase: 'end', tool: record || { id: event.id, name: 'tool', status: 'done', output: event.output } });
    } else if (event.type === 'usage') {
      usage = mergeUsage(usage, event.usage);
    } else if (event.type === 'error') {
      throw new Error(event.message);
    }
  }
  for (const [id, record] of toolIndex) {
    if (record.status === 'running') {
      record.status = 'done';
      record.finishedAt = Date.now();
      sender.send(CH.EV_TOOL, { requestId, sessionId, messageId: assistantMessage.id, phase: 'end', tool: record });
    }
  }
  if (usage) assistantMessage.usage = usage;
  return { content: text, usage, exhausted: false };
}

async function runAntigravityRound({ sender, sessionId, assistantMessage, requestId, controller, active, toolIndex, emitDelta }) {
  const session = store.get(sessionId);
  const lastUser = [...session.messages].reverse().find((m) => m.role === 'user');
  const permissions = active.permissions || {};
  const autoApprove = Boolean(permissions.write && permissions.commands);
  let text = '';
  let usage = null;
  for await (const event of antigravityAgent.run({
    prompt: String(lastUser?.content || ''),
    cwd: workspace.root || process.cwd(),
    model: active.antigravityModel,
    sessionId: session.antigravitySessionId || null,
    autoApprove,
    sandbox: projectSandbox(workspace.root, 'antigravity'),
    sandboxEnabled: active.sandbox !== false,
    signal: controller.signal
  })) {
    if (event.type === 'session') {
      session.antigravitySessionId = event.sessionId;
      store.save();
    } else if (event.type === 'text') {
      text += event.delta;
      assistantMessage.content += event.delta;
      emitDelta(event.delta);
    } else if (event.type === 'thinking') {
      pushReasoning({ sender, sessionId, assistantMessage, requestId, delta: event.delta });
    } else if (event.type === 'tool-start') {
      const record = { id: event.id, name: event.name, args: event.input, status: 'running', startedAt: Date.now() };
      toolIndex.set(event.id, record);
      assistantMessage.toolCalls.push(record);
      assistantMessage.parts.push({ type: 'tool', id: event.id });
      sender.send(CH.EV_TOOL, { requestId, sessionId, messageId: assistantMessage.id, phase: 'start', tool: record });
    } else if (event.type === 'tool-end') {
      const record = toolIndex.get(event.id);
      if (record) { record.status = event.isError ? 'failed' : 'done'; record.output = event.output; record.finishedAt = Date.now(); }
      sender.send(CH.EV_TOOL, { requestId, sessionId, messageId: assistantMessage.id, phase: 'end', tool: record || { id: event.id, name: 'tool', status: 'done', output: event.output } });
    } else if (event.type === 'usage') {
      usage = mergeUsage(usage, event.usage);
    } else if (event.type === 'error') {
      throw new Error(event.message);
    }
  }
  for (const [id, record] of toolIndex) {
    if (record.status === 'running') {
      record.status = 'done';
      record.finishedAt = Date.now();
      sender.send(CH.EV_TOOL, { requestId, sessionId, messageId: assistantMessage.id, phase: 'end', tool: record });
    }
  }
  if (usage) assistantMessage.usage = usage;
  return { content: text, usage, exhausted: false };
}

const CLAUDE_SUBAGENTS = {
  explore: {
    description: 'Read-only codebase explorer. Use it to find files, trace symbols and understand structure before editing.',
    prompt: 'Explore the repository and report concise findings with file paths. Do not modify any file.',
    tools: ['Read', 'Glob', 'Grep']
  },
  reviewer: {
    description: 'Reviews a change for correctness, regressions, security and style. Use it after editing.',
    prompt: 'Review the current working tree changes. Report concrete problems with file references and suggested fixes.',
    tools: ['Read', 'Glob', 'Grep']
  }
};

async function runClaudeRound({ sender, sessionId, assistantMessage, requestId, controller, active, toolIndex, emitDelta }) {
  const session = store.get(sessionId);
  const lastUser = [...session.messages].reverse().find((m) => m.role === 'user');
  let prompt = String(lastUser?.content || '');
  if (!session.claudeSessionId) {
    const prior = session.messages
      .filter((m) => m.id !== lastUser?.id && m.content)
      .slice(-8)
      .map((m) => m.role + ': ' + String(m.content).slice(0, 1500))
      .join('\n');
    if (prior) prompt = 'Previous conversation:\n' + prior + '\n\nUser: ' + prompt;
  }
  const before = new Map();
  const hooks = {
    PreToolUse: [{
      matcher: 'Write|Edit|MultiEdit|NotebookEdit',
      hooks: [async (input, toolUseId) => {
        const file = input?.tool_input?.file_path || input?.tool_input?.notebook_path;
        if (file) {
          try { before.set(toolUseId, { path: file, content: fs.readFileSync(file, 'utf8') }); }
          catch { before.set(toolUseId, { path: file, content: '', created: true }); }
        }
        return {};
      }]
    }],
    PostToolUse: [{
      matcher: 'Write|Edit|MultiEdit|NotebookEdit',
      hooks: [async (input, toolUseId) => {
        const entry = before.get(toolUseId);
        if (!entry) return {};
        before.delete(toolUseId);
        let after = '';
        try { after = fs.readFileSync(entry.path, 'utf8'); } catch { after = ''; }
        const rel = path.relative(workspace.root, entry.path);
        if (workspace.root && rel && !rel.startsWith('..') && !path.isAbsolute(rel)) {
          store.addChange(sessionId, { path: rel, before: entry.content, after, created: Boolean(entry.created), source: 'claude' });
          send(CH.EV_WORKSPACE, { ...workspace.info(), changedPath: rel });
        }
        return {};
      }]
    }]
  };
  let text = '';
  let usage = null;
  for await (const event of claudeAgent.run({
    prompt,
    cwd: workspace.root || process.cwd(),
    settings: active,
    signal: controller.signal,
    resume: session.claudeSessionId || null,
    hooks,
    agents: active.subagents === false ? null : CLAUDE_SUBAGENTS
  })) {
    if (event.type === 'init') {
      session.claudeSessionId = event.sessionId;
      store.save();
    } else if (event.type === 'text') {
      text += event.delta;
      assistantMessage.content += event.delta;
      emitDelta(event.delta);
    } else if (event.type === 'thinking') {
      pushReasoning({ sender, sessionId, assistantMessage, requestId, delta: event.delta });
    } else if (event.type === 'tool-start') {
      const record = { id: event.id, name: event.name, args: event.input, status: 'running', startedAt: Date.now() };
      toolIndex.set(event.id, record);
      assistantMessage.toolCalls.push(record);
      assistantMessage.parts.push({ type: 'tool', id: event.id });
      sender.send(CH.EV_TOOL, { requestId, sessionId, messageId: assistantMessage.id, phase: 'start', tool: record });
    } else if (event.type === 'tool-end') {
      const record = toolIndex.get(event.id);
      if (record) {
        record.status = event.isError ? 'failed' : 'done';
        record.output = String(event.output || '').slice(0, 4000);
        record.finishedAt = Date.now();
      }
      sender.send(CH.EV_TOOL, { requestId, sessionId, messageId: assistantMessage.id, phase: 'end', tool: record || { id: event.id, name: 'tool', status: 'done', output: event.output } });
    } else if (event.type === 'result') {
      usage = event.usage;
      if (event.isError && event.text) assistantMessage.error = event.text.slice(0, 500);
    }
  }
  if (usage) assistantMessage.usage = usage;
  return { content: text, usage, exhausted: false };
}

function registerIpc() {
  ipcMain.handle(CH.APP_INFO, () => ({
    name: 'LazyCoder', productName: 'LazyCoder', version: app.getVersion(),
    electron: process.versions.electron, chrome: process.versions.chrome,
    node: process.versions.node, platform: process.platform, arch: process.arch,
    hostname: os.hostname(),
    editors: detectEditors().map(({ id, label }) => ({ id, label })),
    userData: userDir(), workspace: workspace.info()
  }));

  ipcMain.handle(CH.APP_DETECTED_MODELS, async (_e, provider) => {
    // Each provider is fetched and cached independently: `agy models` can take
    // ~12 s on a cold network fetch and must not delay the OpenCode group.
    const kind = provider === 'antigravity' ? 'antigravity' : 'opencode';
    const ttl = kind === 'antigravity' ? 600_000 : 60_000;
    const cached = detectedModelsCache?.[kind];
    if (cached && Date.now() - cached.at < ttl) return { [kind]: cached.value };
    let models = [];
    try {
      if (kind === 'antigravity') {
        const binary = resolveAntigravityExecutable();
        if (binary) {
          const { stdout } = await execFileAsync(binary, ['models'], { timeout: 30000, maxBuffer: 4 * 1024 * 1024 });
          models = String(stdout).split('\n')
            .map((line) => line.trim())
            .filter((line) => line && line.includes('\t') && !/^fetching/i.test(line))
            .map((line) => line.split('\t')[0].trim())
            .filter(Boolean)
            .slice(0, 80);
        }
      } else {
        const { stdout } = await execFileAsync('opencode', ['models'], { timeout: 15000, maxBuffer: 4 * 1024 * 1024 });
        models = String(stdout).split('\n').map((line) => line.trim()).filter(Boolean).slice(0, 80);
      }
    } catch { models = []; }
    detectedModelsCache = { ...(detectedModelsCache || {}), [kind]: { at: Date.now(), value: models } };
    return { [kind]: models };
  });
  ipcMain.handle(CH.USAGE_SUMMARY, (_e, options) => {
    const { days, force } = options || {};
    return usage.summary(Number(days) || 1, { force: Boolean(force) });
  });

  ipcMain.handle(CH.SETTINGS_GET, () => {
    const publicSettings = settings.getPublic();
    const resolvedTheme = publicSettings.theme === 'system'
      ? (nativeTheme.shouldUseDarkColors ? 'forest-dark' : 'forest-light')
      : publicSettings.theme;
    return { ...publicSettings, resolvedTheme };
  });
  ipcMain.handle(CH.SETTINGS_UPDATE, (_e, patch) => settings.update(patch || {}));
  ipcMain.handle(CH.SETTINGS_RESET, () => settings.reset());
  ipcMain.handle(CH.SETTINGS_TEST, (_e, probe) => {
    const merged = { ...settings.get() };
    for (const [key, value] of Object.entries(probe || {})) {
      if (value !== undefined && value !== '') merged[key] = value;
    }
    return chat.testConnection(merged);
  });

  ipcMain.handle(CH.WORKSPACE_INFO, async () => {
    const info = workspace.info();
    return info ? { ...info, git: await workspace.git() } : null;
  });
  ipcMain.handle(CH.WORKSPACE_OPEN, () => openWorkspaceDialog());
  ipcMain.handle(CH.WORKSPACE_SET_ROOT, async (_e, root) => {
    if (typeof root !== 'string' || !root) throw new Error('A project path is required');
    const info = workspace.setRoot(root);
    const git = await workspace.git();
    send(CH.EV_WORKSPACE, { ...info, git });
    return { ...info, git };
  });
  ipcMain.handle(CH.WORKSPACE_CLOSE, () => { workspace.clear(); send(CH.EV_WORKSPACE, null); return null; });
  ipcMain.handle(CH.WORKSPACE_LIST, (_e, rel) => workspace.list(rel || ''));
  ipcMain.handle(CH.WORKSPACE_READ, (_e, rel) => workspace.read(rel));
  ipcMain.handle(CH.WORKSPACE_SEARCH, (_e, query) => workspace.search(query));
  ipcMain.handle(CH.WORKSPACE_WRITE, async (_e, { path: rel, content }) => {
    const result = await workspace.write(rel, content);
    send(CH.EV_WORKSPACE, { ...workspace.info(), changedPath: rel });
    return result;
  });
  ipcMain.handle(CH.WORKSPACE_CREATE, async (_e, { path: rel, content }) => {
    const result = await workspace.create(rel, content || '');
    send(CH.EV_WORKSPACE, { ...workspace.info(), changedPath: rel });
    return result;
  });
  ipcMain.handle(CH.WORKSPACE_MKDIR, async (_e, rel) => {
    const result = await workspace.mkdir(rel);
    send(CH.EV_WORKSPACE, { ...workspace.info(), changedPath: rel });
    return result;
  });
  ipcMain.handle(CH.WORKSPACE_RENAME, async (_e, { from, to }) => {
    const result = await workspace.rename(from, to);
    send(CH.EV_WORKSPACE, { ...workspace.info(), changedPath: to });
    return result;
  });
  ipcMain.handle(CH.WORKSPACE_DELETE, async (_e, rel) => {
    const target = workspace.absolutePath(rel);
    await shell.trashItem(target);
    send(CH.EV_WORKSPACE, { ...workspace.info(), changedPath: rel });
    return { path: rel, deleted: true };
  });
  ipcMain.handle(CH.WORKSPACE_REVEAL, async (_e, rel) => {
    const target = rel ? workspace.absolutePath(rel) : workspace.root;
    shell.showItemInFolder(target);
    return true;
  });
  ipcMain.handle(CH.WORKSPACE_OPEN_PATH, async (_e, rel) => {
    const target = workspace.absolutePath(rel);
    const error = await shell.openPath(target);
    if (error) throw new Error(error);
    return true;
  });
  ipcMain.handle(CH.WORKSPACE_GIT, () => workspace.git());
  ipcMain.handle(CH.WORKSPACE_GIT_INIT, async () => {
    if (!workspace.root) throw new Error('No project is open');
    const git = await workspace.initGit();
    send(CH.EV_WORKSPACE, { ...workspace.info(), changedPath: null });
    return git;
  });
  ipcMain.handle(CH.WORKSPACE_REVERT_CHANGES, async (_e, sessionId) => {
    if (!workspace.info()) throw new Error('No project is open');
    const session = store.get(sessionId);
    if (!session) throw new Error('Task not found');
    let reverted = 0;
    for (const change of session.changes || []) {
      if (change.reverted) continue;
      try {
        if (change.created) await workspace.remove(change.path);
        else await workspace.write(change.path, change.before || '');
        store.updateChange(sessionId, change.id, { reverted: true });
        reverted += 1;
      } catch { /* file may already be gone */ }
    }
    if (reverted) send(CH.EV_WORKSPACE, { ...workspace.info(), changedPath: null });
    broadcastSessions();
    return store.get(sessionId);
  });

  ipcMain.handle(CH.SESSION_LIST, () => ({ sessions: store.list(), archived: store.listArchived() }));
  ipcMain.handle(CH.SESSION_CREATE, (_e, payload) => {
    const session = store.create(payload || {});
    broadcastSessions();
    return session;
  });
  ipcMain.handle(CH.SESSION_GET, (_e, id) => {
    const session = store.get(id);
    if (!session) throw new Error('Task not found');
    return session;
  });
  ipcMain.handle(CH.SESSION_DELETE, (_e, id) => {
    const session = store.get(id);
    store.remove(id);
    for (const [requestId, controller] of inflight) {
      if (sessionInflight.get(requestId) === id) {
        controller.abort();
        inflight.delete(requestId);
        sessionInflight.delete(requestId);
      }
    }
    broadcastSessions();
    return true;
  });
  ipcMain.handle(CH.SESSION_RENAME, (_e, { id, title }) => { const session = store.rename(id, title); broadcastSessions(); return session; });
  ipcMain.handle(CH.SESSION_UPDATE, (_e, { id, patch }) => { const session = store.update(id, patch || {}); broadcastSessions(); return session; });
  ipcMain.handle(CH.SESSION_CLEAR, (_e, id) => { const session = store.clear(id); broadcastSessions(); return session; });

  ipcMain.handle(CH.CHAT_ABORT, (_e, requestId) => {
    const controller = inflight.get(requestId);
    if (!controller) return false;
    controller.abort();
    inflight.delete(requestId);
    sessionInflight.delete(requestId);
    return true;
  });
  ipcMain.handle(CH.CHAT_SEND, (event, payload) => runChat({ sender: event.sender, payload }));
  ipcMain.handle(CH.CHAT_COMPACT, async (_e, { sessionId } = {}) => {
    const session = store.get(sessionId);
    if (!session) throw new Error('Task not found');
    const messages = session.messages || [];
    if (messages.length <= 4) return { session, compacted: false, removed: 0, summarized: false };
    const keep = messages.slice(-2);
    const older = messages.slice(0, -2);
    const transcript = older.map((message) =>
      (message.role === 'user' ? 'User: ' : message.role === 'assistant' ? 'Assistant: ' : 'Tool: ') +
      String(message.content || '').replace(/\s+/g, ' ').slice(0, 3000)
    ).join('\n\n').slice(0, 60000);
    let summary = '';
    const active = settings.get();
    if (active.apiKey) {
      try {
        summary = await chat.send({
          settings: { ...active, maxTokens: 1200, temperature: 0.2 },
          messages: [{ role: 'user', content: 'Summarize this coding conversation so it can continue later. Keep decisions, files touched, errors, open questions and next steps. Be concise.\n\n' + transcript }]
        });
      } catch { summary = ''; }
    }
    const note = {
      id: randomUUID(), role: 'user', createdAt: Date.now(),
      content: summary
        ? '[Conversation compacted - summary of earlier messages]\n' + String(summary).trim()
        : '[Conversation compacted - ' + older.length + ' earlier messages removed to save context]'
    };
    session.messages = [note, ...keep];
    session.updatedAt = Date.now();
    store.save();
    broadcastSessions();
    return { session, compacted: true, removed: older.length, summarized: Boolean(summary) };
  });

  ipcMain.handle(CH.CHAT_RETRY, (event, payload) => {
    const session = store.get(payload?.sessionId);
    if (!session) throw new Error('Task not found');
    const user = [...session.messages].reverse().find((m) => m.role === 'user');
    if (!user) throw new Error('No message to retry');
    const index = session.messages.findIndex((m) => m.id === user.id);
    session.messages = session.messages.slice(0, index + 1);
    store.save();
    return runChat({ sender: event.sender, payload: { ...payload, content: user.content, attachments: user.attachments }, existingUserId: user.id });
  });

  ipcMain.handle(CH.GOAL_SET, (_e, { sessionId, objective, maxRounds } = {}) => {
    const goal = store.setGoal(sessionId, { objective, maxRounds: maxRounds || settings.get().maxGoalRounds || 8 });
    send(CH.EV_GOAL, { sessionId, goal });
    broadcastSessions();
    return goal;
  });
  ipcMain.handle(CH.GOAL_UPDATE, (_e, { sessionId, patch } = {}) => {
    const goal = store.updateGoal(sessionId, patch || {});
    send(CH.EV_GOAL, { sessionId, goal });
    broadcastSessions();
    return goal;
  });
  ipcMain.handle(CH.GOAL_CLEAR, (_e, sessionId) => {
    store.clearGoal(sessionId);
    send(CH.EV_GOAL, { sessionId, goal: null });
    broadcastSessions();
    return true;
  });

  ipcMain.handle(CH.WINDOW_MINIMIZE, () => win.minimize());
  ipcMain.handle(CH.WINDOW_MAXIMIZE, () => { if (win.isMaximized()) win.unmaximize(); else win.maximize(); return win.isMaximized(); });
  ipcMain.handle(CH.WINDOW_CLOSE, () => win.close());
  ipcMain.handle(CH.WINDOW_TOGGLE_FULLSCREEN, () => { win.setFullScreen(!win.isFullScreen()); return win.isFullScreen(); });
  ipcMain.handle(CH.WINDOW_ZOOM, (_e, action) => zoomWindow(action));

  ipcMain.handle(CH.APP_OPEN_EXTERNAL, (_e, url) => {
    if (!/^(https?:|mailto:)/i.test(String(url))) throw new Error('Only http(s) and mailto links can be opened');
    return shell.openExternal(url);
  });
  ipcMain.handle(CH.APP_COPY, (_e, text) => { clipboard.writeText(String(text || '')); return true; });
  ipcMain.handle(CH.APP_PASTE, () => clipboard.readText());
  // Native clipboard fallback: some platform/paste combinations do not expose
  // image items in the renderer's ClipboardEvent, but Electron can read them.
  ipcMain.handle(CH.APP_PASTE_IMAGE, () => {
    try {
      const image = clipboard.readImage();
      if (image.isEmpty()) return null;
      const dataUrl = image.toDataURL();
      if (!dataUrl || !dataUrl.startsWith('data:image/') || dataUrl.length > 8 * 1024 * 1024) return null;
      return { dataUrl, name: 'pasted-image-' + Date.now() + '.png' };
    } catch { return null; }
  });
  ipcMain.handle(CH.APP_OPEN_IN_EDITOR, (_e, editorId) => {
    const projectRoot = workspace.root;
    if (!projectRoot) throw new Error('No project is open');
    const editor = detectEditors().find((entry) => entry.id === String(editorId));
    if (!editor) throw new Error('That editor is not installed');
    const child = spawn(editor.command, [projectRoot], { detached: true, stdio: 'ignore' });
    child.unref();
    return true;
  });
  ipcMain.handle(CH.APP_SHOW_ITEM, (_e, target) => {
    if (typeof target !== 'string' || !fs.existsSync(target)) throw new Error('Item does not exist');
    shell.showItemInFolder(target);
    return true;
  });
  ipcMain.handle(CH.APP_CHOOSE_FILES, async () => {
    const result = await dialog.showOpenDialog(win, {
      title: 'Add context', properties: ['openFile', 'multiSelections'],
      filters: [
        { name: 'Images and text', extensions: ['png', 'jpg', 'jpeg', 'webp', 'gif', 'txt', 'md', 'json', 'js', 'ts', 'tsx', 'jsx', 'css', 'html', 'py', 'go', 'rs', 'java', 'c', 'h', 'cpp', 'yml', 'yaml', 'toml', 'sql'] },
        { name: 'All files', extensions: ['*'] }
      ]
    });
    if (result.canceled) return [];
    const out = [];
    for (const file of result.filePaths.slice(0, 8)) {
      try {
        const stat = await fsp.stat(file);
        if (stat.size > 8 * 1024 * 1024) continue;
        const ext = path.extname(file).toLowerCase();
        const type = /^\.(png|jpe?g|webp|gif)$/.test(ext) ? 'image/' + (ext === '.jpg' ? 'jpeg' : ext.slice(1))
          : /\.(txt|md|json|js|mjs|cjs|ts|tsx|jsx|css|html|py|go|rs|java|c|h|cpp|yml|yaml|toml|sql)$/.test(ext) ? 'text/plain' : 'application/octet-stream';
        const record = { name: path.basename(file), path: file, size: stat.size, type };
        if (type.startsWith('image/')) record.dataUrl = 'data:' + type + ';base64,' + (await fsp.readFile(file)).toString('base64');
        else if (type === 'text/plain' && stat.size <= 300000) record.text = await fsp.readFile(file, 'utf8');
        out.push(record);
      } catch { /* skip unreadable */ }
    }
    return out;
  });

  ipcMain.handle(CH.TERMINAL_START, () => terminal.start({ cwd: workspace.root }));
  ipcMain.handle(CH.TERMINAL_INPUT, (_e, { id, data }) => terminal.write(id, data));
  ipcMain.handle(CH.TERMINAL_STOP, (_e, id) => terminal.stop(id));
  ipcMain.handle(CH.TERMINAL_RESIZE, () => true);

  ipcMain.handle(CH.AUTOMATION_LIST, () => automations.list());
  ipcMain.handle(CH.AUTOMATION_SAVE, (_e, item) => automations.saveItem(item || {}));
  ipcMain.handle(CH.AUTOMATION_DELETE, (_e, id) => { automations.remove(id); return true; });
  ipcMain.handle(CH.AUTOMATION_RUN, (_e, id) => {
    const item = automations.get(id);
    if (!item) throw new Error('Automation not found');
    const session = store.create({ title: item.name, workspace: workspace.root, mode: 'agent' });
    automations.markRun(id);
    broadcastSessions();
    return { session, prompt: item.prompt };
  });
}

function bootstrap() {
  migrateLegacyUserData();
  settings = new SettingsService(userDir(), secret);
  workspace = new WorkspaceService();
  if (cliWorkspace) {
    try { workspace.setRoot(cliWorkspace); } catch { /* error surfaced in window */ }
  }
  store = new ConversationStore(userDir());
  automations = new AutomationStore(userDir());
  usage = new UsageService({ store, appRoot: ROOT });
  terminal.onData = (payload) => send(CH.EV_TERMINAL_DATA, payload);
  terminal.onExit = (payload) => send(CH.EV_TERMINAL_EXIT, payload);
  registerIpc();
  buildMenu();
  createWindow();
}

const gotLock = app.requestSingleInstanceLock();
if (!gotLock) {
  app.quit();
} else {
  app.on('second-instance', () => {
    if (win) { if (win.isMinimized()) win.restore(); win.focus(); }
  });
  app.whenReady().then(bootstrap);
  app.on('window-all-closed', () => { if (process.platform !== 'darwin') app.quit(); });
  app.on('activate', () => { if (BrowserWindow.getAllWindows().length === 0) createWindow(); });
}
