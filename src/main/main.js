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
import { ChatService, AGENT_TOOLS, PREVIEW_TOOLS, GOAL_MANAGE_TOOLS, GOAL_TOOL } from './services/chat.js';
import { AcpAgent, choosePermissionOption } from './services/acp-agent.js';
import { startToolBridge, mcpToolDefinitions } from './services/mcp-tools.js';
import { TerminalManager } from './services/terminal.js';
import { AutomationStore } from './services/automations.js';
import { UsageService } from './services/usage.js';
import { ClaudeAgent, resolveClaudeExecutable } from './services/claude-agent.js';
import { OpenCodeAgent, resolveOpenCodeExecutable } from './services/opencode-agent.js';
import { AntigravityAgent, resolveAntigravityExecutable } from './services/antigravity-agent.js';
import { sandboxPlan, sandboxCommand, engineWritableRoots } from './services/sandbox.js';
import { GOAL_MARKER_INSTRUCTION, createGoalMarkerGate, stripGoalMarker } from './services/goal-marker.js';
import { stopProcessTree, stopBackgroundCommand, findBackgroundTargets } from './services/process-tree.js';
import { AttachmentStore } from './services/attachments.js';
import { Updater } from './services/updater.js';
import { DockerService } from './services/docker.js';
import { mergeUsage } from '../shared/tokens.js';
import { AUTO_COMPACT_AT, compactionCutIndex, shouldAutoCompact, importantFacts } from '../shared/compaction.js';
const { CH } = channels;
const execFileAsync = promisify(execFile);
let detectedModelsCache = null;
const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(__dirname, '../..');

if (process.env.LAZYCODER_USER_DATA) app.setPath('userData', process.env.LAZYCODER_USER_DATA);

// Use software rendering when the user asked for it, or when the previous
// launch never got the UI on screen (its marker is still there).
if (process.env.LAZYCODER_DISABLE_GPU === '1' || process.argv.includes('--disable-gpu')) {
  app.disableHardwareAcceleration();
} else {
  try { if (fs.existsSync(path.join(app.getPath('userData'), 'gpu-fallback'))) app.disableHardwareAcceleration(); }
  catch { /* no user data dir yet */ }
}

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
let attachments;
let updater;
const docker = new DockerService({ workspaceRoot: () => workspace?.root || null });
const chat = new ChatService();
const claudeAgent = new ClaudeAgent();
const opencodeAgent = new OpenCodeAgent();
const antigravityAgent = new AntigravityAgent();
const acpAgent = new AcpAgent();
const terminal = new TerminalManager();
let toolBridge = null;
const acpTerminals = new Map();
const inflight = new Map();
const sessionInflight = new Map();
const sessionGoalRound = new Set();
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

// A launch that dies before the UI loads (a crashing GPU process under memory
// pressure, for example) leaves this marker behind; the next launch then uses
// software rendering instead of crashing the same way again.
const gpuFallbackMarker = () => path.join(userDir(), 'gpu-fallback');

function armGpuFallback() {
  try {
    fs.mkdirSync(userDir(), { recursive: true });
    fs.writeFileSync(gpuFallbackMarker(), String(Date.now()));
  } catch { /* best effort */ }
}

