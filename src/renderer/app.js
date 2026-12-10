import { icon, hydrateIcons } from './icons.js';
import { $, $$, escapeHtml, formatTokens, formatExactTokens, debounce, relativeTime, basename, dirname, openPopover, closePopover, menuHtml, wireMenu, windowControls } from './ui.js';
import { openModal, closeModal, confirmDialog, promptDialog } from './modal.js';
import { Composer } from './composer.js';import { openSettings } from './settings.js';
import { CommandPalette } from './palette.js';
import { FileExplorer } from './explorer.js';
import { toast } from './toasts.js';
import { renderThread, updateAssistantStream, finalizeStream, threadEmpty } from './thread.js';
import { renderMarkdown } from './markdown.js';
import { EditorPanel } from './editor.js';
import { TerminalPanel } from './terminal-panel.js';
import { backgroundEntries } from './background.js';
import { BrowserPreview } from './preview.js';
import { AutomationsUI } from './automations-ui.js';
import { UsageDashboard } from './usage.js';
const MODE_LABELS = { agent: 'Agent', ask: 'Ask' };
const SUGGESTIONS = [
  { icon: 'sparkle', title: 'Explain this codebase', prompt: 'Give me a guided tour of this project. What are the main modules, how do they fit together, and where should I start reading?' },
  { icon: 'bug', title: 'Find and fix a bug', prompt: 'Look through the project for a likely bug or rough edge, explain the root cause, and make a focused fix with a diff.' },
  { icon: 'code', title: 'Add a feature', prompt: 'Add a small, useful feature to this project. Keep the change focused, follow the existing style, and explain what you changed.' },
  { icon: 'list', title: 'Review my changes', prompt: 'Review the current working tree. Summarise the changes, flag risks, and suggest concrete improvements.' }
];

function modeLabel(mode) { return MODE_LABELS[mode] || 'Agent'; }

function titleFrom(text) {
  const clean = String(text || '').replace(/\s+/g, ' ').trim();
  return clean.length > 58 ? clean.slice(0, 57).trimEnd() + '…' : (clean || 'New task');
}

function initials(name) {
  const clean = String(name || 'Local user').trim();
  return clean.slice(0, 1).toUpperCase() || 'L';
}

class App {
  constructor() {
    this.settings = {};
    this.sessions = [];
    this.archived = [];
    this.activeSession = null;
    this.workspaceInfo = null;
    this.view = 'tasks';
    // One running turn per task: streams are keyed by request id and
    // this.stream always points at the active task's stream.
    this.streams = new Map();
    this.queued = new Map();
    this.stream = null;
    this.busy = false;
    this.requestId = null;
    this.notices = [];
    this.showAllTasks = false;
    this.collapsedProjects = new Set();
    this.info = null;
    this.paletteOpen = false;
    this.explorer = null;
    this.editor = null;
    this.terminal = null;
    this.preview = null;
    this.usage = null;
    this.navHistory = [{ view: 'home' }];
    this.navSuppress = false;
    this.lastEditable = null;
    this.dismissedBackground = new Set();
  }

  streamsFor(sessionId) { return [...this.streams.values()].filter((stream) => stream.sessionId === sessionId); }
  sessionRunning(sessionId) { return this.streamsFor(sessionId).length > 0; }
  activeStream() { return this.activeSession ? this.streamsFor(this.activeSession.id)[0] || null : null; }
  syncActiveStream() {
    this.stream = this.activeStream();
    this.busy = Boolean(this.stream);
    this.requestId = this.stream?.requestId || null;
  }

  async init() {
    this.cacheDom();
    windowControls();
    hydrateIcons();
    this.dom.context.classList.add('is-hidden');
    this.bindStatic();
    this.bindBridgeEvents();
    let settings = null;
    let listing = null;
    let workspace = null;
    let info = null;
    try { settings = await window.qoder.settings.get(); } catch { settings = {}; }
    try { listing = await window.qoder.sessions.list(); } catch { listing = { sessions: [], archived: [] }; }
    try { workspace = await window.qoder.workspace.info(); } catch { workspace = null; }
    try { info = await window.qoder.app.info(); } catch { info = null; }
    this.settings = settings || {};
    this.sessions = listing?.sessions || [];
    this.archived = listing?.archived || [];
    this.workspaceInfo = workspace || null;
    this.info = info || null;
    this.applySettings(this.settings);
    this.setupComposers();
    this.setupExplorer();
    this.setupEditor();
    this.setupTerminal();
    this.setupPreview();
    this.setupAutomations();
    this.setupPalette();
    this.setupUsage();
    this.refreshSessions();
    this.applyWorkspace(this.workspaceInfo, false);
    this.updateStatus();
    this.updateHomeCopy();
    void this.automations.load();
    this.paintNotifications();
    setTimeout(() => this.dom.boot.classList.add('done'), 520);
    setTimeout(() => {
      this.dom.boot.classList.add('is-hidden');
      if (this.settings.onboarded) this.showShell();
      else this.showOnboarding();
    }, 940);
    window.addEventListener('keydown', (event) => this.onKeyDown(event));
    window.addEventListener('resize', debounce(() => this.editor?.position(), 120));
    if (this.settings.onboarded) setTimeout(() => { if (this.workspaceInfo) void this.refreshTree({ collapse: true }); }, 1000);
  }

  cacheDom() {
    const ids = ['boot', 'onboarding', 'shell', 'sidebar', 'sidebar-resizer', 'main', 'home', 'task-view', 'thread',
      'home-composer', 'task-composer', 'suggestions', 'pinned-list', 'task-list', 'tasks-empty', 'files-panel',
      'tasks-panel', 'automations-panel', 'file-tree', 'files-empty', 'automation-list', 'automations-empty',
      'context', 'context-tabs', 'context-body', 'context-foot', 'palette', 'palette-input', 'palette-results',
      'modal-root', 'modal', 'toasts', 'popover-root', 'context-menu', 'terminal-panel', 'terminal-output',
      'terminal-input', 'terminal-screen', 'terminal-cwd', 'terminal-prompt', 'preview', 'preview-body',
      'preview-status', 'preview-url', 'preview-form', 'preview-title',
      'update-overlay', 'update-title', 'update-sub', 'update-severity', 'update-notes',
      'update-progress', 'update-progress-fill', 'update-progress-text', 'update-hint', 'update-later', 'update-now'];
    this.dom = {};
    for (const id of ids) this.dom[id.replace(/-([a-z])/g, (_, c) => c.toUpperCase())] = document.getElementById(id);
  }

  bindStatic() {
    $('#nav-back')?.addEventListener('click', () => this.goBack());
    $('#nav-forward')?.addEventListener('click', () => this.goForward());
    for (const button of $$('.menu-btn')) button.addEventListener('click', (event) => this.openAppMenu(button.dataset.menu, event.currentTarget));
    document.addEventListener('focusin', (event) => {
      const target = event.target;
      if (target instanceof HTMLElement && (target.matches('input, textarea') || target.isContentEditable)) this.lastEditable = target;
    });
    document.addEventListener('keydown', (event) => { if (event.key === 'Escape') closePopover(); });
    document.addEventListener('mousedown', (event) => {
      if (!(event.target instanceof Element) || event.target.closest('.menubar') || event.target.closest('.popover')) return;
      for (const button of $$('.menu-btn.open')) button.classList.remove('open');
    }, true);
    $('#dock-palette')?.addEventListener('click', () => this.showPalette());
    $('#btn-sidebar')?.addEventListener('click', () => this.toggleSidebar());
    $('#btn-notifications')?.addEventListener('click', (event) => this.openNotifications(event.currentTarget));
    $('#new-task')?.addEventListener('click', () => this.newTask());
    $('#dock-home')?.addEventListener('click', () => this.showHome());
    $('#view-all')?.addEventListener('click', () => { this.showAllTasks = !this.showAllTasks; this.renderTaskLists(); });
    $('#side-search')?.addEventListener('click', () => this.showPalette());
    $('#side-automations')?.addEventListener('click', () => this.toggleSidebarView('automations'));
    // The sidebar project name opens an in-app switcher; a native folder
    // dialog is only opened from its explicit "Open folder…" entry.
    $('#workspace-switch')?.addEventListener('click', (event) => this.openProjectSwitcher(event.currentTarget));
    $('#home-project')?.addEventListener('click', (event) => this.openProjectMenu(event.currentTarget));
    $('#home-model')?.addEventListener('click', () => this.openAppSettings('models'));
    $('#usage-card')?.addEventListener('click', () => this.openAppSettings('models'));
    $('#profile-row')?.addEventListener('click', (event) => this.openProfileMenu(event.currentTarget));
    $('#dock-profile')?.addEventListener('click', (event) => this.openProfileMenu(event.currentTarget));
    $('#files-open')?.addEventListener('click', () => void this.openProject());
    this.dom.thread?.addEventListener('scroll', () => this.updateThreadJump(), { passive: true });
    $('#thread-jump')?.addEventListener('click', () => this.dom.thread?.scrollTo({ top: this.dom.thread.scrollHeight, behavior: 'smooth' }));
    $('#file-refresh')?.addEventListener('click', () => void this.refreshTree({ collapse: false }));
    $('#task-back')?.addEventListener('click', () => this.showHome());
    $('#task-pin')?.addEventListener('click', () => void this.togglePin());
    $('#task-goal')?.addEventListener('click', () => this.editGoal());
    $('#update-now')?.addEventListener('click', () => this.updateAction());
    $('#update-later')?.addEventListener('click', () => {
      window.qoder.update?.dismiss();
      this.dom.updateOverlay?.classList.add('is-hidden');
    });
    $('#goal-edit')?.addEventListener('click', () => this.editGoal());
    $('#goal-toggle')?.addEventListener('click', () => void this.toggleGoal());
    $('#goal-clear')?.addEventListener('click', () => void this.clearGoal());
    $('#background-bar')?.addEventListener('click', (event) => {
      const item = event.target.closest('[data-bg-key]');
      if (!item) return;
      const key = item.dataset.bgKey;
      const entry = (this.backgroundItems || []).find((candidate) => candidate.key === key);
      if (event.target.closest('[data-bg-kill]')) {
        if (entry?.kind === 'terminal') void this.stopBackground(key);
        else void this.stopBackgroundProcess(key, entry);
        return;
      }
      if (event.target.closest('[data-bg-dismiss]')) {
        this.dismissedBackground.add(key);
        this.renderBackground();
        return;
      }
      this.openBackground(key);
    });
    $('#task-menu')?.addEventListener('click', (event) => this.openTaskMenu(this.activeSession?.id, event.currentTarget));
    $('#task-files')?.addEventListener('click', () => this.toggleSidebarView('files'));
    $('#task-attach')?.addEventListener('click', () => this.taskComposer?.chooseFiles());
    $('#task-preview')?.addEventListener('click', () => this.preview?.toggle());
    $('#project-chip')?.addEventListener('click', (event) => this.openProjectMenu(event.currentTarget));
    $('#context-toggle')?.addEventListener('click', () => this.toggleContextPanel());
    $('#task-docker')?.addEventListener('click', () => this.openDockerPanel());
    $('#context-rail')?.addEventListener('click', (event) => this.openContextPopover(event.currentTarget));
    $('#context-rail')?.addEventListener('keydown', (event) => {
      if (event.key === 'Enter' || event.key === ' ') { event.preventDefault(); this.openContextPopover(event.currentTarget); }
    });
    $('#context-close')?.addEventListener('click', () => this.editor.hide());
    $('#context-split')?.addEventListener('click', () => this.editor.split());
    $('#status-changes')?.addEventListener('click', (event) => this.openChangesPopover(event.currentTarget));
    $('#status-branch')?.addEventListener('click', (event) => this.showBranchInfo(event.currentTarget));
    $('#status-workspace')?.addEventListener('click', (event) => this.openProjectMenu(event.currentTarget));
    $('#status-connection')?.addEventListener('click', () => this.openAppSettings('models'));
    $('#status-meter')?.addEventListener('click', () => this.openUsage());
    $('#automation-new')?.addEventListener('click', () => this.automations.openEditor(null));
    $('#automation-first')?.addEventListener('click', () => this.automations.openEditor(null));
    $('#ob-signin')?.addEventListener('click', () => this.openSignInNotice());
    $('#ob-feedback')?.addEventListener('click', () => this.openSignInNotice());
    $('#ob-network')?.addEventListener('click', () => this.openAppSettings('models'));
    $('#signin-connect')?.addEventListener('click', () => { this.closeSignInNotice(); this.openAppSettings('models'); });
    $('#signin-continue')?.addEventListener('click', () => { this.closeSignInNotice(); void this.finishOnboarding(); });
    $('#signin-notice')?.addEventListener('click', (event) => { if (event.target === event.currentTarget) this.closeSignInNotice(); });
    document.addEventListener('keydown', (event) => { if (event.key === 'Escape') this.closeSignInNotice(); });
    $('#modal-root')?.querySelector('[data-close-modal]')?.addEventListener('click', () => closeModal());
    for (const button of $$('[data-view]')) {
      button.addEventListener('click', () => this.toggleSidebarView(button.dataset.view));
    }
    window.addEventListener('qoder:toast', (event) => {
      const detail = event.detail || {};
      toast(detail.message || 'Something happened', detail.type || 'info');
    });
    this.bindResizer();
  }

  bindResizer() {
    const handle = this.dom.sidebarResizer;
    if (!handle) return;
    let startX = 0;
    let startWidth = 0;
    let dragging = false;
    const move = (event) => {
      if (!dragging) return;
      const width = Math.max(208, Math.min(420, startWidth + event.clientX - startX));
      document.documentElement.style.setProperty('--sidebar-width', width + 'px');
    };
    const up = async () => {
      if (!dragging) return;
      dragging = false;
      document.body.classList.remove('resizing');
      window.removeEventListener('pointermove', move);
      window.removeEventListener('pointerup', up);
      const width = parseInt(getComputedStyle(document.documentElement).getPropertyValue('--sidebar-width'), 10) || 244;
      try {
        const next = await window.qoder.settings.update({ sidebarWidth: width });
        this.settings = { ...this.settings, ...next };
      } catch { /* size is cosmetic */ }
    };
    handle.addEventListener('pointerdown', (event) => {
      dragging = true;
      startX = event.clientX;
      startWidth = this.dom.sidebar.getBoundingClientRect().width;
      document.body.classList.add('resizing');
      window.addEventListener('pointermove', move);
      window.addEventListener('pointerup', up);
      event.preventDefault();
    });
  }

