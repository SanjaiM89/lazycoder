'use strict';
const { contextBridge, ipcRenderer } = require('electron');
const { CH } = require('../shared/channels.cjs');

const invoke = (channel, ...args) => ipcRenderer.invoke(channel, ...args);
const listen = (channel, callback) => {
  const listener = (_event, payload) => callback(payload);
  ipcRenderer.on(channel, listener);
  return () => ipcRenderer.removeListener(channel, listener);
};

contextBridge.exposeInMainWorld('qoder', {
  app: {
    info: () => invoke(CH.APP_INFO),
    openExternal: (url) => invoke(CH.APP_OPEN_EXTERNAL, url),
    chooseFiles: (options) => invoke(CH.APP_CHOOSE_FILES, options),
    copy: (text) => invoke(CH.APP_COPY, text),
    paste: () => invoke(CH.APP_PASTE),
    pasteImage: () => invoke(CH.APP_PASTE_IMAGE),
    showItem: (target) => invoke(CH.APP_SHOW_ITEM, target),
    openInEditor: (editorId) => invoke(CH.APP_OPEN_IN_EDITOR, editorId),
    stopProcess: (target) => invoke(CH.APP_STOP_PROCESS, target),
    backgroundStatus: (targets) => invoke(CH.APP_BACKGROUND_STATUS, targets),
    detectedModels: (provider) => invoke(CH.APP_DETECTED_MODELS, provider)
  },
  settings: {
    get: () => invoke(CH.SETTINGS_GET),
    update: (patch) => invoke(CH.SETTINGS_UPDATE, patch),
    test: (probe) => invoke(CH.SETTINGS_TEST, probe),
    reset: () => invoke(CH.SETTINGS_RESET)
  },
  workspace: {
    info: () => invoke(CH.WORKSPACE_INFO),
    open: () => invoke(CH.WORKSPACE_OPEN),
    setRoot: (root) => invoke(CH.WORKSPACE_SET_ROOT, root),
    close: () => invoke(CH.WORKSPACE_CLOSE),
    list: (rel) => invoke(CH.WORKSPACE_LIST, rel),
    read: (rel) => invoke(CH.WORKSPACE_READ, rel),
    write: (rel, content) => invoke(CH.WORKSPACE_WRITE, { path: rel, content }),
    create: (rel, content) => invoke(CH.WORKSPACE_CREATE, { path: rel, content }),
    mkdir: (rel) => invoke(CH.WORKSPACE_MKDIR, rel),
    rename: (from, to) => invoke(CH.WORKSPACE_RENAME, { from, to }),
    remove: (rel) => invoke(CH.WORKSPACE_DELETE, rel),
    search: (query) => invoke(CH.WORKSPACE_SEARCH, query),
    reveal: (rel) => invoke(CH.WORKSPACE_REVEAL, rel),
    openPath: (rel) => invoke(CH.WORKSPACE_OPEN_PATH, rel),
    git: () => invoke(CH.WORKSPACE_GIT),
    gitInit: () => invoke(CH.WORKSPACE_GIT_INIT),
    revertChanges: (sessionId) => invoke(CH.WORKSPACE_REVERT_CHANGES, sessionId),
    onChanged: (cb) => listen(CH.EV_WORKSPACE, cb)
  },
  sessions: {
    list: () => invoke(CH.SESSION_LIST),
    create: (payload) => invoke(CH.SESSION_CREATE, payload),
    get: (id) => invoke(CH.SESSION_GET, id),
    remove: (id) => invoke(CH.SESSION_DELETE, id),
    rename: (id, title) => invoke(CH.SESSION_RENAME, { id, title }),
    update: (id, patch) => invoke(CH.SESSION_UPDATE, { id, patch }),
    clear: (id) => invoke(CH.SESSION_CLEAR, id),
    onChanged: (cb) => listen(CH.EV_SESSION, cb)
  },
  chat: {
    send: (payload) => invoke(CH.CHAT_SEND, payload),
    abort: (requestId) => invoke(CH.CHAT_ABORT, requestId),
    retry: (payload) => invoke(CH.CHAT_RETRY, payload),
    compact: (payload) => invoke(CH.CHAT_COMPACT, payload),
    onChunk: (cb) => listen(CH.EV_CHUNK, cb),
    onReasoning: (cb) => listen(CH.EV_REASONING, cb),
    onDone: (cb) => listen(CH.EV_DONE, cb),
    onError: (cb) => listen(CH.EV_ERROR, cb),
    onAssistantStart: (cb) => listen(CH.EV_ASSISTANT_START, cb),
    onTool: (cb) => listen(CH.EV_TOOL, cb),
    onRetry: (cb) => listen(CH.EV_RETRY, cb)
  },
  docker: {
    list: () => invoke(CH.DOCKER_LIST),
    action: (payload) => invoke(CH.DOCKER_ACTION, payload),
    logs: (payload) => invoke(CH.DOCKER_LOGS, payload)
  },
  update: {
    onState: (callback) => listen(CH.EV_UPDATE, callback),
    check: () => invoke(CH.UPDATE_CHECK),
    download: () => invoke(CH.UPDATE_DOWNLOAD),
    install: () => invoke(CH.UPDATE_INSTALL),
    dismiss: () => invoke(CH.UPDATE_DISMISS)
  },
  terminal: {
    start: (payload) => invoke(CH.TERMINAL_START, payload),
    input: (payload) => invoke(CH.TERMINAL_INPUT, payload),
    stop: (id) => invoke(CH.TERMINAL_STOP, id),
    resize: (payload) => invoke(CH.TERMINAL_RESIZE, payload),
    onData: (cb) => listen(CH.EV_TERMINAL_DATA, cb),
    onExit: (cb) => listen(CH.EV_TERMINAL_EXIT, cb)
  },
  automations: {
    list: () => invoke(CH.AUTOMATION_LIST),
    save: (automation) => invoke(CH.AUTOMATION_SAVE, automation),
    remove: (id) => invoke(CH.AUTOMATION_DELETE, id),
    run: (id) => invoke(CH.AUTOMATION_RUN, id)
  },
  window: {
    minimize: () => invoke(CH.WINDOW_MINIMIZE),
    maximize: () => invoke(CH.WINDOW_MAXIMIZE),
    close: () => invoke(CH.WINDOW_CLOSE),
    toggleFullscreen: () => invoke(CH.WINDOW_TOGGLE_FULLSCREEN),
    zoom: (action) => invoke(CH.WINDOW_ZOOM, action),
    onMaximized: (cb) => listen(CH.WINDOW_STATE, cb)
  },
  menu: { onAction: (cb) => listen(CH.MENU_ACTION, cb) },
  preview: {
    onRpc: (cb) => listen(CH.PREVIEW_RPC_REQ, cb),
    replyRpc: (payload) => ipcRenderer.send(CH.PREVIEW_RPC_RES, payload)
  },
  goals: {
    set: (payload) => invoke(CH.GOAL_SET, payload),
    update: (payload) => invoke(CH.GOAL_UPDATE, payload),
    clear: (sessionId) => invoke(CH.GOAL_CLEAR, sessionId),
    onChanged: (cb) => listen(CH.EV_GOAL, cb)
  },
  usage: { summary: (days, force) => invoke(CH.USAGE_SUMMARY, { days, force }) }
});