function clearGpuFallback() {
  try { fs.rmSync(gpuFallbackMarker(), { force: true }); } catch { /* best effort */ }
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
      webviewTag: true,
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
  win.on('close', () => { saveWindowState(); abortAll(); terminal.stopAll(); stopAcpTerminals(); });
  win.on('closed', () => { win = null; });
  win.webContents.setWindowOpenHandler(({ url }) => {
    if (/^https?:/i.test(url)) shell.openExternal(url);
    return { action: 'deny' };
  });
  win.webContents.on('will-navigate', (event, url) => {
    if (!url.startsWith('file:')) { event.preventDefault(); if (/^https?:/i.test(url)) shell.openExternal(url); }
  });
  // The live-preview <webview> hosts untrusted local pages: strip any preload
  // and Node access, keep it sandboxed, and only let it load http(s) addresses.
  win.webContents.on('will-attach-webview', (event, webPreferences, params) => {
    delete webPreferences.preload;
    webPreferences.nodeIntegration = false;
    webPreferences.nodeIntegrationInSubFrames = false;
    webPreferences.contextIsolation = true;
    webPreferences.sandbox = true;
    if (!/^https?:\/\//i.test(String(params?.src || ''))) event.preventDefault();
  });

  if (cliWorkspace) {
    win.webContents.once('did-finish-load', () => {
      try { setWorkspace(cliWorkspace); } catch (err) { send(CH.MENU_ACTION, 'error:' + err.message); }
    });
  }

  // An interrupted goal continues once, after the window is up, instead of
  // silently waiting for the user to send another message. Exactly one task is
  // resumed per launch, and only when its engine is configured.
  win.webContents.once('did-finish-load', () => {
    clearGpuFallback();
    setTimeout(() => { resumeActiveGoal().catch(() => {}); }, 1200);
  });
}

// Forget the per-engine session ids so the next turn starts a fresh engine
// session (the transcript is replayed as prior context instead).
function resetEngineSessions(session) {
  if (!session) return;
  session.opencodeSessionId = null;
  session.antigravitySessionId = null;
  session.claudeSessionId = null;
  session.opencodeAcpSessionId = null;
  session.antigravityAcpSessionId = null;
}

function sessionIsRunning(sessionId) {
  for (const running of sessionInflight.values()) if (running === sessionId) return true;
  return false;
}

function abortAll() {
  for (const controller of inflight.values()) {
    try { controller.abort(); } catch { /* already gone */ }
  }
  inflight.clear();
  sessionInflight.clear();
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

function buildContext(session, workspaceService = workspace) {
  if (!workspaceService?.info()) return '';
  const parts = [];
  parts.push('Workspace: ' + workspaceService.root);
  const paths = [...new Set(session.changes.map((change) => change.path))].slice(0, 20);
  for (const rel of paths) {
    const change = session.changes.find((c) => c.path === rel);
    const after = String(change?.after || '').slice(0, 6000);
    if (after) parts.push('File changed in this task: ' + rel + '\n' + after);
  }
  return parts.join('\n\n').slice(0, 22000);
}

function sessionAbortSignal(sessionId) {
  for (const [requestId, runningSessionId] of sessionInflight) {
    if (runningSessionId === sessionId) return inflight.get(requestId)?.signal || null;
  }
  return null;
}

function commandOutput(command, { cwd = workspace.root, signal = null } = {}) {
  return new Promise((resolve, reject) => {
    if (signal?.aborted) {
      reject(Object.assign(new Error('Generation stopped'), { name: 'AbortError' }));
      return;
    }
    const wrapped = sandboxCommand('/bin/bash', ['-lc', command], projectSandbox(cwd), {
      enabled: settings.get().sandbox !== false, privateTmp: true
    });
    const child = spawn(wrapped.command, wrapped.args, {
      cwd,
      env: { ...process.env, ...(settings.get().secrets || {}), ...wrapped.env, TERM: 'dumb', CI: '1' },
      stdio: ['ignore', 'pipe', 'pipe'],
      detached: true
    });
    let out = '';
    let err = '';
    let killed = false;
    let aborted = false;
    let killEscalation = null;
    let timer = null;
    const killGroup = () => {
      try { process.kill(-child.pid, 'SIGTERM'); }
      catch { try { child.kill('SIGTERM'); } catch { /* already gone */ } }
      if (!killEscalation) {
        killEscalation = setTimeout(() => {
          killEscalation = null;
          try { process.kill(-child.pid, 'SIGKILL'); }
          catch { try { child.kill('SIGKILL'); } catch { /* already gone */ } }
        }, 400);
        killEscalation.unref?.();
      }
    };
    const cleanup = () => {
      clearTimeout(timer);
      if (killEscalation) { clearTimeout(killEscalation); killEscalation = null; }
      signal?.removeEventListener('abort', onAbort);
    };
    const onAbort = () => {
      aborted = true;
      killGroup();
    };
    signal?.addEventListener('abort', onAbort, { once: true });
    timer = setTimeout(() => {
      killed = true;
      // The shell starts a process group; killing only the shell would leave a
      // dev server or build watching the workspace running after the timeout.
      try { process.kill(-child.pid, 'SIGKILL'); }
      catch { try { child.kill('SIGKILL'); } catch { /* already gone */ } }
    }, 20000);
    child.stdout.on('data', (chunk) => { if (out.length < 180000) out += chunk.toString('utf8'); });
    child.stderr.on('data', (chunk) => { if (err.length < 180000) err += chunk.toString('utf8'); });
    child.on('error', (error) => {
      cleanup();
      if (aborted) reject(Object.assign(new Error('Generation stopped'), { name: 'AbortError' }));
      else resolve('Command could not start: ' + error.message);
    });
    child.on('close', (code, exitSignal) => {
      cleanup();
      if (aborted) {
        reject(Object.assign(new Error('Generation stopped'), { name: 'AbortError' }));
        return;
      }
      const body = [out, err].filter(Boolean).join('\n').slice(0, 180000);
      resolve((killed ? 'Command timed out after 20s.\n' : '') + (body || '(no output)') + '\n[exit ' + (code ?? exitSignal) + ']');
    });
  });
}

const PREVIEW_TOOL_NAMES = new Set(PREVIEW_TOOLS.map((tool) => tool.function.name));
const pendingPreviewRpcs = new Map();

function sendPreviewRpc(op, params = {}, timeoutMs = 20000) {
  if (!win || win.isDestroyed()) throw new Error('The LazyCoder window is not open.');
  const id = randomUUID();
  return new Promise((resolve, reject) => {
    const timer = setTimeout(() => {
      pendingPreviewRpcs.delete(id);
      reject(new Error('Browser preview timed out on ' + op));
    }, timeoutMs);
    timer.unref?.();
    pendingPreviewRpcs.set(id, {
      resolve: (value) => { clearTimeout(timer); resolve(value); },
      reject: (error) => { clearTimeout(timer); reject(error); }
    });
    win.webContents.send(CH.PREVIEW_RPC_REQ, { id, op, params });
  });
}

async function executeTool(session, name, args, { workspaceService = workspace, signal = null } = {}) {
  if (!session) throw new Error('Task not found.');
  if (PREVIEW_TOOL_NAMES.has(name)) {
    if (session.mode === 'ask' && (name === 'preview_act' || name === 'preview_evaluate')) {
      throw new Error('Ask mode is read-only. Switch to Agent mode to interact with or run scripts in browser tabs.');
    }
    const result = await sendPreviewRpc(name, args || {});
    return typeof result === 'string' ? result : JSON.stringify(result, null, 2);
  }
  if (name === 'goal_complete') {
    if (!session.goal || session.goal.phase !== 'active') return 'No active goal is set on this task.';
    const summary = String(args?.summary || '').slice(0, 2000);
    const goal = store.updateGoal(session.id, { phase: 'complete', completionSummary: summary });
    send(CH.EV_GOAL, { sessionId: session.id, goal });
    broadcastSessions();
    return 'Goal marked complete.' + (summary ? ' Summary: ' + summary : '') + '\nWrite a concise closing summary for the user based only on verified results; do not call further tools.';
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
    const wrapup = (goal.phase === 'complete' || goal.phase === 'blocked')
      ? '\nWrite a concise closing message to the user reporting only verified results or the exact blocker; do not call further tools.'
      : '';
    return 'Goal ' + action + ': phase ' + goal.phase + ', rounds ' + goal.roundsStarted + '/' + goal.maxRounds + '.' + wrapup;
  }
  const perms = settings.get().permissions;
  if (!workspaceService.info()) throw new Error('No project is open. Ask the user to open a folder first.');
  if (!perms.read) throw new Error('Workspace read permission is disabled in Access permissions.');
  if (name === 'list_files') {
    const entries = await workspaceService.list(String(args.path || ''));
    return entries.map((e) => (e.type === 'directory' ? '[dir] ' : '') + e.path + (e.type === 'file' ? ' (' + e.size + ' bytes)' : '')).join('\n') || '(empty directory)';
  }
  if (name === 'read_file') {
    const file = await workspaceService.read(String(args.path || ''));
    return file.content.slice(0, 30000) + (file.content.length > 30000 ? '\n... (truncated)' : '');
  }
  if (name === 'search_files') {
    const results = await workspaceService.search(String(args.query || ''));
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
    try { before = (await workspaceService.read(rel)).content; } catch { before = ''; created = true; }
    await workspaceService.write(rel, content);
    const change = store.addChange(session.id, { path: rel, before, after: content, created, source: 'agent' });
    send(CH.EV_WORKSPACE, { ...workspaceService.info(), changedPath: rel });
    return 'Wrote ' + rel + ' (' + content.length + ' characters). Change recorded as ' + change.id + '.';
  }
  if (name === 'run_command') {
    if (!perms.commands) throw new Error('Command permission is disabled. Enable it in the composer Access menu.');
    return commandOutput(String(args.command || ''), { cwd: workspaceService.root, signal });
  }
  throw new Error('Unknown tool: ' + name);
}

function goalRoundPrompt(goal) {
  return '<goal_round>\n' +
    'Objective: ' + goal.objective + '\n' +
    'Round: ' + goal.roundsStarted + '/' + goal.maxRounds + '\n\n' +
    'Continue toward the goal: ' + goal.objective + '\n\n' +
    'Keep working in this same session until the goal is fully achieved, and treat the current workspace and tool results as authoritative. ' +
    'When it is done, call the goal_complete tool with a short summary (if this engine has no goal tool, end your final message with the line GOAL_COMPLETE). ' +
    'If you are blocked, explain exactly what is missing instead of claiming success.\n' +
    '</goal_round>';
}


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

function settleRunningTools({ toolIndex, sender, requestId, sessionId, messageId, status = 'done', fallbackOutput = '' }) {
  for (const [, record] of toolIndex) {
    if (record.status === 'running') {
      record.status = status;
      if (record.output === undefined) record.output = fallbackOutput;
      record.finishedAt = Date.now();
      sender.send(CH.EV_TOOL, { requestId, sessionId, messageId, phase: 'end', tool: record });
    }
  }
}

function buildEnginePrompt(session, { includePrior = false, goalInstruction = false } = {}) {
  const lastUser = [...(session?.messages || [])].reverse().find((m) => m.role === 'user');
  let prompt = String(lastUser?.content || '');
  // Engines without app-side goal tools get the goal marker instruction on
  // ordinary turns only: a continuation round already carries its goal.
  if (goalInstruction && !lastUser?.goalRound) prompt = prompt + '\n\n' + GOAL_MARKER_INSTRUCTION;
  const attachments = Array.isArray(lastUser?.attachments) ? lastUser.attachments : [];
  if (attachments.length) {
    const extra = [];
    for (const attachment of attachments) {
      if (attachment?.text) {
        extra.push('Attached file ' + (attachment.name || 'file') + ':\n' + String(attachment.text).slice(0, 30000));
      } else if (attachment?.path) {
        extra.push('Attached file path: ' + attachment.path);
      }
    }
    if (extra.length) prompt = prompt + '\n\n' + extra.join('\n\n');
  }
  if (includePrior && session?.messages?.length) {
    const prior = session.messages
      .filter((m) => m.id !== lastUser?.id && m.content)
      .slice(-8)
      .map((m) => m.role + ': ' + String(m.content).slice(0, 1500))
      .join('\n');
    if (prior) prompt = 'Previous conversation:\n' + prior + '\n\nUser: ' + prompt;
  }
  return prompt;
}

/**
 * Replace older turns with a short summary so the next request fits the context
 * window. Manual (/compact) and automatic compaction share this path; the note
 * it stores is rendered as a card in the thread.
 */
async function compactSession(sessionId, { automatic = false } = {}) {
  const session = store.get(sessionId);
  if (!session) throw new Error('Task not found');
  if (sessionIsRunning(sessionId)) throw new Error('Stop the running response before compacting this task.');
  const messages = session.messages || [];
  const cutIndex = compactionCutIndex(messages);
  if (!cutIndex) return { session, compacted: false, removed: 0, summarized: false, message: null };
  const keep = messages.slice(cutIndex);
  const older = messages.slice(0, cutIndex);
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
        messages: [{ role: 'user', content: 'Summarize this coding conversation so it can continue later. Keep decisions, files touched, errors, open questions and next steps. Preserve links, credentials or keys, environment values, ids, commands and file paths verbatim. Be concise.\n\n' + transcript }]
      });
    } catch { summary = ''; }
  }
  // Keep links, credentials, env values and paths verbatim: a model summary
  // can drop them, and they are exactly what a later turn needs to continue.
  const facts = importantFacts(older);
  const note = {
    id: randomUUID(), role: 'user', createdAt: Date.now(),
    compaction: { automatic, removed: older.length, summarized: Boolean(summary), facts: facts.length },
    content: (summary
      ? '[Conversation compacted - summary of earlier messages]\n' + String(summary).trim()
      : '[Conversation compacted - ' + older.length + ' earlier messages removed to save context]') +
      (facts.length ? '\n\n[Important details kept verbatim]\n' + facts.join('\n') : '')
  };
  session.messages = [note, ...keep];
  session.updatedAt = Date.now();
  store.save();
  broadcastSessions();
  return { session, compacted: true, removed: older.length, summarized: Boolean(summary), message: note };
}