  bindBridgeEvents() {
    window.qoder.chat.onAssistantStart((payload) => this.onAssistantStart(payload));
    window.qoder.chat.onChunk((payload) => this.onChunk(payload));
    window.qoder.chat.onReasoning((payload) => this.onReasoning(payload));
    window.qoder.chat.onTool((payload) => this.onTool(payload));
    window.qoder.chat.onRetry?.((payload) => this.onRetry(payload));
    window.qoder.chat.onDone((payload) => this.onDone(payload));
    window.qoder.chat.onError((payload) => this.onError(payload));
    window.qoder.sessions.onChanged((payload) => this.onSessionsChanged(payload));
    window.qoder.goals?.onChanged((payload) => this.onGoalChanged(payload));
    window.qoder.workspace.onChanged((payload) => this.onWorkspaceChanged(payload));
    window.qoder.window.onMaximized((maximized) => this.paintWindowState(maximized));
    window.qoder.menu.onAction((action) => this.handleMenuAction(action));
    window.qoder.update?.onState((state) => this.onUpdateState(state));
    window.qoder.update?.check().then((state) => { if (state) this.onUpdateState(state); });
  }

  // Update popup: normal updates can be postponed, critical or long-ignored
  // ones are forced and install themselves.
  onUpdateState(state) {
    if (!state) return;
    this.updateState = state;
    const overlay = this.dom.updateOverlay;
    if (!overlay) return;
    const show = !state.postponed && ['available', 'downloading', 'ready', 'installing'].includes(state.status);
    overlay.classList.toggle('is-hidden', !show);
    if (!show) return;
    const forced = Boolean(state.forced);
    overlay.classList.toggle('forced', forced);
    this.dom.updateTitle.textContent = forced ? 'Update required' : 'Update available';
    this.dom.updateSub.textContent = 'LazyCoder ' + (state.currentVersion || '') + ' → ' + (state.latestVersion || '');
    const critical = state.severity === 'critical';
    this.dom.updateSeverity.textContent = critical ? 'Critical' : 'Normal';
    this.dom.updateSeverity.className = 'update-severity ' + (critical ? 'critical' : 'normal');
    if (this.dom.updateNotes.dataset.notes !== (state.notes || '')) {
      this.dom.updateNotes.dataset.notes = state.notes || '';
      this.dom.updateNotes.innerHTML = renderMarkdown(state.notes || 'No release notes were published for this update.');
    }
    const progress = state.progress;
    const active = state.status === 'downloading' || state.status === 'installing';
    this.dom.updateProgress.classList.toggle('is-hidden', !progress && !active);
    const percent = progress?.percent ?? (progress?.total ? Math.round((progress.received / progress.total) * 100) : 0);
    if (this.dom.updateProgressFill) this.dom.updateProgressFill.style.width = percent + '%';
    if (this.dom.updateProgressText) {
      this.dom.updateProgressText.textContent = state.status === 'installing' ? 'Installing the update…'
        : state.status === 'downloading' ? 'Downloading the installer… ' + percent + '%'
        : state.status === 'ready' ? 'The installer is downloaded and verified.'
        : '';
    }
    this.dom.updateHint.textContent = [
      forced
        ? (critical
          ? 'This is a critical update. It downloads and installs automatically - the app restarts when it is done.'
          : 'This update is required before you can keep using the app. It installs automatically.')
        : 'You can keep working and update later.',
      state.error || ''
    ].filter(Boolean).join(' ');
    this.dom.updateLater.classList.toggle('is-hidden', forced);
    this.dom.updateNow.textContent = state.status === 'downloading' ? 'Downloading…'
      : state.status === 'installing' ? 'Installing…'
      : state.status === 'ready' ? 'Restart and install'
      : 'Update now';
    this.dom.updateNow.disabled = active;
  }

  updateAction() {
    const state = this.updateState;
    if (!state) return;
    if (state.status === 'ready') void window.qoder.update.install();
    else if (state.status === 'available' || state.status === 'error') void window.qoder.update.download();
  }

  async editGoal() {
    if (!this.activeSession) return;
    const goal = this.activeSession.goal;
    const objective = await promptDialog({
      title: goal ? 'Edit goal' : 'Set a goal',
      label: 'What should the agent achieve?',
      value: goal?.objective || '',
      confirmLabel: goal ? 'Save goal' : 'Set goal'
    });
    if (!objective) return;
    try {
      if (goal) await window.qoder.goals.update({ sessionId: this.activeSession.id, patch: { objective } });
      else await window.qoder.goals.set({ sessionId: this.activeSession.id, objective });
    } catch (error) { toast(error.message, 'error'); }
  }

  async toggleGoal() {
    const goal = this.activeSession?.goal;
    if (!goal) return;
    try {
      await window.qoder.goals.update({ sessionId: this.activeSession.id, patch: { phase: goal.phase === 'active' ? 'paused' : 'active' } });
    } catch (error) { toast(error.message, 'error'); }
  }

  async clearGoal() {
    if (!this.activeSession) return;
    try { await window.qoder.goals.clear(this.activeSession.id); }
    catch (error) { toast(error.message, 'error'); }
  }

  paintWindowState(maximized) {
    const button = document.querySelector('[data-window-controls] [data-win="maximize"]');
    if (!button) return;
    button.innerHTML = icon(maximized ? 'restore' : 'maximize', 12);
    button.title = maximized ? 'Restore' : 'Maximize';
  }

  setupComposers() {
    const common = {
      getSettings: () => this.settings,
      onSettingsChanged: (next) => { this.settings = { ...this.settings, ...next }; this.applySettings(this.settings); },
      onOpenSettings: (tab) => this.openAppSettings(tab || 'general'),
      onCommand: (id) => void this.runSlashCommand(id),
      onStop: () => this.stopStream()
    };
    this.homeComposer = new Composer({
      ...common,
      mount: this.dom.homeComposer,
      placeholder: 'Describe what you want to build, fix, or understand…',
      onSubmit: (payload) => void this.submitHome(payload)
    });
    this.taskComposer = new Composer({
      ...common,
      mount: this.dom.taskComposer,
      compact: true,
      placeholder: 'Reply, refine the task, or ask a question…',
      onSubmit: (payload) => void this.submitTask(payload)
    });
    this.homeComposer.updateSettings();
    this.taskComposer.updateSettings();
  }

  setupExplorer() {
    this.explorer = new FileExplorer({
      mount: this.dom.fileTree,
      onOpen: (path) => void this.openFile(path),
      onAction: (action, payload) => void this.onFileAction(action, payload)
    });
  }

  setupEditor() {
    this.editor = new EditorPanel({
      dom: { panel: this.dom.context, tabs: this.dom.contextTabs, body: this.dom.contextBody, foot: this.dom.contextFoot, close: $('#context-close'), split: $('#context-split') },
      toast,
      onActiveFile: (path) => {
        this.explorer?.setActive(path);
      },
      onStatus: (kind, value) => {
        if (kind === 'context') {
          this.dom.context.classList.toggle('is-hidden', !value);
          document.body.classList.toggle('context-open', !!value);
          if (!value) { clearTimeout(this.dockerTimer); this.dockerHost = null; }
        }
      }
    });
  }

  setupTerminal() {
    this.terminal = new TerminalPanel({
      dom: {
        panel: this.dom.terminalPanel, output: this.dom.terminalOutput, input: this.dom.terminalInput,
        screen: this.dom.terminalScreen, cwd: this.dom.terminalCwd, prompt: this.dom.terminalPrompt,
        close: $('#terminal-close'), restart: $('#terminal-restart')
      },
      onVisible: (visible) => {
        if (visible) setTimeout(() => this.dom.terminalInput?.focus(), 80);
        this.renderBackground();
      }
    });
  }

  setupPreview() {
    this.preview = new BrowserPreview({
      dom: {
        panel: this.dom.preview, body: this.dom.previewBody, status: this.dom.previewStatus,
        form: this.dom.previewForm, input: this.dom.previewUrl, title: this.dom.previewTitle,
        tabList: $('#preview-tab-list'), newTab: $('#preview-new-tab'), empty: $('#preview-empty'),
        back: $('#preview-back'), forward: $('#preview-forward'), reload: $('#preview-reload'),
        external: $('#preview-external'), close: $('#preview-close')
      },
      onToast: (message) => toast(message, 'error'),
      onVisibleChange: (visible) => {
        if (visible && !this.preview?.activeTab()?.url) setTimeout(() => this.dom.previewUrl?.focus(), 80);
      }
    });
    window.qoder.preview?.onRpc?.(async (req) => {
      if (!req?.id) return;
      try {
        const result = await this.preview.handleRpc(req);
        window.qoder.preview.replyRpc({ id: req.id, result });
      } catch (error) {
        window.qoder.preview.replyRpc({ id: req.id, error: error?.message || String(error) });
      }
    });
    window.addEventListener('beforeunload', () => this.preview?.destroy());
  }

  setupAutomations() {
    this.automations = new AutomationsUI({
      mount: $('#automation-list'),
      emptyEl: $('#automations-empty'),
      onRun: async (item) => {
        try {
          const result = await window.qoder.automations.run(item.id);
          if (result?.session) {
            await this.openSession(result.session.id);
            if (result.prompt) await this.runPrompt({ session: result.session, content: result.prompt, attachments: [], mode: 'agent' });
          }
        } catch (error) { toast(error.message, 'error'); }
      }
    });
  }

  setupPalette() {
    this.palette = new CommandPalette({
      getCommands: () => this.paletteCommands(),
      getDynamic: (query) => this.paletteDynamic(query),
      onClose: () => { this.paletteOpen = false; }
    });
  }

  setupUsage() {
    this.usage = new UsageDashboard({
      root: document.getElementById('usage-overlay'),
      body: document.getElementById('usage-body'),
      onToast: toast
    });
    this.usage.bind();
  }

  openUsage() {
    this.usage?.open();
  }

  paletteCommands() {
    const commands = [
      { id: 'new-task', label: 'New task', hint: 'Start a fresh conversation', icon: 'plus', shortcut: 'Ctrl N', group: 'Tasks', run: () => this.newTask() },
      { id: 'open-project', label: 'Open project folder…', hint: this.workspaceInfo ? this.workspaceInfo.name : 'Choose a folder', icon: 'folder-open', shortcut: 'Ctrl O', group: 'Project', run: () => void this.openProject() },
      { id: 'toggle-files', label: 'Show project files', icon: 'files', group: 'Project', run: () => this.toggleSidebarView('files') },
      { id: 'toggle-automations', label: 'Show automations', icon: 'bolt', group: 'Project', run: () => this.toggleSidebarView('automations') },
      { id: 'save', label: 'Save active file', icon: 'save', shortcut: 'Ctrl S', group: 'Editor', run: () => void this.editor.save() },
      { id: 'split', label: 'Split editor / diff', icon: 'split', group: 'Editor', run: () => this.editor.split() },
      { id: 'preview', label: 'Toggle live preview', icon: 'monitor', hint: 'Chromium preview docked on the right', group: 'View', run: () => this.preview?.toggle() },
      { id: 'terminal', label: 'Toggle terminal', icon: 'terminal', shortcut: 'Ctrl ' + String.fromCharCode(96), group: 'View', run: () => void this.terminal.toggle() },
      { id: 'theme', label: 'Toggle dark theme', icon: 'moon', shortcut: 'Ctrl Shift T', group: 'View', run: () => this.toggleTheme() },
      { id: 'sidebar', label: 'Toggle sidebar', icon: 'sidebar', shortcut: 'Ctrl B', group: 'View', run: () => this.toggleSidebar() },
      { id: 'changes', label: 'Open changed files', icon: 'diff', shortcut: 'Ctrl Shift G', group: 'View', run: () => this.showChangesPanel() },
      { id: 'settings', label: 'Settings…', icon: 'settings', shortcut: 'Ctrl ,', group: 'Application', run: () => this.openAppSettings('general') },
      { id: 'models', label: 'Connect a model…', icon: 'cpu', group: 'Application', run: () => this.openAppSettings('models') },
      { id: 'about', label: 'About this build', icon: 'info', group: 'Application', run: () => this.openAppSettings('about') },
      { id: 'usage', label: 'Usage dashboard…', icon: 'grid', group: 'Application', run: () => this.openUsage() },
      { id: 'open-file', label: 'Go to file…', icon: 'file', shortcut: 'Ctrl P', group: 'Project', keywords: 'quick open', run: () => this.openQuickOpen() }
    ];
    return commands.filter((command) => command.id !== 'toggle-files' || this.workspaceInfo);
  }

  async paletteDynamic(query) {
    const items = [];
    const term = String(query || '').trim();
    for (const session of this.sessions.slice(0, 8)) {
      if (term && !session.title.toLowerCase().includes(term.toLowerCase())) continue;
      items.push({ id: 'session:' + session.id, label: session.title, hint: 'Open task · ' + modeLabel(session.mode), icon: 'chat', group: 'Tasks', run: () => void this.openSession(session.id) });
    }
    if (this.workspaceInfo) {
      if (!term) {
        for (const file of this.recentFiles || []) {
          items.push({ id: 'file:' + file, label: file, hint: 'Recent file', icon: 'file', group: 'Files', run: () => void this.openFile(file) });
        }
      } else {
        try {
          const results = await window.qoder.workspace.search(term);
          for (const file of results.slice(0, 8)) {
            items.push({ id: 'file:' + file.path, label: file.path, hint: 'Open file', icon: 'file', group: 'Files', run: () => void this.openFile(file.path) });
          }
        } catch { /* search is optional */ }
      }
    }
    return items;
  }

  showPalette(query) {
    if (!this.palette) return;
    this.paletteOpen = true;
    this.palette.show(query || '');
  }

  refreshSessions() {
    this.renderTaskLists();
  }

  onSessionsChanged(payload) {
    this.sessions = payload?.sessions || [];
    this.archived = payload?.archived || [];
    this.renderTaskLists();
    if (this.activeSession && !this.sessions.some((entry) => entry.id === this.activeSession.id) && !this.busy) this.showHome();
  }

  renderTaskLists() {
    if (!this.dom.taskList) return;
    const pinned = this.sessions.filter((session) => session.pinned).slice(0, 6);
    this.dom.pinnedList.innerHTML = pinned.map((session) => this.taskRow(session)).join('');
    document.getElementById('pinned-head')?.classList.toggle('is-hidden', pinned.length === 0);

    // Chats are grouped under their project so one project can hold many chats,
    // like the workspace tree in DeepSeek Harness.
    const groups = new Map();
    for (const session of this.sessions.filter((entry) => !entry.pinned)) {
      const key = session.workspace || '';
      if (!groups.has(key)) groups.set(key, []);
      groups.get(key).push(session);
    }
    const ordered = [...groups.entries()].sort((a, b) => {
      const aCurrent = a[0] && this.workspaceInfo?.root === a[0];
      const bCurrent = b[0] && this.workspaceInfo?.root === b[0];
      if (aCurrent !== bCurrent) return aCurrent ? -1 : 1;
      const aAt = Math.max(...a[1].map((session) => session.updatedAt || 0));
      const bAt = Math.max(...b[1].map((session) => session.updatedAt || 0));
      return bAt - aAt;
    });
    const limit = this.showAllTasks ? 100 : 9;
    let shown = 0;
    this.dom.taskList.innerHTML = ordered.map(([root, sessions]) => {
      if (shown >= limit) return '';
      const visible = sessions.slice(0, Math.max(1, limit - shown));
      shown += visible.length;
      const name = root ? basename(root) : 'No project';
      const collapsed = this.collapsedProjects.has(root);
      return '<div class="project-group' + (collapsed ? ' collapsed' : '') + (root && this.workspaceInfo?.root === root ? ' current' : '') + '">' +
        '<div class="project-head">' +
          '<button type="button" class="project-toggle" data-project-toggle="' + escapeHtml(root) + '" title="' + escapeHtml(root || 'Chats without a project') + '">' +
            '<span class="project-caret">' + icon('chevron-down', 10) + '</span>' +
            '<span class="project-glyph">' + icon('folder', 12) + '</span>' +
            '<span class="project-name">' + escapeHtml(name) + '</span>' +
            '<span class="project-count">' + sessions.length + '</span>' +
          '</button>' +
          '<button type="button" class="project-new" data-project-new="' + escapeHtml(root) + '" title="New chat in ' + escapeHtml(name) + '">' + icon('plus', 11) + '</button>' +
        '</div>' +
        '<div class="project-chats">' + visible.map((session) => this.taskRow(session)).join('') + '</div>' +
      '</div>';
    }).join('');
    this.dom.tasksEmpty?.classList.toggle('is-hidden', this.sessions.length > 0);
    for (const row of $$('[data-task-open]')) {
      row.addEventListener('click', () => void this.openSession(row.dataset.taskOpen));
      row.closest('.task-item')?.addEventListener('contextmenu', (event) => {
        event.preventDefault();
        this.openTaskMenu(row.dataset.taskOpen, row.closest('.task-item'));
      });
    }
    for (const row of $$('[data-task-more]')) {
      row.addEventListener('click', (event) => { event.stopPropagation(); this.openTaskMenu(row.dataset.taskMore, row); });
    }
    for (const button of $$('[data-project-toggle]')) {
      button.addEventListener('click', () => {
        const root = button.dataset.projectToggle || '';
        if (this.collapsedProjects.has(root)) this.collapsedProjects.delete(root);
        else this.collapsedProjects.add(root);
        this.renderTaskLists();
      });
      button.addEventListener('contextmenu', (event) => { event.preventDefault(); this.openProjectMenu(button); });
    }
    for (const button of $$('[data-project-new]')) {
      button.addEventListener('click', () => void this.newChatInProject(button.dataset.projectNew || ''));
    }
  }

  async newChatInProject(root) {
    if (root) await this.switchWorkspace(root);
    this.showHome();
    closePopover();
  }

  async switchWorkspace(root) {
    if (!root || this.workspaceInfo?.root === root) return true;
    try {
      const info = await window.qoder.workspace.setRoot(root);
      this.workspaceInfo = info;
      this.applyWorkspace(info, true);
      await this.refreshTree({ collapse: true });
      await this.automations.load();
      return true;
    } catch (error) {
      toast('Could not open project: ' + error.message, 'error');
      return false;
    }
  }

  taskRow(session) {
    const active = this.activeSession?.id === session.id;
    const running = this.sessionRunning(session.id);
    return '<div class="task-item ' + (active ? 'active' : '') + ' ' + (running ? 'running' : '') + '">' +
      '<button type="button" class="task-open" data-task-open="' + escapeHtml(session.id) + '" title="' + escapeHtml(session.title) + '">' +
      '<span class="task-glyph">' + icon(session.pinned ? 'pin' : 'chat', 12) + '</span>' +
      '<span class="task-copy"><span class="task-title">' + escapeHtml(session.title) + '</span><small>' + escapeHtml(relativeTime(session.updatedAt)) + ' · ' + escapeHtml(modeLabel(session.mode)) + '</small></span>' +
      (running ? '<span class="task-live"></span>' : '') + '</button>' +
      '<button type="button" class="task-more" data-task-more="' + escapeHtml(session.id) + '" title="Task menu">' + icon('more', 13) + '</button></div>';
  }

  async openSession(id) {
    if (!id) return;
    try {
      const session = await window.qoder.sessions.get(id);
      if (session.workspace && this.workspaceInfo?.root !== session.workspace) await this.switchWorkspace(session.workspace);
      this.recordNav({ view: 'task', id });
      this.activeSession = session;
      this.syncActiveStream();
      this.view = 'tasks';
      this.dom.home.classList.add('is-hidden');
      this.dom.taskView.classList.remove('is-hidden');
      this.dom.taskView.classList.remove('view-enter');
      void this.dom.taskView.offsetWidth;
      this.dom.taskView.classList.add('view-enter');
      this.taskComposer.setMode(session.mode || 'agent');
      this.taskComposer.clear();
      this.taskComposer.setBusy(Boolean(this.stream));
      this.renderActiveThread();
      this.populateTaskHeader();
      this.reattachStream();
      this.updateStatus();
      this.renderGoal(session.goal);
      this.renderBackground();
      this.renderTaskLists();
      closePopover();
      setTimeout(() => this.taskComposer.focus(), 80);
    } catch (error) {
      toast(error.message, 'error');
    }
  }

  reattachStream() {
    const stream = this.stream;
    if (!stream || !this.activeSession || stream.sessionId !== this.activeSession.id) { this.stopWorkingTimer(); return; }
    this.startWorkingTimer(stream.startedAt || Date.now());
    if (!stream.messageId) return;
    const article = this.dom.thread.querySelector('[data-id="' + stream.messageId + '"]');
    if (!article) return;
    article.classList.add('streaming');
    stream.article = article;
    updateAssistantStream(article, stream.parts, stream.toolCalls);
    this.scrollThread(true);
  }

  threadOptions() {
    return {
      userName: this.settings.profile?.name || 'You',
      onCopied: () => toast('Copied to clipboard', 'success', { timeout: 1200 }),
      onRetry: () => void this.retryActive(),
      onOpenChange: (path) => this.openChange(path),
      onReview: (path) => this.openChange(path),
      onUndo: () => void this.undoChanges(),
      onContinue: (message) => void this.continueMessage(message)
    };
  }

  renderActiveThread() {
    if (!this.activeSession) { this.dom.thread.innerHTML = threadEmpty(); return; }
    renderThread(this.dom.thread, this.activeSession, this.threadOptions());
    requestAnimationFrame(() => { this.scrollThread(true); this.updateThreadJump(); });
  }

  async continueMessage(message) {
    if (!this.activeSession || this.sessionRunning(this.activeSession.id)) return;
    // Resume with the full context of why the turn stopped, so the agent picks
    // up the interrupted step instead of starting over.
    const last = message || [...(this.activeSession.messages || [])].reverse().find((entry) => entry.role === 'assistant');
    const reason = last?.error ? ' The previous turn was interrupted: ' + last.error + '.' : '';
    const content = 'Continue from where you left off.' + reason + ' Do not repeat steps that already completed; check the last result before continuing.';
    try {
      await this.runPrompt({ session: this.activeSession, content, mode: this.activeSession.mode || 'agent' });
    } catch (error) { toast(error.message, 'error'); }
  }

  async undoChanges() {
    const changes = (this.activeSession?.changes || []).filter((change) => !change.reverted);
    if (!changes.length) { toast('Nothing to undo', 'info', { timeout: 1200 }); return; }
    try {
      const session = await window.qoder.workspace.revertChanges(this.activeSession.id);
      this.activeSession = session;
      this.renderActiveThread();
      this.explorer?.setChanged([]);
      this.updateStatus();
      void this.refreshTree({ collapse: false, preserve: true });
      toast('Reverted ' + changes.length + ' file' + (changes.length === 1 ? '' : 's'), 'success', { timeout: 1600 });
    } catch (error) {
      toast(error.message, 'error');
    }
  }

  populateTaskHeader() {
    const session = this.activeSession;
    if (!session) return;
    $('#task-title').textContent = session.title || 'New task';
    const where = this.workspaceInfo?.name ? this.workspaceInfo.name : 'No project';
    $('#task-sub').textContent = modeLabel(session.mode) + ' mode · ' + where;
    const pin = $('#task-pin');
    pin?.classList.toggle('active', Boolean(session.pinned));
    pin?.setAttribute('title', session.pinned ? 'Unpin task' : 'Pin task');
  }

  showHome() {
    this.recordNav({ view: 'home' });
    this.activeSession = null;
    this.dom.taskView.classList.add('is-hidden');
    this.dom.home.classList.remove('is-hidden');
    this.dom.home.classList.remove('view-enter');
    void this.dom.home.offsetWidth;
    this.dom.home.classList.add('view-enter');
    this.dom.thread.innerHTML = '';
    this.renderGoal(null);
    this.renderBackground();
    this.homeComposer.setBusy(false);
    this.homeComposer.focus();
    this.renderTaskLists();
    this.updateHomeCopy();
  }

  newTask() {
    this.showHome();
    closePopover();
  }

  async submitHome(payload) {
    if (!payload.content.trim() && !payload.attachments?.length) return;
    if (!(await this.ensureReady())) return;
    if (!this.workspaceInfo) {
      const opened = await this.openProject();
      if (!opened) { toast('Open a project folder to give LazyCoder files to work with', 'info'); return; }
    }
    try {
      const session = await window.qoder.sessions.create({
        title: titleFrom(payload.content || payload.attachments?.[0]?.name || ''), workspace: this.workspaceInfo.root, mode: payload.mode || 'agent'
      });
      await this.openSession(session.id);
      await this.runPrompt({ session: this.activeSession, content: payload.content, attachments: payload.attachments, mode: payload.mode });
    } catch (error) { toast(error.message, 'error'); }
  }

  async submitTask(payload) {
    if (!this.activeSession || (!payload.content.trim() && !payload.attachments?.length)) return;
    if (!(await this.ensureReady())) return;
    const session = this.activeSession;
    if (payload.mode && payload.mode !== session.mode) {
      session.mode = payload.mode;
      try { await window.qoder.sessions.update(session.id, { mode: payload.mode }); } catch { /* noncritical */ }
      this.populateTaskHeader();
    }
    await this.runPrompt({ session, content: payload.content, attachments: payload.attachments, mode: payload.mode });
  }

  async ensureReady() {
    const engine = this.settings.agentEngine || 'local';
    if (engine === 'claude' || engine === 'opencode' || engine === 'antigravity') return true;
    if (this.settings.hasApiKey) return true;
    toast('Connect a model endpoint before starting a task', 'info', { title: 'Model required' });
    this.openAppSettings('models');
    return false;
  }

  async runPrompt({ session, content, attachments, mode }) {
    if (!session) return;
    // A running turn in this task takes the message as a queued follow-up
    // instead of refusing it (other tasks keep their own turns).
    if (this.sessionRunning(session.id)) {
      const queue = this.queued.get(session.id) || [];
      queue.push({ content, attachments, mode });
      this.queued.set(session.id, queue);
      toast('Message queued - it is sent when the current turn finishes', 'info', { timeout: 1800 });
      return;
    }
    const requestId = crypto.randomUUID();
    const stream = { requestId, sessionId: session.id, messageId: null, content: '', toolCalls: [], parts: [], article: null, renderTimer: null, startedAt: Date.now(), firstDeltaAt: 0, outputChars: 0 };
    this.streams.set(requestId, stream);
    const active = session.id === this.activeSession?.id;
    if (active) {
      this.syncActiveStream();
      this.startWorkingTimer();
      this.taskComposer.setBusy(true);
    }
    this.renderTaskLists();
    try {
      await window.qoder.chat.send({ sessionId: session.id, requestId, content, attachments, mode: mode || session.mode || 'agent' });
    } catch (error) {
      this.streams.delete(requestId);
      if (active) {
        this.syncActiveStream();
        this.stopWorkingTimer();
        this.taskComposer.setBusy(false);
      }
      this.renderTaskLists();
      toast(error.message, 'error');
    }
  }

  // Send the next queued message of a task once its turn ended.
  async flushQueue(sessionId, session) {
    const queue = this.queued.get(sessionId);
    if (!queue?.length) return;
    const next = queue.shift();
    if (!queue.length) this.queued.delete(sessionId);
    let target = session;
    if (!target) { try { target = await window.qoder.sessions.get(sessionId); } catch { return; } }
    await this.runPrompt({ session: target, ...next });
  }

  onAssistantStart(payload) {
    let stream = payload?.requestId ? this.streams.get(payload.requestId) : null;
    if (!stream && payload?.sessionId && payload.requestId) {
      stream = { requestId: payload.requestId, sessionId: payload.sessionId, messageId: null, content: '', toolCalls: [], parts: [], article: null, renderTimer: null, startedAt: Date.now(), firstDeltaAt: 0, outputChars: 0 };
      this.streams.set(payload.requestId, stream);
    }
    if (!stream) return;
    stream.messageId = payload.message?.id || null;
    if (!this.activeSession || this.activeSession.id !== payload.sessionId) return;
    this.syncActiveStream();
    // The turn compacted the conversation before it was stored, so the note and
    // the kept turns replace the local transcript instead of being appended.
    if (Array.isArray(payload.compaction?.messages) && payload.compaction.messages.length) {
      this.activeSession.messages = payload.compaction.messages.slice();
      toast('Context compacted', (payload.compaction.removed || 0) + ' earlier messages summarized to fit the context window', 'info', { title: 'Auto-compaction', timeout: 4000 });
      this.updateStatus();
    }
    const messages = this.activeSession.messages || [];
    if (payload.userMessage && !messages.some((message) => message.id === payload.userMessage.id)) messages.push(payload.userMessage);
    if (payload.message && !messages.some((message) => message.id === payload.message.id)) messages.push(payload.message);
    this.activeSession.messages = messages;
    this.renderActiveThread();
    const article = this.dom.thread.querySelector('[data-id="' + payload.message.id + '"]');
    if (article) {
      article.classList.add('streaming');
      stream.article = article;
      updateAssistantStream(article, [], []);
      this.scrollThread();
    }
    this.scrollThread();
  }