/** Compact before a turn once the estimated prompt crosses the budget. */
async function autoCompactSession(sessionId) {
  const session = store.get(sessionId);
  if (!session || !shouldAutoCompact(session.messages || [])) return null;
  try { return await compactSession(sessionId, { automatic: true }); }
  catch { return null; }
}

async function runChat({ sender, payload, existingUserId = null }) {
  const { sessionId, requestId = randomUUID() } = payload || {};
  const text = String(payload?.content || '').trim();
  const hasAttachments = Array.isArray(payload?.attachments) && payload.attachments.length > 0;
  if (!text && !hasAttachments) throw new Error('Message cannot be empty');
  if (text.length > 20000) throw new Error('Message is too long (limit 20,000 characters)');
  const session = store.get(sessionId);
  if (!session) throw new Error('Task not found');
  // One turn per task at a time: two concurrent turns would interleave tool
  // calls and rewrite the same history from stale snapshots.
  if (sessionIsRunning(sessionId)) throw new Error('This task is still running. Stop the current response before sending another message.');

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
  const turnWorkspace = runRoot ? new WorkspaceService(runRoot) : workspace;
  if (runRoot && session.engineWorkspace !== runRoot) {
    session.engineWorkspace = runRoot;
    resetEngineSessions(session);
    store.save();
  }
  // A turn interrupted by an app close (or a crash) can leave the CLI session
  // waiting on its own unfinished turn forever. Start that engine fresh and
  // replay the stored transcript instead of resuming a stuck session.
  const lastAssistant = [...(session.messages || [])].reverse().find((message) => message.role === 'assistant');
  if (!payload?.goalRound && !existingUserId && lastAssistant?.canContinue) {
    resetEngineSessions(session);
    store.save();
  }
  if (!session.workspace && runRoot) { session.workspace = runRoot; store.save(); }
  // Automatic compaction runs before the new message is stored, so the note and
  // the kept turns travel to the renderer with the turn that triggered it.
  const compaction = existingUserId ? null : await autoCompactSession(sessionId);

  let userMessage;
  if (existingUserId) {
    userMessage = session.messages.find((m) => m.id === existingUserId);
    if (!userMessage) throw new Error('Message not found');
  } else {
    const rawAttachments = Array.isArray(payload.attachments) ? payload.attachments : [];
    const pairs = rawAttachments.map((raw) => ({ raw, safe: safeAttachment(raw) })).filter((pair) => pair.safe).slice(0, 8);
    // Persist each attachment under the session's attachments directory so
    // engines get a real file path (CLI engines and the Claude SDK read from
    // disk) and a large pasted text is not lost to the inline cap.
    for (const { raw, safe } of pairs) {
      if (safe.path) continue;
      try {
        const saved = await attachments?.save(sessionId, {
          name: safe.name,
          type: safe.type,
          dataUrl: safe.dataUrl,
          text: typeof raw?.text === 'string' ? raw.text.slice(0, 2 * 1024 * 1024) : safe.text
        });
        if (saved) safe.path = saved;
      } catch { /* a missing path only limits engine access */ }
    }
    userMessage = {
      id: randomUUID(), role: 'user', content: text, createdAt: Date.now(), goalRound: Boolean(payload.goalRound),
      attachments: pairs.map((pair) => pair.safe)
    };
    store.append(sessionId, userMessage);
  }

  const assistantMessage = { id: randomUUID(), role: 'assistant', content: '', createdAt: Date.now(), toolCalls: [], parts: [], streaming: true };
  store.append(sessionId, assistantMessage);
  sender.send(CH.EV_ASSISTANT_START, {
    requestId, sessionId, message: assistantMessage, userMessage,
    compaction: compaction?.compacted
      ? { message: compaction.message, removed: compaction.removed, summarized: compaction.summarized, automatic: true, messages: store.get(sessionId)?.messages || [] }
      : null
  });

  const controller = new AbortController();
  inflight.set(requestId, controller);
  sessionInflight.set(requestId, sessionId);
  if (payload?.goalRound) sessionGoalRound.add(requestId);
  const active = settings.get();
  assistantMessage.model = active.model;
  let firstTokenAt = 0;
  const emitRawDelta = (delta) => {
    if (!firstTokenAt) firstTokenAt = Date.now();
    const parts = assistantMessage.parts;
    const last = parts[parts.length - 1];
    if (last && last.type === 'text') last.text += delta;
    else parts.push({ type: 'text', text: delta });
    sender.send(CH.EV_CHUNK, { requestId, sessionId, messageId: assistantMessage.id, delta });
  };
  // Engines without goal tools declare their goal in the first line of the
  // reply; the gate swallows that line before it reaches the UI.
  let markerObjective = null;
  const markerGate = engineHasGoalTools(active) || payload?.goalRound
    ? null
    : createGoalMarkerGate((objective) => { markerObjective = objective; });
  const emitDelta = markerGate
    ? (delta) => { const rest = markerGate.push(delta); if (rest) emitRawDelta(rest); }
    : emitRawDelta;
  const flushMarkerGate = () => {
    const rest = markerGate?.flush();
    if (rest) emitRawDelta(rest);
  };
  const toolIndex = new Map();
  let turnSnapshot = null;

  try {
    // Rebuild the transcript the model sees from stored messages. A completed
    // tool exchange is replayed as the assistant `tool_calls` message plus its
    // `tool` results, so a later turn (or a goal round) can see what tools
    // actually returned instead of only the assistant's narration.
    const expandMessage = (m) => {
      if (m.role === 'assistant' && Array.isArray(m.toolCalls) && m.toolCalls.length) {
        // Replaying a call id twice would make the provider reject the turn.
        const seen = new Set();
        const calls = [];
        for (const call of m.toolCalls) {
          if (!call || !call.id || !call.name || seen.has(call.id)) continue;
          seen.add(call.id);
          calls.push(call);
        }
        if (!calls.length) return [{ role: 'assistant', content: m.content || '', attachments: m.attachments || [] }];
        const entries = [{
          role: 'assistant', content: m.content || '', attachments: m.attachments || [],
          tool_calls: calls.map((call) => ({
            id: call.id, type: 'function',
            function: { name: call.name, arguments: JSON.stringify(call.args || {}) }
          }))
        }];
        for (const call of calls) {
          // Providers reject assistant tool_calls without matching tool results.
          const output = call.output !== undefined ? String(call.output) : 'Tool call was interrupted before completion.';
          entries.push({ role: 'tool', tool_call_id: call.id, content: output });
        }
        return entries;
      }
      return [{ role: m.role, content: m.content || '', attachments: m.attachments || [] }];
    };

    // Track per-goal-round slices of this assistant turn so multi-round
    // continuations interleave each round's output right before its goal prompt
    // instead of shifting earlier rounds after later goal prompts.
    const roundSlices = [];
    const roundCursor = { contentLen: 0, toolCount: 0, goalMessageIds: [] };
    const captureRoundSlice = (goalMsgId) => {
      roundSlices.push({
        goalMsgId,
        message: {
          role: 'assistant',
          content: assistantMessage.content.slice(roundCursor.contentLen),
          toolCalls: assistantMessage.toolCalls.slice(roundCursor.toolCount),
          attachments: []
        }
      });
      roundCursor.contentLen = assistantMessage.content.length;
      roundCursor.toolCount = assistantMessage.toolCalls.length;
    };

    const mapHistory = () => {
      const stored = store.get(sessionId)?.messages.filter((m) => m.id !== assistantMessage.id) || [];
      if (!roundSlices.length) return stored.flatMap(expandMessage);
      const sliceByGoalId = new Map(roundSlices.map((entry) => [entry.goalMsgId, entry.message]));
      const entries = [];
      for (const m of stored) {
        const slice = sliceByGoalId.get(m.id);
        if (slice && (slice.content || slice.toolCalls.length)) {
          entries.push(...expandMessage(slice));
        }
        entries.push(...expandMessage(m));
      }
      return entries;
    };

    let history = mapHistory();
    const askMode = session.mode === 'ask';
    let result;
    let stopReason = null;
    // CLI engines run their own file tools, so the app never sees each write.
    // Snapshot the workspace first so the turn's changes can still be shown and
    // reviewed when it finishes.
    const trackEngineChanges = (active.agentEngine === 'opencode' || active.agentEngine === 'antigravity') && !hostCliEngine(active);
    turnSnapshot = trackEngineChanges && turnWorkspace?.root ? await turnWorkspace.snapshot() : null;
    while (true) {
      const current = store.get(sessionId);
      if (!current) throw Object.assign(new Error('Generation stopped'), { name: 'AbortError' });
      const toolsBefore = assistantMessage.toolCalls.length;
      const engineArgs = {
        sender, sessionId, assistantMessage, requestId, controller, active,
        toolIndex, emitDelta, workspaceService: turnWorkspace
      };
      if (active.agentEngine === 'claude') {
        result = await runClaudeRound(engineArgs);
      } else if (active.agentEngine === 'opencode' || active.agentEngine === 'antigravity') {
        // ACP host mode runs the CLI as an agent whose file, terminal and
        // permission work is handed back to this process (and its MCP tools
        // cover engines that keep their own). OpenCode is hosted only when an
        // OpenCode API key is stored, because its free usage belongs to the CLI
        // running its own loop. The adapters also cover CLIs without `acp`.
        result = hostCliEngine(active)
          ? await runAcpRound({ ...engineArgs, kind: active.agentEngine })
          : (active.agentEngine === 'opencode' ? await runOpenCodeRound(engineArgs) : await runAntigravityRound(engineArgs));
      } else {
        result = await chat.runAgent({
          settings: askMode
            ? { ...active, tools: ['list_files', 'read_file', 'search_files'], goalTools: false }
            : { ...active, isGoalActive: () => { const g = store.get(sessionId)?.goal; return Boolean(g && g.phase === 'active'); } },
          messages: history,
          context: buildContext(current, turnWorkspace),
          signal: controller.signal,
          onDelta: (delta, needsSep) => {
            if (needsSep && assistantMessage.content && !assistantMessage.content.endsWith('\n\n')) {
              const sep = assistantMessage.content.endsWith('\n') ? '\n' : '\n\n';
              assistantMessage.content += sep;
              emitDelta(sep);
            }
            assistantMessage.content += delta;
            emitDelta(delta);
          },
          onReasoning: (delta) => pushReasoning({ sender, sessionId, assistantMessage, requestId, delta }),
          onRetry: (retry) => pushRetry({ sender, sessionId, assistantMessage, requestId, retry }),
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
                record.status = tool.isError ? 'failed' : 'done';
                record.output = tool.output;
                record.finishedAt = Date.now();
                if (record.name === 'write_file' && !tool.isError) {
                  // addChange() replaces earlier entries for the same path, so the
                  // latest change is the one this write produced.
                  const change = [...(store.get(sessionId)?.changes || [])].reverse().find((entry) => entry.path === record.args?.path);
                  if (change) record.diff = {
                    path: change.path, created: Boolean(change.created),
                    before: String(change.before || '').slice(0, 16000), after: String(change.after || '').slice(0, 16000)
                  };
                }
              }
              sender.send(CH.EV_TOOL, { requestId, sessionId, messageId: assistantMessage.id, phase: 'end', tool: record || tool });
            }
          },
          executeTool: (name, args, toolSignal) => {
            if (askMode && (name === 'write_file' || name === 'run_command')) {
              throw new Error('Ask mode is read-only. Switch to Agent mode to edit files or run commands.');
            }
            return executeTool(store.get(sessionId), name, args, { workspaceService: turnWorkspace, signal: toolSignal || controller.signal });
          }
        });
      }
      flushMarkerGate();
      if (markerObjective) {
        // The agent decided the goal; strip its marker line from the stored
        // answer and reconcile the goal like a tool call would.
        assistantMessage.content = stripGoalMarker(assistantMessage.content);
        result.content = stripGoalMarker(String(result.content || ''));
        try {
          const existing = store.get(sessionId)?.goal;
          let goal = null;
          if (!existing || existing.phase === 'complete') {
            goal = store.setGoal(sessionId, {
              objective: markerObjective,
              maxRounds: Math.max(1, Math.min(50, Number(settings.get().maxGoalRounds) || 8))
            });
          } else if (existing.phase === 'paused' || existing.phase === 'blocked') {
            goal = store.updateGoal(sessionId, {
              phase: 'active', blockedReason: null, objective: markerObjective,
              ...(existing.phase === 'blocked' ? { roundsStarted: 0 } : {})
            });
          }
          if (goal) {
            sender.send(CH.EV_GOAL, { sessionId, goal });
            broadcastSessions();
          }
        } catch { /* a goal is optional */ }
        markerObjective = null;
      }
      if (!assistantMessage.content && result.content) assistantMessage.content = result.content;
      const after = store.get(sessionId);
      if (!after) break;
      let goal = after.goal;
      if (goal && goal.phase === 'active' && /(^|\n)\s*GOAL_COMPLETE\b/.test(String(result.content || ''))) {
        goal = store.updateGoal(sessionId, { phase: 'complete', completionSummary: 'Completed by the agent.' });
        sender.send(CH.EV_GOAL, { sessionId, goal });
      }
      if (!goal || goal.phase !== 'active') break;
      if (goal.roundsStarted >= goal.maxRounds) {
        stopReason = 'round-limit: the goal reached its configured limit of ' + goal.maxRounds + ' rounds.';
        break;
      }
      if (result.exhausted) {
        stopReason = 'tool-round-limit: the agent hit the maximum number of tool rounds before the goal was complete.';
        break;
      }
      if (result.doomLoop) {
        stopReason = 'doom-loop: the agent repeated the same failing or identical tool call.';
        break;
      }
      if (!String(result.content || '').trim() && assistantMessage.toolCalls.length === toolsBefore) {
        stopReason = 'no-progress: the agent produced no new text or tool calls in this round.';
        break;
      }
      sessionGoalRound.add(requestId);
      const nextGoal = store.updateGoal(sessionId, { roundsStarted: goal.roundsStarted + 1 });
      sender.send(CH.EV_GOAL, { sessionId, goal: nextGoal });
      broadcastSessions();
      const goalMsg = {
        id: randomUUID(), role: 'user', goalRound: true,
        content: goalRoundPrompt(nextGoal), createdAt: Date.now()
      };
      captureRoundSlice(goalMsg.id);
      store.append(sessionId, goalMsg);
      history = mapHistory();
    }
    if (!store.get(sessionId)) return null;
    if (!assistantMessage.content && result.content) assistantMessage.content = result.content;
    if (result.exhausted) {
      assistantMessage.content += '\n\n_Stopped after the maximum number of tool rounds._';
      assistantMessage.canContinue = true;
    }
    if (result.doomLoop) {
      assistantMessage.content += '\n\n_Stopped because the model repeated the identical tool call multiple times._';
      assistantMessage.canContinue = true;
    }
    if (result.truncated) {
      assistantMessage.content += '\n\n_The model reached the max token limit, so this turn stopped before it finished._';
    }
    // A goal that can no longer receive automatic rounds must not keep showing
    // as active: record why continuation stopped so the UI and the model agree.
    if (stopReason) {
      try {
        const blocked = store.updateGoal(sessionId, { phase: 'blocked', blockedReason: stopReason });
        sender.send(CH.EV_GOAL, { sessionId, goal: blocked });
        broadcastSessions();
      } catch { /* goal changed or cleared mid-turn */ }
    }
    if (result.usage) assistantMessage.usage = result.usage;
    assistantMessage.timing = computeTiming(assistantMessage, firstTokenAt);
    store.updateMessage(sessionId, assistantMessage.id, { content: assistantMessage.content, toolCalls: assistantMessage.toolCalls, parts: assistantMessage.parts, canContinue: Boolean(assistantMessage.canContinue), usage: assistantMessage.usage || null, timing: assistantMessage.timing, streaming: false });
    await recordEngineChanges(sessionId, turnWorkspace, turnSnapshot);
    const fresh = store.get(sessionId);
    sender.send(CH.EV_DONE, { requestId, sessionId, message: assistantMessage, session: fresh, changes: fresh.changes });
    return assistantMessage;
  } catch (err) {
    const aborted = err.name === 'AbortError';
    await recordEngineChanges(sessionId, turnWorkspace, turnSnapshot);
    settleRunningTools({
      toolIndex, sender, requestId, sessionId, messageId: assistantMessage.id,
      status: 'failed',
      fallbackOutput: aborted ? 'Interrupted by user.' : ('Tool failed: ' + (err.message || 'error'))
    });
    assistantMessage.error = aborted ? 'Generation stopped' : err.message;
    if (aborted) assistantMessage.canContinue = true;
    assistantMessage.timing = computeTiming(assistantMessage, firstTokenAt);
    if (store.get(sessionId)) {
      try {
        store.updateMessage(sessionId, assistantMessage.id, {
          content: assistantMessage.content, toolCalls: assistantMessage.toolCalls, parts: assistantMessage.parts, error: assistantMessage.error, canContinue: Boolean(assistantMessage.canContinue), timing: assistantMessage.timing, streaming: false
        });
      } catch { /* message or session removed during abort */ }
    }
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
    sessionGoalRound.delete(requestId);
  }
}