  onChunk(payload) {
    const stream = this.streams.get(payload.requestId);
    if (!stream) return;
    const delta = payload.delta || '';
    if (!stream.firstDeltaAt) stream.firstDeltaAt = Date.now();
    stream.outputChars += delta.length;
    stream.content += delta;
    const parts = stream.parts;
    const last = parts[parts.length - 1];
    if (last && last.type === 'text') last.text += delta;
    else parts.push({ type: 'text', text: delta });
    if (stream.article) {
      this.scheduleStreamRender(stream);
      this.scrollThread();
    }
  }

  onReasoning(payload) {
    const stream = this.streams.get(payload.requestId);
    if (!stream) return;
    if (!stream.firstDeltaAt) stream.firstDeltaAt = Date.now();
    const parts = stream.parts;
    const last = parts[parts.length - 1];
    if (last && last.type === 'reasoning') last.text += payload.delta || '';
    else parts.push({ type: 'reasoning', text: payload.delta || '' });
    if (stream.article) {
      this.scheduleStreamRender(stream);
      this.scrollThread();
    }
  }

  onRetry(payload) {
    const stream = this.streams.get(payload.requestId);
    if (!stream || !payload.retry) return;
    const parts = stream.parts;
    const entry = { type: 'retry', ...payload.retry };
    const last = parts[parts.length - 1];
    if (last && last.type === 'retry' && last.attempt === entry.attempt) Object.assign(last, entry);
    else parts.push(entry);
    if (stream.sessionId === this.activeSession?.id && stream.article) {
      this.flushStreamRender(stream);
      this.scrollThread();
    }
  }

  startWorkingTimer(since = Date.now()) {
    this.stopWorkingTimer();
    this.workingSince = since;
    const paint = () => {
      const elapsed = this.formatDuration(Date.now() - this.workingSince);
      for (const text of document.querySelectorAll('.thread .working-line [data-working-text]')) text.textContent = elapsed;
      this.updateLiveStats();
    };
    paint();
    this.workingTimer = setInterval(paint, 1000);
  }

  stopWorkingTimer() {
    if (this.workingTimer) { clearInterval(this.workingTimer); this.workingTimer = null; }
    for (const line of document.querySelectorAll('.thread .working-line')) line.remove();
  }

  formatDuration(ms) {
    const total = Math.max(0, Math.round(ms / 1000));
    const hours = Math.floor(total / 3600);
    const minutes = Math.floor((total % 3600) / 60);
    const seconds = total % 60;
    if (hours) return hours + 'h ' + minutes + 'm';
    if (minutes) return minutes + 'm ' + seconds + 's';
    return seconds + 's';
  }

  scheduleStreamRender(stream = this.stream) {
    if (!stream || !stream.article || !stream.article.isConnected || stream.renderTimer) return;
    // Long answers cost more per markdown pass; ease the cadence as they grow.
    const delay = stream.content.length > 12000 ? 140 : stream.content.length > 4000 ? 90 : 60;
    stream.renderTimer = setTimeout(() => {
      stream.renderTimer = null;
      if (!stream.article?.isConnected) return;
      updateAssistantStream(stream.article, stream.parts, stream.toolCalls);
    }, delay);
  }

  flushStreamRender(stream = this.stream) {
    if (!stream) return;
    if (stream.renderTimer) { clearTimeout(stream.renderTimer); stream.renderTimer = null; }
    if (stream.article) updateAssistantStream(stream.article, stream.parts, stream.toolCalls);
  }

  onTool(payload) {
    const stream = this.streams.get(payload.requestId);
    if (!stream) return;
    const id = payload.tool?.id;
    const existingIndex = id ? stream.toolCalls.findIndex((tool) => tool.id === id) : -1;
    if (payload.phase === 'start' && existingIndex < 0) {
      stream.toolCalls.push(payload.tool);
      stream.parts.push({ type: 'tool', id });
    } else if (existingIndex >= 0 && payload.tool) {
      stream.toolCalls[existingIndex] = payload.tool;
    }
    if (payload.phase === 'start') this.preview?.noteToolStart(payload.tool);
    else if (payload.phase === 'end') this.preview?.noteToolEnd(payload.tool);
    if (stream.sessionId === this.activeSession?.id) {
      this.flushStreamRender(stream);
      this.renderBackground();
      this.scrollThread();
    }
  }

  onDone(payload) {
    const stream = this.streams.get(payload.requestId);
    if (!stream) return;
    this.streams.delete(payload.requestId);
    if (stream.renderTimer) clearTimeout(stream.renderTimer);
    this.preview?.noteTurnEnd();
    const active = Boolean(this.activeSession) && payload.sessionId === this.activeSession.id;
    if (active) {
      this.syncActiveStream();
      if (!this.stream) this.stopWorkingTimer();
      this.taskComposer.setBusy(Boolean(this.stream));
      this.activeSession = payload.session || this.activeSession;
      const doneMessage = payload.message || [...(this.activeSession.messages || [])].reverse().find((message) => message.role === 'assistant');
      if (stream?.article?.isConnected && doneMessage) {
        finalizeStream(stream.article, { ...doneMessage, changes: this.activeSession.changes }, this.threadOptions());
      } else {
        this.renderActiveThread();
      }
      this.populateTaskHeader();
      if (payload.changes?.length) {
        this.explorer?.setChanged(payload.changes.map((change) => change.path));
        this.notify('Files changed', payload.changes.map((change) => change.path).join(', '), 'success');
      }
    } else if (stream.article) {
      stream.article.classList.remove('streaming');
    }
    this.renderTaskLists();
    this.updateStatus();
    this.renderBackground();
    if (active && this.activeSession) void this.refreshTree({ collapse: false, preserve: true });
    void this.flushQueue(payload.sessionId, payload.session);
  }

  async onError(payload) {
    const stream = payload.requestId ? this.streams.get(payload.requestId) : this.stream;
    if (!stream) return;
    this.streams.delete(stream.requestId);
    if (stream.renderTimer) clearTimeout(stream.renderTimer);
    this.preview?.noteTurnEnd();
    const active = Boolean(this.activeSession) && payload.sessionId === this.activeSession.id;
    if (active) {
      this.syncActiveStream();
      if (!this.stream) this.stopWorkingTimer();
      this.taskComposer.setBusy(Boolean(this.stream));
    }
    if (payload.code !== 'aborted') {
      toast(payload.message || 'Generation failed', 'error', { title: 'Model error' });
      this.notify('Model request failed', payload.message || 'Unknown error', 'error');
    }
    if (active) {
      const targetMsg = (this.activeSession?.messages || []).find((m) => m.id === stream.messageId);
      if (targetMsg) {
        targetMsg.streaming = false;
        targetMsg.error = payload.code === 'aborted' ? 'Generation stopped' : (payload.message || 'Generation failed');
      }
      try { this.activeSession = await window.qoder.sessions.get(this.activeSession.id); } catch { /* keep local */ }
      this.renderActiveThread();
    }
    this.updateStatus();
    this.renderTaskLists();
    this.renderBackground();
    if (payload.code === 'aborted') void this.flushQueue(payload.sessionId, null);
  }

  stopStream() {
    const stream = this.stream;
    if (!stream) return;
    const requestId = stream.requestId;
    toast('Stopping generation…', 'info', { timeout: 1200 });
    window.qoder.chat.abort(requestId)
      .then((aborted) => {
        if (!aborted && this.streams.has(requestId)) {
          if (this.streams.get(requestId).renderTimer) clearTimeout(this.streams.get(requestId).renderTimer);
          this.streams.delete(requestId);
          this.syncActiveStream();
          this.stopWorkingTimer();
          this.taskComposer.setBusy(false);
          this.renderTaskLists();
        }
      })
      .catch(() => {});
  }

  async retryActive() {
    if (!this.activeSession || this.sessionRunning(this.activeSession.id)) return;
    if (!(await this.ensureReady())) return;
    const session = this.activeSession;
    const requestId = crypto.randomUUID();
    const stream = { requestId, sessionId: session.id, messageId: null, content: '', toolCalls: [], parts: [], article: null, renderTimer: null, startedAt: Date.now(), firstDeltaAt: 0, outputChars: 0 };
    this.streams.set(requestId, stream);
    this.syncActiveStream();
    this.startWorkingTimer();
    this.taskComposer.setBusy(true);
    this.renderTaskLists();
    try { await window.qoder.chat.retry({ sessionId: session.id, requestId }); }
    catch (error) {
      this.streams.delete(requestId);
      this.syncActiveStream();
      this.stopWorkingTimer();
      this.taskComposer.setBusy(false);
      this.renderTaskLists();
      toast(error.message, 'error');
    }
  }

  scrollThread(force) {
    const thread = this.dom.thread;
    if (!thread) return;
    if (!force && thread.scrollHeight - thread.scrollTop - thread.clientHeight >= 220) return;
    if (this.scrollPending) return;
    this.scrollPending = true;
    requestAnimationFrame(() => {
      this.scrollPending = false;
      thread.scrollTop = thread.scrollHeight;
      this.updateThreadJump();
    });
  }

  updateThreadJump() {
    const thread = this.dom.thread;
    const jump = document.getElementById('thread-jump');
    if (!thread || !jump) return;
    const away = thread.scrollHeight - thread.scrollTop - thread.clientHeight > 140;
    jump.classList.toggle('is-hidden', !away);
  }

  recordNav(entry) {
    if (this.navSuppress) return;
    const current = this.navHistory[this.navIndex];
    if (current && current.view === entry.view && current.id === entry.id) return;
    this.navHistory = this.navHistory.slice(0, this.navIndex + 1);
    this.navHistory.push(entry);
    if (this.navHistory.length > 50) this.navHistory.shift();
    this.navIndex = this.navHistory.length - 1;
    this.updateNavButtons();
  }

  updateNavButtons() {
    const back = document.getElementById('nav-back');
    const forward = document.getElementById('nav-forward');
    if (back) back.disabled = this.navIndex <= 0;
    if (forward) forward.disabled = this.navIndex >= this.navHistory.length - 1;
  }

  async applyNav(entry) {
    this.navSuppress = true;
    try {
      if (entry.view === 'task') await this.openSession(entry.id);
      else this.showHome();
    } catch { this.showHome(); }
    finally { this.navSuppress = false; this.updateNavButtons(); }
  }

  goBack() {
    if (this.navIndex <= 0) return;
    this.navIndex -= 1;
    void this.applyNav(this.navHistory[this.navIndex]);
  }

  goForward() {
    if (this.navIndex >= this.navHistory.length - 1) return;
    this.navIndex += 1;
    void this.applyNav(this.navHistory[this.navIndex]);
  }

  menuItems(name) {
    const commands = this.paletteCommands();
    const command = (id) => commands.find((entry) => entry.id === id);
    if (name === 'file') {
      return [command('new-task'), command('open-project'), { separator: true }, command('settings'), { separator: true },
        { id: 'close-window', label: 'Close window', icon: 'close', run: () => window.qoder.window.close() }].filter(Boolean);
    }
    if (name === 'edit') {
      return [
        { id: 'undo', label: 'Undo', hint: 'Ctrl Z', run: () => void this.editCommand('undo') },
        { id: 'redo', label: 'Redo', hint: 'Ctrl Shift Z', run: () => void this.editCommand('redo') },
        { separator: true },
        { id: 'cut', label: 'Cut', hint: 'Ctrl X', run: () => void this.editCommand('cut') },
        { id: 'copy', label: 'Copy', hint: 'Ctrl C', run: () => void this.editCommand('copy') },
        { id: 'paste', label: 'Paste', hint: 'Ctrl V', run: () => void this.editCommand('paste') },
        { id: 'select-all', label: 'Select all', hint: 'Ctrl A', run: () => void this.editCommand('select-all') }
      ];
    }
    if (name === 'view') {
      return [command('sidebar'), command('terminal'), command('changes'), { separator: true }, command('theme'),
        { id: 'notifications', label: 'Notifications', icon: 'bell', run: () => this.openNotifications(document.getElementById('btn-notifications')) }].filter(Boolean);
    }
    if (name === 'help') {
      return [command('about'), { id: 'shortcuts', label: 'Keyboard shortcuts', icon: 'command', run: () => this.openShortcuts() }].filter(Boolean);
    }
    return [];
  }

  openAppMenu(name, anchor) {
    const items = this.menuItems(name);
    if (!items.length) return;
    // Clicking the open menu's own button closes it instead of reopening it.
    const wasOpen = anchor.classList.contains('open');
    for (const button of $$('.menu-btn.open')) button.classList.remove('open');
    closePopover();
    if (wasOpen) return;
    anchor.classList.add('open');
    openPopover(anchor, menuHtml(items), {
      align: 'left',
      onMount: (node) => {
        hydrateIcons(node);
        wireMenu(node, items, (item) => {
          anchor.classList.remove('open');
          if (item.run) item.run();
        });
      }
    });
  }

  async editCommand(command) {
    const active = document.activeElement;
    const focused = active instanceof HTMLElement && (active.matches('input, textarea') || active.isContentEditable) ? active : null;
    const target = focused || (this.lastEditable && document.contains(this.lastEditable) ? this.lastEditable : null);
    if (target) target.focus();
    if (command === 'select-all') { target?.select?.(); return; }
    if (command === 'undo' || command === 'redo') {
      document.execCommand(command);
      if (target) target.dispatchEvent(new Event('input', { bubbles: true }));
      return;
    }
    if (!target || !('value' in target)) return;
    const start = target.selectionStart ?? 0;
    const end = target.selectionEnd ?? 0;
    if (command === 'copy' || command === 'cut') {
      const text = String(target.value).slice(start, end);
      if (!text) return;
      await window.qoder.app.copy(text);
      if (command === 'cut') {
        target.setRangeText('', start, end, 'end');
        target.dispatchEvent(new Event('input', { bubbles: true }));
      }
      return;
    }
    if (command === 'paste') {
      const text = await window.qoder.app.paste();
      if (!text) return;
      target.setRangeText(String(text), start, end, 'end');
      target.dispatchEvent(new Event('input', { bubbles: true }));
    }
  }