/**
 * Whether a CLI engine should run as an ACP agent hosted by this app. Both
 * OpenCode and Antigravity stream live thinking, running tool starts, and
 * incremental output over ACP using the local CLI's own configured auth.
 */
function hostCliEngine(active) {
  return active.acpHost !== false;
}

/**
 * Whether the engine can call this app's goal tools. The local engine and
 * ACP-hosted CLIs get them through the tool set / MCP bridge; the plain CLI
 * adapters and the Claude SDK engine do not, so they declare a goal marker
 * in their reply instead.
 */
function engineHasGoalTools(active) {
  if (active.agentEngine === 'local') return true;
  if (active.agentEngine === 'opencode' || active.agentEngine === 'antigravity') return hostCliEngine(active);
  return false;
}

/**
 * Record the files a CLI engine changed during a turn. The engine executes its
 * own write/edit tools, so the app diffs the workspace against the snapshot it
 * took when the turn started and stores the result like an app-executed write.
 */
async function recordEngineChanges(sessionId, workspaceService, snapshot) {
  if (!snapshot || !workspaceService) return [];
  try {
    const changes = await workspaceService.diffSince(snapshot);
    for (const change of changes) store.addChange(sessionId, { ...change, source: 'engine' });
    if (changes.length) broadcastSessions();
    return changes;
  } catch { return []; }
}