  openShortcuts() {
    const rows = [
      ['New task', 'Ctrl N'], ['Open project folder', 'Ctrl O'], ['Command palette', 'Ctrl K'],
      ['Go to file', 'Ctrl P'], ['Toggle sidebar', 'Ctrl B'], ['Toggle terminal', 'Ctrl `'],
      ['Save active file', 'Ctrl S'], ['Open settings', 'Ctrl ,'], ['Send message', 'Enter'],
      ['New line in composer', 'Shift Enter'], ['Close popover / dialog', 'Esc']
    ];
    openModal({
      title: 'Keyboard shortcuts',
      subtitle: 'Every command is also available in the palette (Ctrl K).',
      body: '<div class="shortcut-grid">' + rows.map(([label, keys]) => '<div class="shortcut-row"><span>' + escapeHtml(label) + '</span><kbd>' + escapeHtml(keys) + '</kbd></div>').join('') + '</div>',
      footer: '<button type="button" class="btn btn-quiet" data-shortcuts-close>Close</button>',
      onMount: (node) => node.querySelector('[data-shortcuts-close]')?.addEventListener('click', () => closeModal())
    });
  }

  async runSlashCommand(id) {
    if (id === 'new') this.newTask();
    else if (id === 'clear') { if (this.activeSession) await this.clearTask(this.activeSession.id); else toast('Open a task first', 'info'); }
    else if (id === 'compact') await this.compactActive();
    else if (id === 'goal') { if (this.activeSession) this.editGoal(); else toast('Open a task first', 'info'); }
    else if (id === 'pin') await this.togglePin();
    else if (id === 'rename') { if (this.activeSession) await this.renameTask(this.activeSession.id); else toast('Open a task first', 'info'); }
    else if (id === 'files') this.toggleSidebarView('files');
    else if (id === 'terminal') void this.terminal.toggle();
    else if (id === 'settings') this.openAppSettings('general');
    else if (id === 'theme') void this.toggleTheme();
    else if (id === 'usage') this.openUsage();
    else if (id === 'help') {
      const composer = this.activeSession ? this.taskComposer : this.homeComposer;
      composer?.setValue('/');
      composer?.updateSlash();
      composer?.focus();
    }
  }

  async compactActive() {
    if (!this.activeSession) { toast('Open a task first', 'info'); return; }
    try {
      const result = await window.qoder.chat.compact({ sessionId: this.activeSession.id });
      this.activeSession = result.session;
      this.renderActiveThread();
      this.renderTaskLists();
      this.updateStatus();
      toast(result.compacted
        ? 'Compacted ' + result.removed + ' messages' + (result.summarized ? ' into a summary' : ' (no model summary available)')
        : 'Nothing to compact yet', 'success', { timeout: 1800 });
    } catch (error) { toast(error.message, 'error'); }
  }

  async togglePin(id) {
    const target = id || this.activeSession?.id;
    const session = this.sessions.find((entry) => entry.id === target);
    if (!session) return;
    try {
      const next = await window.qoder.sessions.update(session.id, { pinned: !session.pinned });
      if (this.activeSession?.id === next.id) { this.activeSession = next; this.populateTaskHeader(); }
      this.sessions = this.sessions.map((entry) => entry.id === next.id ? next : entry);
      this.renderTaskLists();
    } catch (error) { toast(error.message, 'error'); }
  }

  onGoalChanged(payload) {
    if (!payload || payload.sessionId !== this.activeSession?.id) return;
    this.activeSession.goal = payload.goal || null;
    this.renderGoal(payload.goal || null);
    if (payload.goal?.phase === 'complete') toast('Goal complete', 'success', { timeout: 2000 });
  }

  renderGoal(goal) {
    const bar = document.getElementById('goal-bar');
    if (!bar) return;
    const visible = Boolean(goal) && goal.phase !== 'complete';
    bar.classList.toggle('is-hidden', !visible);
    document.getElementById('task-goal')?.classList.toggle('active', Boolean(goal) && goal.phase !== 'complete');
    if (!visible) return;
    bar.dataset.phase = goal.phase;
    bar.title = (typeof goal.blockedReason === 'string' ? goal.blockedReason : goal.blockedReason?.message) || goal.objective;
    const phase = document.getElementById('goal-phase');
    if (phase) phase.textContent = goal.phase === 'active' ? 'Active' : goal.phase === 'paused' ? 'Paused' : 'Blocked';
    const objective = document.getElementById('goal-objective');
    if (objective) objective.textContent = goal.objective;
    const toggle = document.getElementById('goal-toggle');
    if (toggle) {
      toggle.innerHTML = icon(goal.phase === 'active' ? 'pause' : 'play', 12);
      toggle.title = goal.phase === 'active' ? 'Pause goal' : 'Resume goal';
    }
  }

  // Background terminals above the composer: shown only once the LLM turn in
  // this chat has finished so mid-turn commands stay inside the thread timeline.
  renderBackground() {
    const bar = document.getElementById('background-bar');
    if (!bar) return;
    if (this.busy) {
      this.backgroundWasBusy = true;
      this.backgroundItems = [];
      bar.classList.add('is-hidden');
      bar.innerHTML = '';
      return;
    }
    if (this.backgroundWasBusy) {
      this.backgroundWasBusy = false;
      this.backgroundAlive?.clear();
    }
    const entries = [];
    if (this.activeSession) {
      const messages = [...(this.activeSession.messages || [])];
      entries.push(...backgroundEntries(messages, { includeRunning: true }));
    }
    const terminalId = this.terminal?.id;
    if (terminalId) entries.push({ key: 'terminal:' + terminalId, kind: 'terminal', command: this.terminal.cwd, terminalId });
    // Only show shell chips that have a live process (or a reported pid not yet
    // found dead); entries without a reported pid appear only after /proc confirms
    // they are actually still running.
    const visible = entries.filter((entry) => {
      if (this.dismissedBackground.has(entry.key)) return false;
      if (entry.kind !== 'shell') return true;
      const cached = this.backgroundAlive?.get(entry.key);
      if (entry.pid) return cached?.alive !== false;
      return cached?.alive === true;
    });
    void this.refreshBackgroundLiveness(entries);
    this.backgroundItems = visible;
    bar.classList.toggle('is-hidden', !visible.length);
    bar.innerHTML = visible.map((entry) => {
      const label = entry.kind === 'terminal' ? 'Terminal' : entry.command;
      const kind = entry.kind === 'terminal' ? 'running' : entry.status === 'running' ? 'running' : 'background';
      const liveKnown = this.backgroundAlive?.get(entry.key)?.alive === true;
      const action = entry.kind === 'terminal' || entry.pid || liveKnown
        ? '<button class="bg-action bg-kill" type="button" data-bg-kill title="' + (entry.kind === 'terminal' ? 'Stop terminal' : 'Terminate this process') + '">' + icon('stop', 9) + '</button>'
        : '<button class="bg-action" type="button" data-bg-dismiss title="Hide">' + icon('close', 10) + '</button>';
      return '<div class="bg-item" data-bg-key="' + escapeHtml(entry.key) + '">' +
        '<span class="bg-pulse"></span>' +
        '<button class="bg-open" type="button" title="' + escapeHtml(entry.command || label) + '">' +
          '<span class="bg-label">' + escapeHtml(label) + '</span></button>' +
        '<span class="bg-kind">' + kind + '</span>' + action +
        '</div>';
    }).join('');
  }

  // Ask the main process which listed background shells still have a live
  // process; results are cached briefly so renders do not scan /proc each time.
  async refreshBackgroundLiveness(entries) {
    if (this.backgroundChecking) return;
    const checkable = (entries || []).filter((entry) => entry.kind === 'shell' && (entry.pid || entry.command));
    if (!checkable.length) return;
    this.backgroundAlive ||= new Map();
    const now = Date.now();
    const stale = checkable.filter((entry) => {
      const cached = this.backgroundAlive.get(entry.key);
      return !cached || now - cached.at > 5000;
    });
    if (!stale.length) return;
    this.backgroundChecking = true;
    try {
      const result = await window.qoder.app.backgroundStatus({
        workspace: this.workspaceInfo?.root || '',
        entries: stale.map(({ key, pid, command }) => ({ key, pid: pid || null, command }))
      });
      if (result?.supported) {
        const alive = new Set(result.alive || []);
        for (const entry of stale) this.backgroundAlive.set(entry.key, { alive: alive.has(entry.key), at: Date.now() });
      }
    } catch { /* keep showing the entry */ }
    this.backgroundChecking = false;
    this.renderBackground();
  }

  openBackground(key) {
    if (key.startsWith('terminal:')) { void this.terminal?.toggle(true); return; }
    const toolId = key.slice('shell:'.length);
    const card = [...document.querySelectorAll('.thread .tool-card')].find((node) => node.dataset.toolId === toolId)
      || [...document.querySelectorAll('.thread .tt[data-step-key]')].find((node) => node.dataset.stepKey === 'tool:' + toolId);
    if (!card) return;
    const group = card.closest('details.tool-group');
    if (group) group.open = true;
    card.querySelector('details.tool-output')?.setAttribute('open', '');
    card.scrollIntoView({ block: 'center', behavior: 'smooth' });
    card.classList.add('bg-flash');
    setTimeout(() => card.classList.remove('bg-flash'), 1200);
  }

  async stopBackground(key) {
    if (!key.startsWith('terminal:')) return;
    const id = key.slice('terminal:'.length);
    try { await window.qoder.terminal.stop(id); } catch { /* already stopped */ }
    this.renderBackground();
  }

  async stopBackgroundProcess(key, entry) {
    try {
      const result = await window.qoder.app.stopProcess({
        pid: entry?.pid || null,
        command: entry?.command || '',
        workspace: this.workspaceInfo?.root || ''
      });
      if (result?.stopped?.length) toast('Terminated ' + result.stopped.length + ' process' + (result.stopped.length === 1 ? '' : 'es'), 'success', { timeout: 1400 });
      else toast('That process already exited', 'info', { timeout: 1400 });
    } catch (error) { toast(error.message, 'error'); }
    this.dismissedBackground.add(key);
    this.renderBackground();
  }

  openTaskMenu(id, anchor) {
    const session = this.sessions.find((entry) => entry.id === id);
    if (!session) return;
    const items = [
      { id: 'pin', icon: 'pin', label: session.pinned ? 'Unpin task' : 'Pin task' },
      { id: 'rename', icon: 'edit', label: 'Rename task…' },
      { id: 'copy', icon: 'copy', label: 'Copy transcript' },
      { separator: true },
      { id: 'clear', icon: 'refresh', label: 'Clear conversation' },
      { id: 'delete', icon: 'trash', label: 'Delete task', danger: true }
    ];
    const html = menuHtml(items);
    const pop = openPopover(anchor, html, { align: 'right' });
    hydrateIcons(pop);
    wireMenu(pop, items, (item) => {
      if (item.id === 'pin') void this.togglePin(id);
      else if (item.id === 'rename') void this.renameTask(id);
      else if (item.id === 'copy') void this.copyTranscript(id);
      else if (item.id === 'clear') void this.clearTask(id);
      else if (item.id === 'delete') void this.deleteTask(id);
    });
  }

  async renameTask(id) {
    const session = this.sessions.find((entry) => entry.id === id);
    if (!session) return;
    const title = await promptDialog({ title: 'Rename task', label: 'Task name', value: session.title, confirmLabel: 'Rename' });
    if (!title) return;
    try {
      await window.qoder.sessions.rename(id, title.slice(0, 80));
      if (this.activeSession?.id === id) { this.activeSession.title = title; this.populateTaskHeader(); }
    } catch (error) { toast(error.message, 'error'); }
  }

  async copyTranscript(id) {
    try {
      const session = await window.qoder.sessions.get(id);
      const text = (session.messages || []).map((message) => (message.role === 'user' ? 'You' : 'LazyCoder') + ':\n' + (message.content || '')).join('\n\n');
      await window.qoder.app.copy(text);
      toast('Transcript copied', 'success', { timeout: 1200 });
    } catch (error) { toast(error.message, 'error'); }
  }

  async clearTask(id) {
    const ok = await confirmDialog({ title: 'Clear conversation?', message: 'Messages are removed but the task stays in your list.', confirmLabel: 'Clear', danger: true });
    if (!ok) return;
    try {
      await window.qoder.sessions.clear(id);
      if (this.activeSession?.id === id) {
        this.activeSession = await window.qoder.sessions.get(id);
        this.renderActiveThread();
        this.renderGoal(this.activeSession?.goal || null);
        this.populateTaskHeader();
        this.explorer?.setChanged([]);
        this.updateStatus();
      }
      toast('Conversation cleared', 'success', { timeout: 1200 });
    } catch (error) { toast(error.message, 'error'); }
  }

  async deleteTask(id) {
    const ok = await confirmDialog({ title: 'Delete task?', message: 'This removes the conversation from LazyCoder. Files in your project are untouched.', confirmLabel: 'Delete', danger: true });
    if (!ok) return;
    try {
      await window.qoder.sessions.remove(id);
      if (this.activeSession?.id === id) this.showHome();
      this.sessions = this.sessions.filter((entry) => entry.id !== id);
      this.renderTaskLists();
    } catch (error) { toast(error.message, 'error'); }
  }

  async openProject() {
    try {
      const selected = await window.qoder.workspace.open();
      if (!selected) return false;
      this.workspaceInfo = selected;
      this.applyWorkspace(selected, true);
      await this.refreshTree({ collapse: true });
      await this.automations.load();
      this.updateHomeCopy();
      toast('Opened ' + (selected.name || 'project'), 'success', { timeout: 1400 });
      return true;
    } catch (error) {
      toast(error.message, 'error');
      return false;
    }
  }