/** Credentials passed to a CLI so OpenCode can authenticate as this app's user. */
function opencodeEnv(active) {
  const key = String(active?.opencodeApiKey || '').trim();
  return key ? { OPENCODE_API_KEY: key } : {};
}

/**
 * Environment for agent-owned processes: engine credentials plus the stored
 * secrets (links, passwords, tokens) the user keeps out of the transcript.
 */
function agentEnv(active) {
  return { ...opencodeEnv(active), ...(active?.secrets || {}) };
}

// ---- ACP host mode ------------------------------------------------------
// The CLI runs as an ACP agent; these handlers keep file, terminal and
// permission effects inside this process, using the same workspace guards,
// permission gates and change tracking as the built-in engine.

function workspaceRelative(absolute, workspaceService = workspace) {
  if (!workspaceService?.root) throw new Error('No workspace is open');
  const root = workspaceService.root;
  const resolved = path.resolve(String(absolute || ''));
  const withSep = root.endsWith(path.sep) ? root : root + path.sep;
  if (resolved !== root && !resolved.startsWith(withSep)) {
    throw new Error('The agent asked for a path outside the workspace: ' + resolved);
  }
  return path.relative(root, resolved);
}

async function acpReadTextFile({ path: file, line, limit }, workspaceService = workspace) {
  if (!settings.get().permissions.read) throw new Error('Reading the project is disabled in Access permissions.');
  const fileData = await workspaceService.read(workspaceRelative(file, workspaceService));
  const count = Number(limit);
  if (!line && !count) return fileData.content;
  const lines = fileData.content.split('\n');
  const start = Math.max(0, (Number(line) || 1) - 1);
  return lines.slice(start, count > 0 ? start + count : lines.length).join('\n');
}

async function acpWriteTextFile(sessionId, { path: file, content }, workspaceService = workspace) {
  if (!settings.get().permissions.write) throw new Error('Editing files is disabled in Access permissions.');
  const rel = workspaceRelative(file, workspaceService);
  const text = String(content ?? '');
  if (Buffer.byteLength(text, 'utf8') > 2 * 1024 * 1024) throw new Error('File exceeds the 2 MB write limit');
  let before = '';
  let created = false;
  try { before = (await workspaceService.read(rel)).content; } catch { created = true; }
  await workspaceService.write(rel, text);
  store.addChange(sessionId, { path: rel, before, after: text, created, source: 'acp' });
  send(CH.EV_WORKSPACE, { ...workspaceService.info(), changedPath: rel });
  return {};
}

const MAX_LIVE_ACP_TERMINALS = 16;
const MAX_TOTAL_ACP_TERMINALS = 64;

function acpCreateTerminal({ command, args, cwd, env, outputByteLimit }, { sessionId = null, workspaceService = workspace, turnTerminals = null } = {}) {
  if (!settings.get().permissions.commands) throw new Error('Command permission is disabled. Enable it in the composer Access menu.');
  if (!workspaceService?.root) throw new Error('No project is open.');
  const liveCount = [...acpTerminals.values()].filter((t) => !t.exit).length;
  if (liveCount >= MAX_LIVE_ACP_TERMINALS) throw new Error('Too many concurrent ACP terminals (' + MAX_LIVE_ACP_TERMINALS + ').');
  if (acpTerminals.size >= MAX_TOTAL_ACP_TERMINALS) {
    for (const [oldId, old] of acpTerminals) {
      if (old.exit) acpTerminals.delete(oldId);
      if (acpTerminals.size < MAX_TOTAL_ACP_TERMINALS) break;
    }
    if (acpTerminals.size >= MAX_TOTAL_ACP_TERMINALS) throw new Error('Too many ACP terminals (' + MAX_TOTAL_ACP_TERMINALS + ').');
  }
  const relDir = cwd ? workspaceRelative(cwd, workspaceService) : '';
  const dir = relDir ? workspaceService.absolutePath(relDir) : workspaceService.root;
  const realDir = fs.realpathSync(dir);
  const rootWithSep = workspaceService.root.endsWith(path.sep) ? workspaceService.root : workspaceService.root + path.sep;
  if (realDir !== workspaceService.root && !realDir.startsWith(rootWithSep)) {
    throw new Error('The agent asked for a directory outside the workspace: ' + realDir);
  }
  const baseEnv = { ...process.env };
  for (const key of Object.keys(baseEnv)) {
    if (key.startsWith('LAZYCODER_MCP_')) delete baseEnv[key];
  }
  const extra = Array.isArray(env)
    ? Object.fromEntries(env.filter((entry) => entry && entry.name && !String(entry.name).startsWith('LAZYCODER_MCP_')).map((entry) => [String(entry.name), String(entry.value ?? '')]))
    : {};
  const wrapped = sandboxCommand(
    String(command || ''),
    (Array.isArray(args) ? args : []).map(String),
    projectSandbox(workspaceService.root),
    { enabled: settings.get().sandbox !== false, privateTmp: true }
  );
  const child = spawn(wrapped.command, wrapped.args, {
    cwd: realDir,
    env: { ...baseEnv, ...extra, ...(settings.get().secrets || {}), ...wrapped.env, TERM: 'dumb', CI: '1' },
    stdio: ['ignore', 'pipe', 'pipe'],
    detached: true
  });
  const id = 'acp_' + randomUUID();
  const limit = Math.max(1024, Math.min(Number(outputByteLimit) || 200000, 400000));
  const record = { child, sessionId, output: '', limit, exit: null, waiters: [], killTimer: null };
  const append = (chunk) => {
    record.output += String(chunk);
    if (record.output.length > record.limit) record.output = record.output.slice(-record.limit);
  };
  child.stdout.setEncoding('utf8');
  child.stderr.setEncoding('utf8');
  child.stdout.on('data', append);
  child.stderr.on('data', append);
  child.on('error', (error) => {
    append('\n[' + error.message + ']\n');
    if (!record.exit) {
      record.exit = { exitCode: 1, signal: null };
      for (const waiter of record.waiters.splice(0)) waiter(record.exit);
    }
  });
  child.on('close', (code, signal) => {
    if (record.killTimer) { clearTimeout(record.killTimer); record.killTimer = null; }
    record.exit = { exitCode: code, signal: signal || null };
    for (const waiter of record.waiters.splice(0)) waiter(record.exit);
  });
  acpTerminals.set(id, record);
  turnTerminals?.add(id);
  return { terminalId: id };
}

function getAcpTerminal(terminalId, sessionId = null) {
  const record = acpTerminals.get(String(terminalId));
  if (!record) return null;
  if (sessionId && record.sessionId && record.sessionId !== sessionId) return null;
  return record;
}

function acpTerminalOutput({ terminalId }, sessionId = null) {
  const record = getAcpTerminal(terminalId, sessionId);
  if (!record) throw new Error('Unknown terminal');
  const result = { output: record.output, truncated: false };
  if (record.exit) result.exitStatus = record.exit;
  return result;
}

function killAcpTerminal(record) {
  if (record.exit) return;
  try { process.kill(-record.child.pid, 'SIGTERM'); }
  catch { try { record.child.kill('SIGTERM'); } catch { /* already gone */ } }
  if (!record.killTimer) {
    record.killTimer = setTimeout(() => {
      record.killTimer = null;
      if (record.exit) return;
      try { process.kill(-record.child.pid, 'SIGKILL'); }
      catch { try { record.child.kill('SIGKILL'); } catch { /* already gone */ } }
    }, 800);
    record.killTimer.unref?.();
  }
}

function acpWaitForExit({ terminalId }, sessionId = null) {
  const record = getAcpTerminal(terminalId, sessionId);
  if (!record) return Promise.reject(new Error('Unknown terminal'));
  if (record.exit) return Promise.resolve(record.exit);
  return new Promise((resolve, reject) => {
    const timer = setTimeout(() => {
      killAcpTerminal(record);
      reject(new Error('The command did not exit within 10 minutes.'));
    }, 600000);
    timer.unref?.();
    record.waiters.push((exit) => { clearTimeout(timer); resolve(exit); });
  });
}

function acpKillTerminal({ terminalId }, sessionId = null) {
  const record = getAcpTerminal(terminalId, sessionId);
  if (record) killAcpTerminal(record);
  return {};
}

function acpReleaseTerminal({ terminalId }, sessionId = null) {
  const record = getAcpTerminal(terminalId, sessionId);
  if (!record) return {};
  acpTerminals.delete(String(terminalId));
  killAcpTerminal(record);
  if (!record.exit) {
    record.exit = { exitCode: null, signal: 'SIGTERM' };
    for (const waiter of record.waiters.splice(0)) waiter(record.exit);
  }
  return {};
}

function stopAcpTerminals() {
  for (const id of [...acpTerminals.keys()]) acpReleaseTerminal({ terminalId: id });
}

function pushRetry({ sender, sessionId, assistantMessage, requestId, retry }) {
  if (!retry) return;
  const parts = assistantMessage.parts;
  const entry = {
    type: 'retry',
    attempt: Math.max(1, Number(retry.attempt) || 1),
    message: String(retry.message || 'Retrying request…'),
    ...(Number.isFinite(Number(retry.delayMs)) ? { delayMs: Number(retry.delayMs) } : {}),
    ts: Date.now()
  };
  const last = parts[parts.length - 1];
  if (last && last.type === 'retry' && last.attempt === entry.attempt) {
    Object.assign(last, entry);
  } else {
    parts.push(entry);
  }
  sender.send(CH.EV_RETRY, { requestId, sessionId, messageId: assistantMessage.id, retry: entry });
}

function applyExternalEngineEvent({ event, sender, session, sessionId, sessionField, assistantMessage, requestId, toolIndex, emitDelta, onText, onUsage, onStopReason }) {
  if (event.type === 'session') {
    if (sessionField && session) {
      session[sessionField] = event.sessionId;
      store.save();
    }
  } else if (event.type === 'text') {
    const parts = assistantMessage.parts;
    const prevPart = parts[parts.length - 1];
    // Separate text resumed after a tool call so stored message.content does not
    // jam markdown headings, tables or fences against prior prose.
    if (prevPart && prevPart.type === 'tool' && assistantMessage.content && !assistantMessage.content.endsWith('\n\n')) {
      const sep = assistantMessage.content.endsWith('\n') ? '\n' : '\n\n';
      assistantMessage.content += sep;
      onText?.(sep);
    }
    assistantMessage.content += event.delta;
    onText?.(event.delta);
    emitDelta(event.delta);
  } else if (event.type === 'thinking') {
    pushReasoning({ sender, sessionId, assistantMessage, requestId, delta: event.delta });
  } else if (event.type === 'retry') {
    pushRetry({ sender, sessionId, assistantMessage, requestId, retry: event });
  } else if (event.type === 'tool-start') {
    const record = {
      id: event.id,
      name: event.name,
      ...(event.title ? { title: event.title } : {}),
      args: event.input,
      status: 'running',
      startedAt: Date.now()
    };
    toolIndex.set(event.id, record);
    assistantMessage.toolCalls.push(record);
    assistantMessage.parts.push({ type: 'tool', id: event.id });
    sender.send(CH.EV_TOOL, { requestId, sessionId, messageId: assistantMessage.id, phase: 'start', tool: record });
  } else if (event.type === 'tool-update') {
    const record = toolIndex.get(event.id);
    if (record && record.status === 'running') {
      if (event.name && record.name === 'tool') record.name = event.name;
      if (event.title) record.title = event.title;
      if (event.input && Object.keys(event.input).length) record.args = event.input;
      if (event.outputDelta) record.output = (String(record.output || '') + String(event.outputDelta)).slice(-8000);
      sender.send(CH.EV_TOOL, { requestId, sessionId, messageId: assistantMessage.id, phase: 'start', tool: record });
    }
  } else if (event.type === 'tool-end') {
    const record = toolIndex.get(event.id);
    if (record) {
      record.status = event.isError ? 'failed' : 'done';
      if (event.output !== undefined) record.output = String(event.output).slice(0, 8000);
      if (event.diff) record.diff = event.diff;
      if (event.exitCode !== undefined) record.exitCode = event.exitCode;
      if (event.hostPid) record.hostPid = event.hostPid;
      record.finishedAt = Date.now();
    }
    sender.send(CH.EV_TOOL, {
      requestId,
      sessionId,
      messageId: assistantMessage.id,
      phase: 'end',
      tool: record || { id: event.id, name: 'tool', status: event.isError ? 'failed' : 'done', output: event.output }
    });
  } else if (event.type === 'usage') {
    onUsage?.(event.usage);
  } else if (event.type === 'result') {
    onStopReason?.(event.stopReason);
  } else if (event.type === 'error') {
    throw new Error(event.message);
  }
}

async function runAcpRound({ sender, sessionId, assistantMessage, requestId, controller, active, toolIndex, emitDelta, kind, workspaceService = workspace }) {
  const session = store.get(sessionId);
  const field = kind === 'opencode' ? 'opencodeAcpSessionId' : 'antigravityAcpSessionId';
  const executable = kind === 'opencode' ? resolveOpenCodeExecutable() : resolveAntigravityExecutable();
  const mcpServers = toolBridge ? [toolBridge.mcpServerFor(sessionId, process.execPath)] : [];
  const prompt = buildEnginePrompt(session, { includePrior: !session?.[field] });
  const cwd = workspaceService?.root || process.cwd();
  const turnTerminals = new Set();
  let text = '';
  let stopReason = 'end_turn';

  const handleEvent = (event) => applyExternalEngineEvent({
    event,
    sender,
    session,
    sessionId,
    sessionField: field,
    assistantMessage,
    requestId,
    toolIndex,
    emitDelta,
    onText: (chunk) => { text += chunk; },
    onStopReason: (reason) => { stopReason = reason || stopReason; }
  });

  try {
    for await (const event of acpAgent.run({
      kind,
      prompt,
      cwd,
      executable,
      model: kind === 'opencode' ? active.opencodeModel : active.antigravityModel,
      sessionId: session[field] || null,
      signal: controller.signal,
      mcpServers,
      env: agentEnv(active),
      sandbox: projectSandbox(workspaceService?.root, kind),
      sandboxEnabled: active.sandbox !== false,
      handlers: {
        readTextFile: (params) => acpReadTextFile(params, workspaceService),
        writeTextFile: (params) => acpWriteTextFile(sessionId, params, workspaceService),
        permission: ({ toolCall, options }) => ({ outcome: choosePermissionOption(settings.get().permissions, toolCall, options) }),
        createTerminal: (params) => acpCreateTerminal(params, { sessionId, workspaceService, turnTerminals }),
        terminalOutput: (params) => acpTerminalOutput(params, sessionId),
        waitForExit: (params) => acpWaitForExit(params, sessionId),
        killTerminal: (params) => acpKillTerminal(params, sessionId),
        releaseTerminal: (params) => acpReleaseTerminal(params, sessionId)
      }
    })) {
      handleEvent(event);
    }
  } catch (error) {
    if (error?.code === 'acp_unavailable' && !assistantMessage.content && assistantMessage.toolCalls.length === 0) {
      const legacy = { sender, sessionId, assistantMessage, requestId, controller, active, toolIndex, emitDelta, workspaceService };
      return kind === 'opencode' ? runOpenCodeRound(legacy) : runAntigravityRound(legacy);
    }
    throw error;
  } finally {
    for (const terminalId of turnTerminals) acpReleaseTerminal({ terminalId }, sessionId);
  }

  settleRunningTools({ toolIndex, sender, requestId, sessionId, messageId: assistantMessage.id, status: 'done', fallbackOutput: '' });
  return { content: text, usage: null, exhausted: false, truncated: stopReason === 'max_tokens' };
}