  applyWorkspace(info, announce) {
    this.workspaceInfo = info || null;
    const name = info?.name || 'No project';
    const label = $('#ws-name');
    if (label) label.textContent = name;
    const avatar = $('#ws-avatar');
    if (avatar) avatar.textContent = (info?.name || 'Q').slice(0, 1).toUpperCase();
    const projectName = $('#project-name');
    if (projectName) projectName.textContent = name;
    const projectChip = $('#project-chip');
    if (projectChip) projectChip.classList.toggle('connected', Boolean(info));
    const homeLabel = $('#home-project-label');
    if (homeLabel) homeLabel.textContent = info ? info.name : 'Choose a project folder';
    const rootLabel = $('#files-root-label');
    if (rootLabel) rootLabel.textContent = info ? info.name : 'Project files';
    this.dom.filesEmpty?.classList.toggle('is-hidden', Boolean(info));
    if (!info) {
      if (this.explorer) {
        this.explorer.expanded.clear();
        this.explorer.children.clear();
        this.explorer.rendered = false;
        if (this.explorer.mount) this.explorer.mount.innerHTML = '';
      }
      this.editor?.closeAll();
    } else if (this.explorer) {
      this.explorer.setChanged(this.activeSession?.changes?.map((change) => change.path) || []);
    }
    this.updateStatus();
    if (announce) this.updateHomeCopy();
  }

  async refreshTree(options = {}) {
    if (!this.explorer) return;
    if (!this.workspaceInfo) {
      this.dom.filesEmpty?.classList.remove('is-hidden');
      this.explorer.rendered = false;
      if (this.explorer.mount) this.explorer.mount.innerHTML = '';
      return;
    }
    if (options.collapse) { this.explorer.expanded.clear(); this.explorer.children.clear(); }
    if (options.resetChanged) this.explorer.setChanged([]);
    await this.explorer.load();
    this.dom.filesEmpty?.classList.add('is-hidden');
  }

  async onWorkspaceChanged(payload) {
    if (!payload) {
      this.applyWorkspace(null, true);
      if (this.explorer) {
        this.explorer.rendered = false;
        if (this.explorer.mount) this.explorer.mount.innerHTML = '';
      }
      return;
    }
    if (this.workspaceInfo?.root && payload.root && payload.root !== this.workspaceInfo.root) {
      this.applyWorkspace(payload, true);
      await this.refreshTree({ collapse: true });
      return;
    }
    if (!this.explorer) { this.applyWorkspace({ ...(this.workspaceInfo || {}), ...payload }, false); return; }
    this.workspaceInfo = { ...(this.workspaceInfo || {}), ...payload };
    this.applyWorkspace(this.workspaceInfo, false);
    // An agent edit (or an Undo) can change a file that is already open.
    // Refresh clean editor tabs in place so the editor follows the workspace
    // instead of showing stale content.
    const paths = payload.changedPath
      ? [payload.changedPath]
      : (this.editor?.tabs || []).filter((tab) => tab.kind === 'file').map((tab) => tab.path);
    void this.editor?.refreshFileTabs(paths);
    if (payload.changedPath) {
      const first = payload.changedPath.split(/[\\/]/)[0];
      if (first) this.explorer.expanded.add(first);
    }
    await this.refreshTree({ collapse: !this.explorer.rendered });
  }

  setupSidebarView(view) {
    this.view = view;
    for (const button of $$('[data-view]')) button.classList.toggle('active', button.dataset.view === view);
    this.dom.tasksPanel?.classList.toggle('is-hidden', view !== 'tasks');
    this.dom.filesPanel?.classList.toggle('is-hidden', view !== 'files');
    this.dom.automationsPanel?.classList.toggle('is-hidden', view !== 'automations');
    if (view === 'files' && this.workspaceInfo && !this.explorer.rendered) void this.refreshTree({ collapse: false });
    if (view === 'automations') void this.automations.load();
  }

  toggleSidebarView(view) {
    this.setupSidebarView(view);
    if (view === 'tasks') this.showHome();
  }

  toggleSidebar() {
    this.dom.sidebar.classList.toggle('is-collapsed');
    setTimeout(() => window.dispatchEvent(new Event('resize')), 180);
  }

  toggleContextPanel() {
    if (!this.editor) return;
    if (this.dom.context.classList.contains('is-hidden')) this.openEnvironmentPanel();
    else this.editor.hide();
  }

  openEnvironmentPanel() {
    if (!this.editor) return;
    this.editor.openEnvironment('Environment', (body) => this.renderEnvironment(body));
  }

  openDockerPanel() {
    if (!this.editor) return;
    this.editor.openEnvironment('Docker', (body) => {
      this.dockerHost = body;
      void this.loadDocker();
    });
  }

  async loadDocker() {
    const host = this.dockerHost;
    if (!host?.isConnected) return;
    clearTimeout(this.dockerTimer);
    let data;
    try { data = await window.qoder.docker.list(); }
    catch (error) {
      host.innerHTML = '<div class="env-panel"><div class="env-empty">' + escapeHtml(error.message) + '</div></div>';
      return;
    }
    if (!host.isConnected) return;
    this.paintDocker(host, data);
    this.dockerTimer = setTimeout(() => void this.loadDocker(), 5000);
  }

  paintDocker(host, data) {
    if (!data?.available) {
      host.innerHTML = '<div class="env-panel docker-panel"><section class="env-section"><h3 class="env-title">Docker</h3>' +
        '<div class="env-empty">' + escapeHtml(data?.error || 'Docker is not available') + '</div></section></div>';
      return;
    }
    const containers = data.containers || [];
    const volumes = data.volumes || [];
    host.innerHTML = '<div class="env-panel docker-panel">' +
      '<section class="env-section"><div class="env-section-head"><h3 class="env-title">Containers · ' + containers.length + '</h3>' +
        '<button type="button" class="mini-icon" data-docker-refresh title="Refresh">' + icon('refresh', 12) + '</button></div>' +
        (containers.length ? containers.map((container) => this.dockerRow(container)).join('') : '<div class="env-empty">No containers for this project</div>') +
      '</section>' +
      '<section class="env-section"><h3 class="env-title">Volumes · ' + volumes.length + '</h3>' +
        (volumes.length ? volumes.map((volume) => '<div class="docker-row static"><span class="docker-dot"></span><span class="docker-name">' + escapeHtml(volume.name) + '</span>' +
          '<span class="docker-state">' + escapeHtml(volume.driver) + '</span><div class="docker-sub">' + escapeHtml(volume.mountpoint || '') + '</div></div>').join('') : '<div class="env-empty">No volumes for this project</div>') +
      '</section>' +
      '<p class="env-empty">Only containers and volumes that belong to this project are listed. Agents create them with normal docker commands and they appear here.</p>' +
    '</div>';
    host.querySelector('[data-docker-refresh]')?.addEventListener('click', () => void this.loadDocker());
    for (const button of host.querySelectorAll('[data-docker-action]')) {
      button.addEventListener('click', () => void this.onDockerAction(button));
    }
  }

  dockerRow(container) {
    const running = container.running;
    const action = (name, iconName, title, danger = false) =>
      '<button class="mini-icon' + (danger ? ' danger' : '') + '" data-docker-action="' + name + '" title="' + title + '">' + icon(iconName, 11) + '</button>';
    return '<div class="docker-row" data-docker-row="' + escapeHtml(container.id) + '">' +
      '<span class="docker-dot ' + (running ? 'on' : 'off') + '"></span>' +
      '<span class="docker-name" title="' + escapeHtml(container.name) + '">' + escapeHtml(container.name) + '</span>' +
      '<span class="docker-state">' + escapeHtml(container.state) + '</span>' +
      '<span class="docker-actions">' +
        (running ? action('stop', 'stop', 'Stop') + action('restart', 'refresh', 'Restart') : action('start', 'play', 'Start')) +
        action('logs', 'terminal', 'Logs') +
        action('remove', 'trash', 'Remove', true) +
      '</span>' +
      '<div class="docker-sub">' + escapeHtml(container.image) + (container.ports?.length ? ' · ' + escapeHtml(container.ports.join(' ')) : '') + '</div>' +
      '<pre class="docker-logs is-hidden"></pre>' +
    '</div>';
  }

  async onDockerAction(button) {
    const row = button.closest('[data-docker-row]');
    const id = row?.dataset.dockerRow;
    const action = button.dataset.dockerAction;
    if (!id || !action) return;
    if (action === 'logs') {
      const pre = row.querySelector('.docker-logs');
      if (!pre) return;
      if (!pre.classList.contains('is-hidden')) { pre.classList.add('is-hidden'); return; }
      pre.classList.remove('is-hidden');
      pre.textContent = 'Loading logs…';
      try { pre.textContent = (await window.qoder.docker.logs({ id, tail: 200 })) || '(no logs)'; }
      catch (error) { pre.textContent = error.message; }
      return;
    }
    if (action === 'remove') {
      const ok = await confirmDialog({ title: 'Remove container?', message: 'Container ' + id + ' is removed. Its volumes are kept.', confirmLabel: 'Remove', danger: true });
      if (!ok) return;
    }
    try {
      await window.qoder.docker.action({ id, action });
      toast('Docker: ' + action + ' · ' + id, 'success', { timeout: 1400 });
    } catch (error) { toast(error.message, 'error'); }
    void this.loadDocker();
  }

  renderEnvironment(body) {
    const info = this.workspaceInfo;
    const git = info?.git;
    const branch = git && git.available !== false ? (git.branch || 'main') : null;
    const changes = (this.activeSession?.changes || []).filter((change) => !change.reverted);
    const artifacts = [...new Set([...changes.map((change) => change.path), ...(this.recentFiles || [])])].slice(0, 12);
    body.innerHTML = '<div class="env-panel">' +
      '<section class="env-section"><h3 class="env-title">Environment</h3>' +
        '<button type="button" class="env-row" data-env="changes"><span class="env-icon">' + icon('diff', 13) + '</span><span class="env-label">' + (changes.length ? changes.length + ' changed file' + (changes.length === 1 ? '' : 's') : 'No changes') + '</span></button>' +
        '<div class="env-row static"><span class="env-icon">' + icon('monitor', 13) + '</span><span class="env-label">Local</span></div>' +
        '<button type="button" class="env-row" data-env="branch"><span class="env-icon">' + icon('git-branch', 13) + '</span><span class="env-label">' + escapeHtml(branch || 'no repository') + '</span></button>' +
        '<button type="button" class="env-row" data-env="terminal" title="Open the terminal to commit or push"><span class="env-icon">' + icon('terminal', 13) + '</span><span class="env-label">Commit or push</span></button>' +
      '</section>' +
      '<section class="env-section"><div class="env-section-head"><h3 class="env-title">Artifact</h3><button type="button" class="mini-icon" data-env="add" title="Add a file">' + icon('plus', 12) + '</button></div>' +
        '<div class="env-sub">Source</div>' +
        (artifacts.length ? artifacts.map((file) => '<button type="button" class="env-file" data-path="' + escapeHtml(file) + '">' + icon('file', 12) + '<span>' + escapeHtml(basename(file)) + '</span><small>' + escapeHtml(dirname(file) || '.') + '</small></button>').join('') : '<div class="env-empty">No artifacts yet</div>') +
      '</section></div>';
    for (const row of body.querySelectorAll('[data-env]')) {
      row.addEventListener('click', () => {
        const kind = row.dataset.env;
        if (kind === 'changes') this.openChangesPopover(row);
        else if (kind === 'branch') this.showBranchInfo(row);
        else if (kind === 'terminal') void this.terminal.toggle();
        else if (kind === 'add') this.openQuickOpen();
      });
    }
    for (const row of body.querySelectorAll('[data-path]')) row.addEventListener('click', () => this.openChange(row.dataset.path));
  }

  renderSuggestions() {
    if (!this.dom.suggestions) return;
    this.dom.suggestions.innerHTML = SUGGESTIONS.map((item) => '<button type="button" class="suggestion" data-prompt="' + escapeHtml(item.prompt) + '">' +
      '<span class="suggestion-icon">' + icon(item.icon, 14) + '</span><span class="suggestion-copy"><strong>' + escapeHtml(item.title) + '</strong><small>' + escapeHtml(item.prompt) + '</small></span>' + icon('arrow-up-right', 13) + '</button>').join('');
    for (const button of this.dom.suggestions.querySelectorAll('[data-prompt]')) {
      button.addEventListener('click', () => {
        this.homeComposer.setValue(button.dataset.prompt);
        this.homeComposer.focus();
      });
    }
  }

  updateHomeCopy() {
    const title = document.getElementById('home-title');
    if (title) {
      const ws = this.workspaceInfo && this.workspaceInfo.name;
      title.innerHTML = 'What can <em>LazyCoder</em> help you build' + (ws ? ' in <span class="home-ws">' + escapeHtml(ws) + '</span>' : '') + '?';
    }
    const sub = document.querySelector('.home-sub');
    if (sub) {
      sub.textContent = this.workspaceInfo
        ? 'Describe an outcome. LazyCoder explores ' + this.workspaceInfo.name + ', makes the change, and shows you every diff.'
        : 'Describe an outcome. LazyCoder explores your project, makes the change, and shows you every diff.';
    }
    const model = $('#home-model-label');
    if (model) {
      const info = this.engineDisplay(this.settings);
      model.textContent = info.connected ? info.model : 'Configure a model';
    }
  }

  engineDisplay(s = {}) {
    const engine = s.agentEngine || 'local';
    if (engine === 'claude') return { connected: true, label: 'Claude', model: s.claudeModel || 'Claude default' };
    if (engine === 'opencode') return { connected: true, label: 'OpenCode', model: s.opencodeModel || 'OpenCode' };
    if (engine === 'antigravity') return { connected: true, label: 'Antigravity', model: s.antigravityModel || 'Antigravity' };
    return { connected: Boolean(s.hasApiKey), label: 'Local', model: s.model || 'Local model' };
  }

  setView(name) {
    this.view = name;
    this.setupSidebarView(name);
  }

  async loadAutomations() {
    await this.automations.load();
  }

  openAutomationModal() {
    this.automations.openEditor(null);
  }

  async openAppSettings(tab) {
    try {
      const handle = await openSettings({
        tab: tab || 'general',
        onSaved: async () => {
          try {
            const next = await window.qoder.settings.get();
            this.settings = next;
            this.applySettings(next);
          } catch { /* keep current */ }
        }
      });
      if (this.settings.onboarded !== true && this.dom.onboarding && !this.dom.onboarding.classList.contains('is-hidden')) {
        // Settings can be opened from onboarding; leave it visible until a project is chosen.
      }
      return handle;
    } catch (error) {
      toast(error.message, 'error');
      return null;
    }
  }