const wrapSender = (target) => ({
  send: (channel, payload) => {
    try { if (target && !target.isDestroyed?.()) target.send(channel, payload); } catch { /* window closed or reloaded */ }
  }
});

const appSender = { send: (channel, payload) => send(channel, payload) };

/** Whether the configured engine can actually run a turn right now. */
function engineReady(active) {
  const engine = active.agentEngine || 'local';
  if (engine === 'claude') return Boolean(active.claudeApiKey) || Boolean(resolveClaudeExecutable(active.claudePath));
  if (engine === 'opencode') return Boolean(resolveOpenCodeExecutable());
  if (engine === 'antigravity') return Boolean(resolveAntigravityExecutable());
  return Boolean(active.apiKey);
}

let startupResumeAttempted = false;

/**
 * Continue the most recent task whose goal was still active when the app was
 * closed. Runs once per launch; a failure pauses the goal so it does not retry
 * on every start.
 */
async function resumeActiveGoal() {
  if (startupResumeAttempted) return null;
  startupResumeAttempted = true;
  const session = store.resumeCandidate();
  if (!session) return null;
  const active = settings.get();
  if (!engineReady(active)) return null;
  try {
    // The resumed turn is one continuation round, so count it before it runs;
    // otherwise it would silently exceed the configured round cap.
    const goal = store.updateGoal(session.id, {
      roundsStarted: Math.min(session.goal.roundsStarted + 1, session.goal.maxRounds)
    });
    send(CH.EV_GOAL, { sessionId: session.id, goal });
    return await runChat({
      sender: appSender,
      payload: { sessionId: session.id, content: goalRoundPrompt(goal), goalRound: true }
    });
  } catch (err) {
    try {
      const goal = store.updateGoal(session.id, { phase: 'paused' });
      send(CH.EV_GOAL, { sessionId: session.id, goal });
      broadcastSessions();
    } catch { /* goal cleared meanwhile */ }
    return null;
  }
}

async function runOpenCodeRound({ sender, sessionId, assistantMessage, requestId, controller, active, toolIndex, emitDelta, workspaceService = workspace }) {
  const session = store.get(sessionId);
  const prompt = buildEnginePrompt(session, { includePrior: !session?.opencodeSessionId, goalInstruction: !engineHasGoalTools(active) });
  const cwd = workspaceService?.root || process.cwd();
  const permissions = active.permissions || {};
  const autoApprove = Boolean(permissions.write && permissions.commands);
  let text = '';
  let usage = null;
  for await (const event of opencodeAgent.run({
    prompt,
    cwd,
    model: active.opencodeModel,
    sessionId: session.opencodeSessionId || null,
    autoApprove,
    env: agentEnv(active),
    sandbox: projectSandbox(workspaceService?.root, 'opencode'),
    sandboxEnabled: active.sandbox !== false,
    signal: controller.signal
  })) {
    applyExternalEngineEvent({
      event,
      sender,
      session,
      sessionId,
      sessionField: 'opencodeSessionId',
      assistantMessage,
      requestId,
      toolIndex,
      emitDelta,
      onText: (chunk) => { text += chunk; },
      onUsage: (partUsage) => { usage = mergeUsage(usage, partUsage); }
    });
  }
  settleRunningTools({ toolIndex, sender, requestId, sessionId, messageId: assistantMessage.id, status: 'done', fallbackOutput: '' });
  if (usage) assistantMessage.usage = usage;
  return { content: text, usage, exhausted: false };
}