  applySettings(settings) {
    const s = settings || {};
    const resolved = s.resolvedTheme || (s.theme === 'system' ? (window.matchMedia('(prefers-color-scheme: dark)').matches ? 'forest-dark' : 'forest-light') : s.theme) || 'forest-dark';
    document.documentElement.dataset.theme = resolved;
    document.documentElement.style.setProperty('--sidebar-width', (s.sidebarWidth || 244) + 'px');
    document.body.classList.toggle('density-compact', s.uiDensity === 'compact');
    document.body.classList.toggle('density-comfortable', s.uiDensity !== 'compact');
    document.body.classList.toggle('no-motion', s.animations === false);
    document.body.style.fontSize = Math.max(12, Math.min(18, Number(s.fontSize) || 13)) + 'px';
    const name = s.profile?.name || 'Local user';
    for (const id of ['profile-name']) { const el = document.getElementById(id); if (el) el.textContent = name; }
    for (const id of ['profile-avatar', 'dock-profile']) { const el = document.getElementById(id); if (el) el.textContent = initials(name); }
    const info = this.engineDisplay(s);
    const plan = $('#profile-plan');
    if (plan) plan.textContent = info.connected ? 'Local workspace · model connected' : 'Local workspace';
    const usage = $('#usage-detail');
    if (usage) usage.textContent = info.connected ? info.model + ' configured' : 'Bring your own key';
    this.homeComposer?.updateSettings();
    this.taskComposer?.updateSettings();
    this.updateStatus();
    this.updateHomeCopy();
  }

  async toggleTheme() {
    const current = document.documentElement.dataset.theme || 'forest-dark';
    const next = current.includes('dark') ? 'forest-light' : 'forest-dark';
    try {
      const settings = await window.qoder.settings.update({ theme: next });
      this.settings = { ...this.settings, ...settings, resolvedTheme: next };
      this.applySettings(this.settings);
    } catch (error) { toast(error.message, 'error'); }
  }

  updateStatus() {
    const git = this.workspaceInfo?.git || this.workspaceInfo?.branch || null;
    const branchLabel = $('#status-branch span:last-child');
    const gitReady = git && git.available !== false;
    if (branchLabel) branchLabel.textContent = gitReady ? (typeof git === 'string' ? git : (git.branch || 'repository')) : (this.workspaceInfo ? 'no git' : 'no repository');
    const workspaceLabel = $('#status-workspace span:last-child');
    if (workspaceLabel) workspaceLabel.textContent = this.workspaceInfo?.name || 'No project';
    const changes = (this.activeSession?.changes || []).filter((change) => !change.reverted).length;
    const changeLabel = $('#status-changes span:last-child');
    if (changeLabel) changeLabel.textContent = changes + (changes === 1 ? ' change' : ' changes');
    $('#status-changes')?.classList.toggle('has-changes', changes > 0);
    this.updateComposerStats();
    const sessionTokens = (this.activeSession?.messages || []).reduce((total, message) => total + (Number(message.usage?.totalTokens) || 0), 0);
    const percent = Math.min(100, Math.round((sessionTokens / 200000) * 100));
    const meter = $('#status-meter');
    const fill = $('#status-meter-fill');
    const meterLabel = $('#status-meter-label');
    if (fill) fill.style.width = percent + '%';
    if (meterLabel) meterLabel.textContent = formatTokens(sessionTokens);
    const railFill = $('#context-rail-fill');
    if (railFill) {
      // Keep a visible sliver for small usage; the exact figure is in the tooltip.
      railFill.style.height = (sessionTokens > 0 ? Math.max(percent, 2) : 0) + '%';
      const rail = $('#context-rail');
      rail?.classList.toggle('warn', percent >= 70 && percent < 90);
      rail?.classList.toggle('danger', percent >= 90);
      if (rail) rail.title = 'Context window ' + percent + '% · ' + formatExactTokens(sessionTokens) + ' of 200,000 tokens';
    }
    if (meter) {
      meter.classList.toggle('warn', percent >= 70);
      meter.title = 'Session tokens: ' + formatExactTokens(sessionTokens) + ' · context ' + percent + '% of 200,000';
    }
    const connection = $('#status-connection');
    if (connection) {
      const info = this.engineDisplay(this.settings);
      connection.classList.toggle('status-ok', info.connected);
      connection.classList.toggle('status-warn', !info.connected);
      const label = connection.querySelector('span:last-child');
      if (label) label.textContent = info.connected ? info.label : 'Not connected';
    }
    if (this.editor?.activeTab()?.kind === 'environment') this.editor.refreshActive();
  }

  composerStats(extra = {}) {
    const messages = this.activeSession?.messages || [];
    const sessionTokens = messages.reduce((total, message) => total + (Number(message.usage?.totalTokens) || 0), 0);
    const sessionUsage = messages.reduce((acc, message) => {
      const usage = message.usage;
      if (!usage) return acc;
      for (const key of ['inputTokens', 'cacheReadTokens', 'cacheWriteTokens', 'outputTokens', 'reasoningTokens', 'totalTokens']) {
        acc[key] += Number(usage[key]) || 0;
      }
      return acc;
    }, { inputTokens: 0, cacheReadTokens: 0, cacheWriteTokens: 0, outputTokens: 0, reasoningTokens: 0, totalTokens: 0 });
    const lastAssistant = [...messages].reverse().find((message) => message.role === 'assistant' && message.usage);
    const timed = messages.filter((message) => message.timing?.decodeMs && message.usage?.outputTokens);
    const decodeMs = timed.reduce((total, message) => total + message.timing.decodeMs, 0);
    const decodeTokens = timed.reduce((total, message) => total + (Number(message.usage.outputTokens) || 0), 0);
    const tokensPerSecond = decodeMs > 0 ? Math.round((decodeTokens / (decodeMs / 1000)) * 10) / 10 : (Number(lastAssistant?.timing?.tokensPerSecond) || 0);
    return { sessionUsage, sessionTokens, lastUsage: lastAssistant?.usage || null, timing: lastAssistant?.timing || null, tokensPerSecond, ...extra };
  }

  updateComposerStats(extra = {}) {
    const stats = this.composerStats(extra);
    this.homeComposer?.updateStats(stats);
    this.taskComposer?.updateStats(stats);
  }

  // Live speed while a turn streams: tokens are estimated from the streamed
  // text until the engine reports exact usage at the end of the turn.
  updateLiveStats() {
    const stream = this.stream;
    if (!stream) return;
    const decodeMs = stream.firstDeltaAt ? Date.now() - stream.firstDeltaAt : 0;
    const liveTokens = Math.round(stream.outputChars / 4);
    const liveSpeed = decodeMs > 250 && liveTokens ? Math.round((liveTokens / (decodeMs / 1000)) * 10) / 10 : 0;
    this.updateComposerStats({ live: true, liveTokens, liveSpeed });
  }

  openContextPopover(anchor) {
    const messages = this.activeSession?.messages || [];
    const used = messages.reduce((total, message) => total + (Number(message.usage?.totalTokens) || 0), 0);
    const percent = Math.min(100, Math.round((used / 200000) * 100));
    const pop = openPopover(anchor, '<div class="popover-title">Context window</div>' +
      '<div class="usage-detail-row"><span>Used</span><b>' + formatExactTokens(used) + ' tokens</b></div>' +
      '<div class="usage-detail-row"><span>Limit</span><b>200,000 tokens</b></div>' +
      '<div class="usage-detail-row"><span>Messages</span><b>' + messages.length + '</b></div>' +
      '<div class="ctx-meter"><span style="width:' + percent + '%"></span></div>' +
      '<p class="ctx-note">Shows how much context this task uses. Compression summarizes earlier messages, takes a moment and uses a small number of tokens.</p>' +
      '<button type="button" class="btn btn-outline btn-sm ctx-compress" data-compress>' + icon('refresh', 12) + '<span>Compress context</span></button>',
      { align: 'right' });
    pop?.querySelector('[data-compress]')?.addEventListener('click', () => { closePopover(); void this.compactActive(); });
  }

  openProfileMenu(anchor) {
    const name = this.settings.profile?.name || 'Local user';
    const items = [
      { id: 'settings', icon: 'settings', label: 'Settings…' },
      { id: 'usage', icon: 'grid', label: 'Usage…' },
      { id: 'models', icon: 'cpu', label: 'Model & provider' },
      { id: 'permissions', icon: 'shield', label: 'Access permissions' },
      { separator: true },
      { id: 'about', icon: 'info', label: 'About this build' }
    ];
    const html = '<div class="popover-profile"><span class="profile-avatar">' + escapeHtml(initials(name)) + '</span><span><strong>' + escapeHtml(name) + '</strong><small>' + escapeHtml(this.settings.profile?.email || 'Local workspace') + '</small></span></div><div class="popover-sep"></div>' + menuHtml(items);
    const pop = openPopover(anchor, html, { align: 'right' });
    hydrateIcons(pop);
    wireMenu(pop, items, (item) => item.id === 'usage' ? this.openUsage() : this.openAppSettings(item.id === 'settings' ? 'general' : item.id));
  }

  // Quick project switcher for the sidebar: known project roots plus an
  // explicit folder picker entry.
  openProjectSwitcher(anchor) {
    const roots = [...new Set([this.workspaceInfo?.root, ...this.sessions.map((session) => session.workspace)].filter(Boolean))];
    const html = '<div class="popover-title">Projects</div>' +
      (roots.length ? roots.map((root) => '<button type="button" class="popover-item ' + (root === this.workspaceInfo?.root ? 'active' : '') + '" data-project-root="' + escapeHtml(root) + '">' +
        icon('folder', 13) + '<span class="pi-main">' + escapeHtml(basename(root)) + '<small>' + escapeHtml(root) + '</small></span>' +
        (root === this.workspaceInfo?.root ? '<span class="pi-check">' + icon('check', 13) + '</span>' : '') + '</button>').join('')
        : '<div class="popover-empty">No projects yet</div>') +
      '<div class="popover-sep"></div>' +
      '<button type="button" class="popover-item" data-open-folder>' + icon('folder', 13) + '<span class="pi-main">Open folder…</span></button>';
    const pop = openPopover(anchor, html, { align: 'left' });
    hydrateIcons(pop);
    pop.addEventListener('click', (event) => {
      const row = event.target.closest('[data-project-root]');
      if (row) { closePopover(); void this.switchWorkspace(row.dataset.projectRoot); return; }
      if (event.target.closest('[data-open-folder]')) { closePopover(); void this.openProject(); }
    });
  }

  openProjectMenu(anchor) {    if (!this.workspaceInfo) {
      const items = [{ id: 'open', icon: 'folder-open', label: 'Open project folder…' }];
      const pop = openPopover(anchor, menuHtml(items), { align: 'left' });
      hydrateIcons(pop); wireMenu(pop, items, () => void this.openProject());
      return;
    }
    const host = this.info?.hostname || 'This machine';
    const editors = this.info?.editors || [];
    const primary = editors[0];
    const scripts = (this.settings.projectScripts || {})[this.workspaceInfo.root] || [];
    const git = this.workspaceInfo.git;
    const isRepo = git && git.available !== false;
    const html = '<div class="pm-head"><span class="pm-host">' + icon('monitor', 13) + '<span>' + escapeHtml(host) + '</span></span>' +
      '<button type="button" class="pm-icon" data-pm="reveal" title="Show in file manager">' + icon('folder', 14) + '</button></div>' +
      (primary ? '<button type="button" class="pm-row" data-pm="editor">' + icon('code', 14) + '<span>Open in ' + escapeHtml(primary.label) + '</span>' + (editors.length > 1 ? '<span class="pm-chevron">' + icon('chevron-right', 11) + '</span>' : '') + '</button>' : '') +
      '<button type="button" class="pm-row" data-pm="script">' + icon('plus', 14) + '<span>Add project script</span></button>' +
      scripts.map((script, index) => '<button type="button" class="pm-row pm-script" data-pm="run-script" data-script="' + index + '">' + icon('terminal', 12) + '<span>' + escapeHtml(script.name) + '</span><small>' + escapeHtml(script.command) + '</small></button>').join('') +
      '<div class="pm-sep"></div>' +
      (isRepo
        ? '<button type="button" class="pm-row" data-pm="branch">' + icon('git-branch', 13) + '<span>' + escapeHtml(git.branch || 'repository') + '</span></button>'
        : '<button type="button" class="pm-row" data-pm="git-init">' + icon('git-branch', 13) + '<span>Initialize Git</span></button>') +
      '<button type="button" class="pm-row pm-muted" data-pm="close">' + icon('x', 13) + '<span>Close project</span></button>';
    const pop = openPopover(anchor, html, { align: 'left' });
    hydrateIcons(pop);
    pop.addEventListener('click', (event) => {
      const row = event.target.closest('[data-pm]');
      if (!row) return;
      const action = row.dataset.pm;
      if (action === 'reveal') { void window.qoder.workspace.reveal(''); closePopover(); }
      else if (action === 'editor') { if (editors.length > 1) this.openEditorMenu(row, editors); else void this.openInEditor(primary.id); }
      else if (action === 'script') { closePopover(); this.addProjectScript(); }
      else if (action === 'run-script') { const script = scripts[Number(row.dataset.script)]; closePopover(); if (script) void this.runProjectScript(script); }
      else if (action === 'git-init') { closePopover(); void this.initGit(); }
      else if (action === 'branch') { this.showBranchInfo(row); }
      else if (action === 'close') { closePopover(); void this.closeProject(); }
    });
  }

  openEditorMenu(anchor, editors) {
    const items = editors.map((editor) => ({ id: editor.id, icon: 'code', label: editor.label }));
    const pop = openPopover(anchor, menuHtml(items), { align: 'left' });
    hydrateIcons(pop);
    wireMenu(pop, items, (item) => void this.openInEditor(item.id));
  }

  async openInEditor(editorId) {
    try { await window.qoder.app.openInEditor(editorId); closePopover(); }
    catch (error) { toast(error.message, 'error'); }
  }