async function runAntigravityRound({ sender, sessionId, assistantMessage, requestId, controller, active, toolIndex, emitDelta, workspaceService = workspace }) {
  const session = store.get(sessionId);
  const prompt = buildEnginePrompt(session, { includePrior: !session?.antigravitySessionId, goalInstruction: !engineHasGoalTools(active) });
  const cwd = workspaceService?.root || process.cwd();
  const permissions = active.permissions || {};
  const autoApprove = Boolean(permissions.write && permissions.commands);
  let text = '';
  let usage = null;
  for await (const event of antigravityAgent.run({
    prompt,
    cwd,
    model: active.antigravityModel,
    sessionId: session.antigravitySessionId || null,
    autoApprove,
    env: agentEnv(active),
    sandbox: projectSandbox(workspaceService?.root, 'antigravity'),
    sandboxEnabled: active.sandbox !== false,
    signal: controller.signal
  })) {
    applyExternalEngineEvent({
      event,
      sender,
      session,
      sessionId,
      sessionField: 'antigravitySessionId',
      assistantMessage,
      requestId,
      toolIndex,
      emitDelta,
      onText: (chunk) => { text += chunk; },
      onUsage: (partUsage) => { usage = mergeUsage(usage, partUsage); }
    });
  }
  settleRunningTools({ toolIndex, sender, requestId, sessionId, messageId: assistantMessage.id, status: 'done', fallbackOutput: '' });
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

async function runClaudeRound({ sender, sessionId, assistantMessage, requestId, controller, active, toolIndex, emitDelta, workspaceService = workspace }) {
  const session = store.get(sessionId);
  const prompt = buildEnginePrompt(session, { includePrior: !session?.claudeSessionId, goalInstruction: !engineHasGoalTools(active) });
  const turnRoot = workspaceService?.root || null;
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
        const rel = turnRoot ? path.relative(turnRoot, entry.path) : '';
        if (turnRoot && rel && !rel.startsWith('..') && !path.isAbsolute(rel)) {
          store.addChange(sessionId, { path: rel, before: entry.content, after, created: Boolean(entry.created), source: 'claude' });
          send(CH.EV_WORKSPACE, { ...workspaceService.info(), changedPath: rel });
        }
        return {};
      }]
    }]
  };
  let text = '';
  let usage = null;
  for await (const event of claudeAgent.run({
    prompt,
    cwd: turnRoot || process.cwd(),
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
  settleRunningTools({ toolIndex, sender, requestId, sessionId, messageId: assistantMessage.id, status: 'done', fallbackOutput: '' });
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
    if (cached && Date.now() - cached.at < (cached.ttl ?? ttl)) return { [kind]: cached.value };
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
    // Cache empty results only briefly so a cold network error does not lock out model discovery.
    detectedModelsCache = { ...(detectedModelsCache || {}), [kind]: { at: Date.now(), value: models, ttl: models.length ? ttl : 10_000 } };
    return { [kind]: models };
  });
  ipcMain.handle(CH.USAGE_SUMMARY, (_e, options) => {
    const { days, force } = options || {};
    return usage.summary({ days: Number(days) || 1, force: Boolean(force) });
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
    if (target === workspace.root) throw new Error('Cannot delete the workspace root');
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
    const target = await workspace.existingPath(rel);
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
    store.remove(id);
    void attachments?.remove(id);
    toolBridge?.revokeSession(id);
    for (const [requestId, controller] of inflight) {
      if (sessionInflight.get(requestId) === id) controller.abort();
    }
    broadcastSessions();
    return true;
  });
  ipcMain.handle(CH.SESSION_RENAME, (_e, { id, title }) => { const session = store.rename(id, title); broadcastSessions(); return session; });
  ipcMain.handle(CH.SESSION_UPDATE, (_e, { id, patch }) => { const session = store.update(id, patch || {}); broadcastSessions(); return session; });
  ipcMain.handle(CH.SESSION_CLEAR, (_e, id) => {
    if (sessionIsRunning(id)) throw new Error('Stop the running response before clearing this task.');
    toolBridge?.revokeSession(id);
    const session = store.clear(id);
    broadcastSessions();
    return session;
  });

  ipcMain.handle(CH.CHAT_ABORT, (_e, requestId) => {
    const controller = inflight.get(requestId);
    if (!controller) return false;
    controller.abort();
    return true;
  });
  ipcMain.handle(CH.CHAT_SEND, (event, payload) => runChat({ sender: wrapSender(event.sender), payload }));
  ipcMain.handle(CH.CHAT_COMPACT, async (_e, { sessionId } = {}) => compactSession(sessionId, { automatic: false }));

  ipcMain.handle(CH.CHAT_RETRY, (event, payload) => {
    const session = store.get(payload?.sessionId);
    if (!session) throw new Error('Task not found');
    if (sessionIsRunning(session.id)) throw new Error('Stop the running response before retrying this task.');
    const user = [...session.messages].reverse().find((m) => m.role === 'user' && !m.goalRound)
      || [...session.messages].reverse().find((m) => m.role === 'user');
    if (!user) throw new Error('No message to retry');
    const index = session.messages.findIndex((m) => m.id === user.id);
    session.messages = session.messages.slice(0, index + 1);
    // A retry after a failed or interrupted turn must not resume the engine
    // session that got stuck; the transcript is sent as context instead.
    resetEngineSessions(session);
    store.save();
    return runChat({ sender: wrapSender(event.sender), payload: { ...payload, content: user.content, attachments: user.attachments }, existingUserId: user.id });
  });

  ipcMain.handle(CH.GOAL_SET, (_e, { sessionId, objective, maxRounds } = {}) => {
    const goal = store.setGoal(sessionId, { objective, maxRounds: maxRounds || settings.get().maxGoalRounds || 8 });
    send(CH.EV_GOAL, { sessionId, goal });
    broadcastSessions();
    return goal;
  });
  ipcMain.handle(CH.GOAL_UPDATE, (_e, { sessionId, patch } = {}) => {
    const goal = store.updateGoal(sessionId, patch || {});
    if (goal.phase === 'paused' || goal.phase === 'blocked') {
      for (const [requestId, runningSessionId] of sessionInflight) {
        if (runningSessionId === sessionId && sessionGoalRound.has(requestId)) {
          inflight.get(requestId)?.abort();
        }
      }
    }
    send(CH.EV_GOAL, { sessionId, goal });
    broadcastSessions();
    return goal;
  });
  ipcMain.handle(CH.GOAL_CLEAR, (_e, sessionId) => {
    for (const [requestId, runningSessionId] of sessionInflight) {
      if (runningSessionId === sessionId && sessionGoalRound.has(requestId)) {
        inflight.get(requestId)?.abort();
      }
    }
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
    const child = spawn(editor.executable, [projectRoot], { detached: true, stdio: 'ignore' });
    child.unref();
    return true;
  });
  // Stops a background terminal the agent left running. A plain pid kills that
  // process tree; a { pid, command, workspace } target is first resolved to
  // live processes whose working directory is inside the session workspace.
  ipcMain.handle(CH.APP_STOP_PROCESS, (_e, target) => target && typeof target === 'object'
    ? { stopped: stopBackgroundCommand(target) }
    : { stopped: stopProcessTree(Number(target)) });
  // Which listed background terminals still have a live process. `supported`
  // is false where there is no /proc, so the UI keeps the entries instead of
  // hiding every one of them.
  ipcMain.handle(CH.DOCKER_LIST, () => docker.list());
  ipcMain.handle(CH.DOCKER_ACTION, (_e, payload) => docker.action(payload || {}));
  ipcMain.handle(CH.DOCKER_LOGS, (_e, payload) => docker.logs(payload || {}));
  ipcMain.handle(CH.UPDATE_CHECK, () => updater?.check() || null);
  ipcMain.handle(CH.UPDATE_DOWNLOAD, () => updater?.download() || null);
  ipcMain.handle(CH.UPDATE_INSTALL, () => updater?.install() || { ok: false, error: 'Updates are not configured.' });
  ipcMain.handle(CH.UPDATE_DISMISS, () => Boolean(updater?.dismiss()));
  ipcMain.handle(CH.APP_BACKGROUND_STATUS, (_e, payload = {}) => {
    if (process.platform !== 'linux') return { supported: false, alive: [] };
    const workspaceRoot = String(payload?.workspace || workspace.root || '');
    const entries = Array.isArray(payload?.entries) ? payload.entries.slice(0, 40) : [];
    const alive = [];
    for (const entry of entries) {
      if ((!entry?.pid && !entry?.command) || !workspaceRoot) continue;
      try {
        if (findBackgroundTargets({ pid: entry.pid || null, command: entry.command || '', workspaceRoot }).length) alive.push(String(entry.key));
      } catch { /* treat as gone */ }
    }
    return { supported: true, alive };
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

  ipcMain.on(CH.PREVIEW_RPC_RES, (_e, payload) => {
    const pending = payload?.id ? pendingPreviewRpcs.get(payload.id) : null;
    if (!pending) return;
    pendingPreviewRpcs.delete(payload.id);
    if (payload.error) pending.reject(new Error(String(payload.error)));
    else pending.resolve(payload.result);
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

/**
 * Install a downloaded update. The .deb goes through pkexec (the desktop asks
 * for the admin password) and the app restarts when it succeeds; other formats
 * are handed to the desktop to open.
 */
async function installUpdate({ path: filePath, format } = {}) {
  if (!filePath || !fs.existsSync(filePath)) return { ok: false, error: 'The installer file is missing.' };
  if (format === 'deb' && app.isPackaged) {
    return await new Promise((resolve) => {
      const child = spawn('pkexec', ['dpkg', '-i', filePath], { stdio: 'ignore' });
      child.on('error', () => resolve({ ok: false, error: 'Could not start the package installer.' }));
      child.on('exit', (code) => {
        if (code !== 0) { resolve({ ok: false, error: 'The package installer did not finish (code ' + code + ').' }); return; }
        app.relaunch();
        app.exit(0);
        resolve({ ok: true, restarted: true });
      });
    });
  }
  const opened = await shell.openPath(filePath);
  if (opened) return { ok: false, error: opened };
  return { ok: true, opened: true };
}

async function bootstrap() {
  migrateLegacyUserData();
  armGpuFallback();
  settings = new SettingsService(userDir(), secret);
  workspace = new WorkspaceService();
  if (cliWorkspace) {
    try { workspace.setRoot(cliWorkspace); } catch { /* error surfaced in window */ }
  }
  store = new ConversationStore(userDir());
  automations = new AutomationStore(userDir());
  usage = new UsageService({ store, appRoot: ROOT });
  attachments = new AttachmentStore(path.join(userDir(), 'attachments'));
  void attachments.prune();
  updater = new Updater({
    currentVersion: app.getVersion(),
    manifestUrl: process.env.LAZYCODER_UPDATE_URL || 'https://lazychatapp.lazyconverter.space/updates/manifest.json',
    stateDir: userDir(),
    onState: (state) => send(CH.EV_UPDATE, state),
    install: (file) => installUpdate(file),
    log: (message) => console.error('[updater] ' + message)
  });
  updater.start();
  terminal.onData = (payload) => send(CH.EV_TERMINAL_DATA, payload);
  terminal.onExit = (payload) => send(CH.EV_TERMINAL_EXIT, payload);
  try {
    toolBridge = await startToolBridge({
      userDataDir: userDir(),
      tools: mcpToolDefinitions([...AGENT_TOOLS, ...PREVIEW_TOOLS, ...GOAL_MANAGE_TOOLS, GOAL_TOOL]),
      executeTool: (sessionId, name, args) => {
        const session = store.get(sessionId);
        if (!session) throw new Error('Task not found.');
        if (session.mode === 'ask' && (name === 'write_file' || name === 'run_command')) {
          throw new Error('Ask mode is read-only. Switch to Agent mode to edit files or run commands.');
        }
        const scopedWorkspace = session.workspace ? new WorkspaceService(session.workspace) : workspace;
        return executeTool(session, name, args, {
          workspaceService: scopedWorkspace,
          signal: sessionAbortSignal(sessionId)
        });
      }
    });
  } catch {
    toolBridge = null;
  }
  registerIpc();
  buildMenu();
  createWindow();
}

const gotLock = process.env.LAZYCODER_USER_DATA ? true : app.requestSingleInstanceLock();
if (!gotLock) {
  app.quit();
} else {
  app.on('second-instance', () => {
    if (win) { if (win.isMinimized()) win.restore(); win.focus(); }
  });
  app.whenReady().then(bootstrap);
  app.on('child-process-gone', (_event, details) => {
    if (details?.type === 'GPU' && details.reason !== 'clean-exit') armGpuFallback();
  });
  app.on('window-all-closed', () => {
    for (const [id, pending] of pendingPreviewRpcs) {
      pendingPreviewRpcs.delete(id);
      pending.reject(new Error('Window closed'));
    }
    if (process.platform !== 'darwin') app.quit();
  });
  app.on('will-quit', () => { try { toolBridge?.stop(); } catch { /* already stopped */ } });
  app.on('activate', () => { if (BrowserWindow.getAllWindows().length === 0) createWindow(); });
}