  addProjectScript() {
    openModal({
      title: 'Add project script',
      subtitle: 'Saved for this project and runnable from the project menu.',
      className: 'narrow',
      body: '<div class="field"><label for="script-name">Name</label><input class="input" id="script-name" placeholder="dev" autocomplete="off"></div>' +
        '<div class="field"><label for="script-command">Command</label><input class="input" id="script-command" placeholder="npm run dev" autocomplete="off" spellcheck="false"></div>',
      footer: '<button type="button" class="btn btn-quiet" data-script-cancel>Cancel</button><button type="button" class="btn btn-primary" data-script-save>Add script</button>',
      onMount: (node) => {
        const nameInput = node.querySelector('#script-name');
        const commandInput = node.querySelector('#script-command');
        nameInput.focus();
        node.querySelector('[data-script-cancel]')?.addEventListener('click', () => closeModal());
        node.querySelector('[data-script-save]')?.addEventListener('click', async () => {
          const name = nameInput.value.trim();
          const command = commandInput.value.trim();
          if (!name || !command) { toast('Name and command are required', 'error'); return; }
          const root = this.workspaceInfo?.root;
          if (!root) return;
          const all = { ...(this.settings.projectScripts || {}) };
          all[root] = [...(all[root] || []), { name, command }];
          try {
            this.settings = { ...this.settings, ...(await window.qoder.settings.update({ projectScripts: all })) };
            closeModal();
            toast('Project script added', 'success', { timeout: 1400 });
          } catch (error) { toast(error.message, 'error'); }
        });
      }
    });
  }

  async runProjectScript(script) {
    try { await this.terminal.run(script.command); }
    catch (error) { toast(error.message, 'error'); }
  }

  async initGit() {
    try {
      const git = await window.qoder.workspace.gitInit();
      this.workspaceInfo = { ...(this.workspaceInfo || {}), git };
      this.updateStatus();
      toast('Initialized Git repository', 'success', { timeout: 1600 });
    } catch (error) { toast(error.message, 'error'); }
  }

  async closeProject() {
    const ok = await confirmDialog({ title: 'Close project?', message: 'Open files and conversations stay available, but LazyCoder will no longer read this folder.', confirmLabel: 'Close project' });
    if (!ok) return;
    try {
      await window.qoder.workspace.close();
      this.applyWorkspace(null, true);
    } catch (error) { toast(error.message, 'error'); }
  }

  async showBranchInfo(anchor) {
    if (!this.workspaceInfo) { toast('Open a project to see repository details', 'info'); return; }
    let git = null;
    try { git = await window.qoder.workspace.git(); } catch { git = null; }
    const items = [
      { id: 'changes', icon: 'diff', label: 'Show changed files' },
      { id: 'refresh', icon: 'refresh', label: 'Refresh repository state' }
    ];
    const html = '<div class="popover-project"><strong>' + escapeHtml(git?.branch || 'No git repository') + '</strong><small>' + escapeHtml(this.workspaceInfo.root) + '</small></div>' +
      (git?.files?.length ? '<div class="popover-list">' + git.files.slice(0, 12).map((file) => '<span class="popover-file">' + escapeHtml(typeof file === 'string' ? file : file.path) + '</span>').join('') + '</div>' : '') +
      '<div class="popover-sep"></div>' + menuHtml(items);
    const pop = openPopover(anchor, html, { align: 'left' });
    hydrateIcons(pop);
    wireMenu(pop, items, (item) => {
      if (item.id === 'changes') this.showChangesPanel();
      else void this.onWorkspaceChanged(this.workspaceInfo);
    });
  }

  openChangesPopover(anchor) {
    const changes = this.activeSession?.changes || [];
    if (!changes.length) { toast('No file changes in this task yet', 'info', { timeout: 1400 }); return; }
    const rows = changes.map((change) => '<button type="button" class="popover-change" data-change="' + escapeHtml(change.path) + '">' +
      icon('file', 12) + '<span class="change-file"><strong>' + escapeHtml(basename(change.path)) + '</strong><small>' + escapeHtml(dirname(change.path) || '.') + '</small></span>' +
      (change.reverted ? '<span class="change-tag">reverted</span>' : '<span class="change-tag">diff</span>') + '</button>').join('');
    const pop = openPopover(anchor, '<div class="popover-head">Changed files<span>' + changes.length + '</span></div>' + rows, { align: 'left' });
    for (const row of pop.querySelectorAll('[data-change]')) row.addEventListener('click', () => { closePopover(); this.openChange(row.dataset.change); });
  }

  showChangesPanel() {
    const changes = this.activeSession?.changes || [];
    if (!changes.length) { toast('No file changes in this task yet', 'info'); return; }
    this.openChange(changes[0].path);
  }

  openChange(path) {
    const change = (this.activeSession?.changes || []).find((entry) => entry.path === path);
    if (change) this.editor.openChange(change);
    else void this.openFile(path);
  }

  async openFile(path) {
    if (!this.workspaceInfo) { toast('Open a project folder first', 'info'); return; }
    this.recentFiles = [path, ...(this.recentFiles || []).filter((entry) => entry !== path)].slice(0, 8);
    await this.editor.openFile(path);
    this.explorer.setActive(path);
  }

  openQuickOpen() {
    if (!this.workspaceInfo) { toast('Open a project folder first', 'info'); return; }
    let timer = null;
    openModal({
      title: 'Go to file',
      subtitle: 'Type a path or filename in ' + this.workspaceInfo.name,
      className: 'quick-open-modal',
      body: '<div class="quick-open"><span data-icon="search"></span><input class="input" id="quick-open-input" placeholder="Search files…" autocomplete="off" spellcheck="false"></div><div class="quick-open-results" id="quick-open-results"></div>',
      onClose: () => clearTimeout(timer),
      onMount: (node) => {
        const input = node.querySelector('#quick-open-input');
        const results = node.querySelector('#quick-open-results');
        const render = (files) => {
          if (!results.isConnected) return;
          results.innerHTML = files.length ? files.slice(0, 40).map((file, index) => '<button type="button" class="quick-open-row ' + (index === 0 ? 'active' : '') + '" data-file="' + escapeHtml(file.path) + '">' + icon('file', 12) + '<span>' + escapeHtml(file.path) + '</span></button>').join('') : '<div class="popover-empty">No matching files</div>';
          for (const row of results.querySelectorAll('[data-file]')) row.addEventListener('click', () => { closeModal(); void this.openFile(row.dataset.file); });
        };
        const run = async () => {
          try {
            const files = await window.qoder.workspace.search(input.value.trim());
            render(files);
          } catch { render([]); }
        };
        input.addEventListener('input', () => { clearTimeout(timer); timer = setTimeout(run, 120); });
        input.addEventListener('keydown', (event) => {
          if (event.key === 'Enter') { const first = results.querySelector('[data-file]'); if (first) { closeModal(); void this.openFile(first.dataset.file); } }
        });
        requestAnimationFrame(() => input.focus());
        void run();
      }
    });
  }

  async toggleTerminal() {
    await this.terminal.toggle();
  }

  async onFileAction(action, payload) {
    if (action === 'error') { toast(payload.message, 'error'); return; }
    if (!payload?.path) return;
    if (action === 'reveal') { void window.qoder.workspace.reveal(payload.path); return; }
    if (action === 'rename') {
      const next = await promptDialog({ title: 'Rename', label: 'New path', value: payload.path, confirmLabel: 'Rename' });
      if (!next || next === payload.path) return;
      try {
        await window.qoder.workspace.rename(payload.path, next);
        this.editor.closeForPath(payload.path);
        await this.refreshTree({ collapse: false });
      } catch (error) { toast(error.message, 'error'); }
      return;
    }
    if (action === 'delete') {
      const ok = await confirmDialog({ title: 'Move to trash?', message: payload.path + ' will be removed from disk.', confirmLabel: 'Delete', danger: true });
      if (!ok) return;
      try {
        await window.qoder.workspace.remove(payload.path);
        this.editor.closeForPath(payload.path);
        await this.refreshTree({ collapse: false });
      } catch (error) { toast(error.message, 'error'); }
    }
  }

  async createNewFile() {
    if (!this.workspaceInfo) { toast('Open a project folder first', 'info'); return; }
    const path = await promptDialog({ title: 'New file', label: 'Relative path', value: '', confirmLabel: 'Create' });
    if (!path) return;
    try {
      await window.qoder.workspace.create(path, '');
      await this.refreshTree({ collapse: false });
      await this.openFile(path);
    } catch (error) { toast(error.message, 'error'); }
  }

  async createNewFolder() {
    if (!this.workspaceInfo) { toast('Open a project folder first', 'info'); return; }
    const path = await promptDialog({ title: 'New folder', label: 'Relative path', value: '', confirmLabel: 'Create' });
    if (!path) return;
    try {
      await window.qoder.workspace.mkdir(path);
      await this.refreshTree({ collapse: false });
    } catch (error) { toast(error.message, 'error'); }
  }

  onKeyDown(event) {
    const mod = event.metaKey || event.ctrlKey;
    const key = event.key.toLowerCase();
    if (event.key === 'Escape') {
      if (this.paletteOpen) { this.palette.close(); return; }
      closePopover();
      return;
    }
    if (!mod) return;
    if (key === 'k') { event.preventDefault(); this.showPalette(); }
    else if (key === 'n') { event.preventDefault(); this.newTask(); }
    else if (key === 'b') { event.preventDefault(); this.toggleSidebar(); }
    else if (key === 'p' && event.shiftKey) { event.preventDefault(); this.showPalette(); }
    else if (key === 'p') { event.preventDefault(); this.openQuickOpen(); }
    else if (key === 's') { event.preventDefault(); void this.editor.save(); }
    else if (key === 'w') { const tab = !this.dom.context.classList.contains('is-hidden') && this.editor.activeTab(); if (tab) { event.preventDefault(); void this.editor.closeTab(tab.key); } }
    else if (key === ',') { event.preventDefault(); this.openAppSettings('general'); }
    else if (event.key === String.fromCharCode(96)) { event.preventDefault(); void this.terminal.toggle(); }
    else if (key === 'g' && event.shiftKey) { event.preventDefault(); this.showChangesPanel(); }
    else if (key === 't' && event.shiftKey) { event.preventDefault(); this.toggleTheme(); }
    else if (key === 'o') { event.preventDefault(); void this.openProject(); }
    else if (key === '=' || key === '+') { event.preventDefault(); void window.qoder.window.zoom('in'); }
    else if (key === '-') { event.preventDefault(); void window.qoder.window.zoom('out'); }
    else if (key === '0') { event.preventDefault(); void window.qoder.window.zoom('reset'); }
  }

  handleMenuAction(action) {
    if (!action) return;
    if (action === 'new-task') this.newTask();
    else if (action === 'open-project') void this.openProject();
    else if (action === 'quick-open' || action === 'search-files') this.openQuickOpen();
    else if (action === 'save-file') void this.editor.save();
    else if (action === 'close-tab') { const tab = !this.dom.context.classList.contains('is-hidden') && this.editor.activeTab(); if (tab) void this.editor.closeTab(tab.key); }
    else if (action === 'settings') this.openAppSettings('general');
    else if (action === 'palette') this.showPalette();
    else if (action === 'toggle-sidebar') this.toggleSidebar();
    else if (action === 'toggle-changes') this.showChangesPanel();
    else if (action === 'toggle-terminal') void this.terminal.toggle();
    else if (action === 'toggle-theme') void this.toggleTheme();
    else if (action.startsWith('error:')) toast(action.slice(6), 'error');
  }

  showOnboarding() {
    this.dom.shell.classList.remove('ready');
    this.dom.shell.classList.add('is-hidden');
    this.dom.onboarding.classList.remove('is-hidden');
    this.dom.onboarding.classList.add('ready');
    this.dom.onboarding.classList.remove('view-enter');
    void this.dom.onboarding.offsetWidth;
    this.dom.onboarding.classList.add('view-enter');
    const video = this.dom.onboarding.querySelector('video');
    if (video) { video.currentTime = 0; video.play().catch(() => {}); }
  }

  openSignInNotice() {
    const notice = $('#signin-notice');
    if (!notice) return;
    notice.classList.remove('is-hidden');
    $('#signin-connect')?.focus();
  }

  closeSignInNotice() {
    $('#signin-notice')?.classList.add('is-hidden');
  }

  showShell() {
    this.dom.onboarding.classList.remove('ready');
    this.dom.onboarding.classList.add('is-hidden');
    this.dom.shell.classList.remove('is-hidden');
    this.dom.shell.classList.add('ready');
    this.dom.shell.classList.remove('view-enter');
    void this.dom.shell.offsetWidth;
    this.dom.shell.classList.add('view-enter');
    setTimeout(() => window.dispatchEvent(new Event('resize')), 200);
  }

  async finishOnboarding() {
    try {
      const next = await window.qoder.settings.update({ onboarded: true });
      this.settings = { ...this.settings, ...next, onboarded: true };
    } catch { /* don't block entry */ }
    this.showShell();
    if (this.workspaceInfo) { await this.refreshTree({ collapse: true }); this.setupSidebarView('files'); }
  }

  notify(title, detail, type) {
    this.notices.unshift({ id: crypto.randomUUID(), title, detail, type: type || 'info', at: Date.now(), read: false });
    this.notices = this.notices.slice(0, 24);
    this.paintNotifications();
    if (this.notices.length === 1) toast(detail || title, type || 'info', { title, timeout: 2400 });
  }

  paintNotifications() {
    const button = $('#btn-notifications');
    if (!button) return;
    button.innerHTML = icon('bell', 16) + (this.notices.some((notice) => !notice.read) ? '<span class="notify-dot"></span>' : '');
    button.classList.toggle('has-notice', this.notices.some((notice) => !notice.read));
  }

  openNotifications(anchor) {
    const items = this.notices.length ? this.notices.map((notice) => '<div class="notice-item">' +
      '<span class="notice-dot ' + escapeHtml(notice.type) + '"></span><div class="notice-copy"><strong>' + escapeHtml(notice.title) + '</strong><p>' + escapeHtml(notice.detail || '') + '</p><small>' + escapeHtml(relativeTime(notice.at)) + '</small></div></div>').join('') : '<div class="popover-empty">Nothing yet. Completed tasks and errors will show up here.</div>';
    const html = '<div class="popover-head">Notifications<span>' + this.notices.length + '</span></div>' + items +
      (this.notices.length ? '<div class="popover-sep"></div><button type="button" class="popover-item" data-clear-notices><span class="pi-main">Clear all</span></button>' : '');
    const pop = openPopover(anchor, html, { align: 'right' });
    this.notices = this.notices.map((notice) => ({ ...notice, read: true }));
    this.paintNotifications();
    pop.querySelector('[data-clear-notices]')?.addEventListener('click', () => { this.notices = []; this.paintNotifications(); closePopover(); });
  }
}

const app = new App();
void app.init();
