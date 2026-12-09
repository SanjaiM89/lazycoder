import { icon } from './icons.js';
import { escapeHtml } from './ui.js';
import { openModal, closeModal } from './modal.js';
import { toast } from './toasts.js';

const THEMES = [
  { id: 'forest-light', name: 'Forest', hint: 'Warm cream and sage', swatch: ['#f7f6f1', '#4b6f5a', '#d9e4dc'] },
  { id: 'bee-light', name: 'Bee', hint: 'Paper with amber', swatch: ['#f8f4e8', '#8a6d2f', '#eadbb8'] },
  { id: 'mint-light', name: 'Mint', hint: 'Cool and crisp', swatch: ['#f2f8f4', '#2f6d58', '#c8e4d6'] },
  { id: 'light-parchment', name: 'Parchment', hint: 'Editorial warmth', swatch: ['#f4efe6', '#6c5742', '#dfd1bd'] },
  { id: 'forest-dark', name: 'Forest dark', hint: 'Low-light evergreen', swatch: ['#191b1a', '#4d9c61', '#2d332e'] },
  { id: 'bee-dark', name: 'Bee dark', hint: 'Night with honey', swatch: ['#171410', '#efc85f', '#4d3a1f'] },
  { id: 'mint-dark', name: 'Mint dark', hint: 'Deep teal', swatch: ['#0d1512', '#7fe0bb', '#245044'] },
  { id: 'parchment-dark', name: 'Parchment dark', hint: 'Ink and ember', swatch: ['#171311', '#e6b18d', '#4a3328'] }
];

const PROVIDERS = [
  { id: 'openai', label: 'OpenAI', url: 'https://api.openai.com/v1', model: 'gpt-4o-mini' },
  { id: 'openrouter', label: 'OpenRouter', url: 'https://openrouter.ai/api/v1', model: 'anthropic/claude-sonnet-4' },
  { id: 'ollama', label: 'Ollama (local)', url: 'http://127.0.0.1:11434/v1', model: 'qwen2.5-coder:7b' },
  { id: 'lmstudio', label: 'LM Studio', url: 'http://127.0.0.1:1234/v1', model: 'local-model' },
  { id: 'custom', label: 'Custom', url: '', model: '' }
];

const TABS = [
  { id: 'general', label: 'General', icon: 'sliders' },
  { id: 'models', label: 'Models & provider', icon: 'cpu' },
  { id: 'permissions', label: 'Permissions', icon: 'shield' },
  { id: 'secrets', label: 'Secrets', icon: 'key' },
  { id: 'about', label: 'About', icon: 'info' }
];

export async function openSettings(options = {}) {
  let settings = await window.qoder.settings.get();
  let active = options.tab || 'general';
  const originalTheme = settings.theme;
  let saved = false;
  let clearKey = false;
  let models = [];
  let testState = null;
  let draftKey = '';
  // Pending secret changes: name -> value to add, or null to remove.
  const secretDraft = {};
  let draftClaudeKey = '';
  let draftOpenCodeKey = '';
  let rerendering = false;
  let closed = false;

  const root = document.getElementById('modal-root');
  root.classList.add('settings-open');
  const finishClose = () => {
    if (closed) return;
    closed = true;
    root.classList.remove('settings-open');
    if (!saved) applyPreview(originalTheme);
    options.onClosed?.(saved);
  };
  const render = () => {
    rerendering = true;
    try {
      const body = mainPanel();
      const modal = openModal({
        title: 'Settings',
        subtitle: 'Everything runs locally. Only your configured model endpoint receives prompts.',
        className: 'settings-modal',
        body: '<div class="settings-layout"><nav class="settings-nav">' + TABS.map((tab) =>
          '<button type="button" class="settings-nav-item ' + (tab.id === active ? 'active' : '') + '" data-tab="' + tab.id + '">' + icon(tab.icon, 14) + '<span>' + tab.label + '</span></button>').join('') +
          '<div class="settings-nav-foot"><span class="pill-dot"></span><span id="settings-key-state">' + (settings.hasApiKey ? 'Model connected' : 'No key stored') + '</span></div></nav>' +
          '<div class="settings-main"><div class="settings-scroll">' + body + '</div><div class="settings-actions"><button type="button" class="btn btn-ghost" data-settings-cancel>Cancel</button><button type="button" class="btn btn-primary" data-settings-save>Save changes</button></div></div></div>',
        onClose: () => { if (!rerendering) finishClose(); },
        onMount: (node) => {
          bind(node);
          bindTabs(node);
          if (active === 'about') void fillAbout(node, settings);
        }
      });
      // Keep scroll position per tab.
      const scroll = modal?.querySelector('.settings-scroll');
      if (scroll && options.scrollTop) scroll.scrollTop = options.scrollTop;
      return modal;
    } finally {
      rerendering = false;
    }
  };

  const bindTabs = (node) => {
    for (const button of node.querySelectorAll('[data-tab]')) {
      button.addEventListener('click', () => {
        const scroll = node.querySelector('.settings-scroll');
        if (scroll) options.scrollTop = scroll.scrollTop;
        if (node.querySelector('[data-field]')) {
          const patch = collect(node);
          settings = { ...settings, ...patch };
          if (patch.permissions) settings.permissions = { ...settings.permissions, ...patch.permissions };
        }
        active = button.dataset.tab;
        render();
      });
    }
  };

  const bind = (node) => {
    node.querySelector('[data-settings-cancel]').addEventListener('click', () => {
      if (!saved && node.querySelector('[data-theme-pick]')) applyPreview(originalTheme);
      closeSettings();
    });
    node.querySelector('[data-settings-save]').addEventListener('click', () => void save(node));
    for (const pick of node.querySelectorAll('[data-theme-pick]')) {
      pick.addEventListener('click', () => {
        for (const other of node.querySelectorAll('[data-theme-pick]')) other.classList.toggle('active', other === pick);
        applyPreview(pick.dataset.themePick);
      });
    }
    for (const range of node.querySelectorAll('input[type="range"][data-live-label]')) {
      const output = node.querySelector('[data-label-for="' + range.dataset.liveLabel + '"]');
      const update = () => { if (output) output.textContent = range.dataset.suffix ? range.value + range.dataset.suffix : range.value; };
      range.addEventListener('input', update); update();
    }
    const provider = node.querySelector('[data-provider]');
    if (provider) {
      provider.addEventListener('change', () => {
        const preset = PROVIDERS.find((item) => item.id === provider.value);
        if (!preset || preset.id === 'custom') return;
        const urlInput = node.querySelector('[data-field="baseUrl"]');
        const modelInput = node.querySelector('[data-field="model"]');
        if (urlInput && !urlInput.dataset.touched) urlInput.value = preset.url;
        if (modelInput && !modelInput.dataset.touched) modelInput.value = preset.model;
      });
    }
    for (const input of node.querySelectorAll('[data-field="baseUrl"], [data-field="model"]')) {
      input.addEventListener('input', () => { input.dataset.touched = '1'; });
    }
    const keyInput = node.querySelector('[data-field="apiKey"]');
    if (keyInput) {
      keyInput.addEventListener('input', () => { clearKey = false; draftKey = keyInput.value; updateKeyState(node); });
    }
    const reveal = node.querySelector('[data-reveal-key]');
    if (reveal && keyInput) reveal.addEventListener('click', () => { keyInput.type = keyInput.type === 'password' ? 'text' : 'password'; reveal.classList.toggle('active', keyInput.type === 'text'); });
    const revealClaude = node.querySelector('[data-reveal-claude-key]');
    const claudeKeyInput = node.querySelector('[data-field="claudeApiKey"]');
    if (claudeKeyInput) claudeKeyInput.addEventListener('input', () => { draftClaudeKey = claudeKeyInput.value; });
    if (revealClaude && claudeKeyInput) revealClaude.addEventListener('click', () => { claudeKeyInput.type = claudeKeyInput.type === 'password' ? 'text' : 'password'; revealClaude.classList.toggle('active', claudeKeyInput.type === 'text'); });
    const revealOpenCode = node.querySelector('[data-reveal-opencode-key]');
    const opencodeKeyInput = node.querySelector('[data-field="opencodeApiKey"]');
    if (opencodeKeyInput) opencodeKeyInput.addEventListener('input', () => { draftOpenCodeKey = opencodeKeyInput.value; });
    if (revealOpenCode && opencodeKeyInput) revealOpenCode.addEventListener('click', () => { opencodeKeyInput.type = opencodeKeyInput.type === 'password' ? 'text' : 'password'; revealOpenCode.classList.toggle('active', opencodeKeyInput.type === 'text'); });
    for (const card of node.querySelectorAll('[data-engine]')) {
      card.addEventListener('click', () => {
        for (const other of node.querySelectorAll('[data-engine]')) other.classList.toggle('active', other === card);
        node.querySelector('[data-engine-extras]')?.classList.toggle('is-hidden', card.dataset.engine === 'local');
      });
    }
    const secretAdd = node.querySelector('[data-secret-add]');
    if (secretAdd) secretAdd.addEventListener('click', () => {
      const nameInput = node.querySelector('[data-secret-name]');
      const valueInput = node.querySelector('[data-secret-value]');
      const name = String(nameInput?.value || '').trim().toUpperCase().replace(/[^A-Z0-9_]/g, '_');
      const value = String(valueInput?.value || '');
      if (!/^[A-Z][A-Z0-9_]{0,39}$/.test(name)) { toast('Secret names start with a letter and use A-Z, 0-9 and _', 'error'); return; }
      if (!value) { toast('Enter a value for the secret', 'error'); return; }
      secretDraft[name] = value;
      settings = { ...settings, secretNames: [...new Set([...(settings.secretNames || []), name])] };
      render();
    });
    for (const button of node.querySelectorAll('[data-secret-remove]')) {
      button.addEventListener('click', () => {
        const name = button.dataset.secretRemove;
        secretDraft[name] = null;
        settings = { ...settings, secretNames: (settings.secretNames || []).filter((entry) => entry !== name) };
        render();
      });
    }
    const clear = node.querySelector('[data-clear-key]');
    if (clear) clear.addEventListener('click', () => { clearKey = true; draftKey = ''; if (keyInput) keyInput.value = ''; updateKeyState(node); });
    const test = node.querySelector('[data-test-model]');
    if (test) test.addEventListener('click', () => void testModel(node, test));
    const reset = node.querySelector('[data-reset-settings]');
    if (reset) reset.addEventListener('click', () => void resetAll());
    for (const button of node.querySelectorAll('[data-open-external]')) {
      button.addEventListener('click', () => window.qoder.app.openExternal(button.dataset.openExternal));
    }
    for (const button of node.querySelectorAll('[data-copy-path]')) {
      button.addEventListener('click', async () => { await window.qoder.app.copy(button.dataset.copyPath); toast('Path copied', 'success'); });
    }
    for (const chip of node.querySelectorAll('[data-use-model]')) {
      chip.addEventListener('click', () => {
        const input = node.querySelector('[data-field="model"]');
        if (input) { input.value = chip.dataset.useModel; input.dataset.touched = '1'; }
      });
    }
    updateKeyState(node);
  };

  const updateKeyState = (node) => {
    const keyInput = node.querySelector('[data-field="apiKey"]');
    const state = node.querySelector('[data-key-state]');
    const footer = node.querySelector('#settings-key-state');
    if (footer) footer.textContent = clearKey ? 'Key will be removed' : settings.hasApiKey ? 'Model connected' : 'No key stored';
    if (!state) return;
    if (clearKey) state.textContent = 'The stored key will be removed when you save.';
    else if (keyInput?.value.trim()) state.textContent = settings.hasApiKey ? 'A new key will replace the stored key.' : 'A key will be stored when you save.';
    else if (settings.hasApiKey) state.textContent = settings.encryptionAvailable ? 'A key is stored, encrypted with the OS keychain.' : 'A key is stored in plain text (no OS keychain available).';
    else state.textContent = 'No API key stored yet.';
    const clear = node.querySelector('[data-clear-key]');
    if (clear) clear.hidden = !settings.hasApiKey;
  };

  const mainPanel = () => {
    if (active === 'general') {
      return '<section class="settings-section"><div class="settings-section-head"><h4>Profile</h4><p>Shown on tasks and comments.</p></div>' +
        '<div class="field-row two"><div class="field"><label>Display name</label><input class="input" data-field="profileName" value="' + escapeHtml(settings.profile?.name || '') + '"></div>' +
        '<div class="field"><label>Email (optional)</label><input class="input" data-field="profileEmail" value="' + escapeHtml(settings.profile?.email || '') + '"></div></div></section>' +
        '<section class="settings-section"><div class="settings-section-head"><h4>Appearance</h4><p>Theme, density and typography.</p></div>' +
        '<div class="theme-grid">' + THEMES.map((theme) =>
          '<button type="button" class="theme-card ' + (settings.theme === theme.id ? 'active' : '') + '" data-theme-pick="' + theme.id + '"><span class="theme-swatch"><em style="background:' + theme.swatch[0] + '"></em><i style="background:' + theme.swatch[1] + '"></i><b style="background:' + theme.swatch[2] + '"></b></span><span class="theme-name">' + theme.name + '</span><small>' + theme.hint + '</small></button>').join('') +
        '<button type="button" class="theme-card ' + (settings.theme === 'system' ? 'active' : '') + '" data-theme-pick="system"><span class="theme-swatch system"><i></i><b></b></span><span class="theme-name">System</span><small>Follow the desktop</small></button></div>' +
        '<div class="field-row two" style="margin-top:13px"><div class="field"><label>Interface scale <span data-label-for="fontSize" class="field-value">14px</span></label><input type="range" min="11" max="20" step="1" value="' + settings.fontSize + '" data-field="fontSize" data-live-label="fontSize" data-suffix="px"></div>' +
        '<div class="field"><label>Density</label><select class="select" data-field="uiDensity"><option value="comfortable"' + (settings.uiDensity === 'comfortable' ? ' selected' : '') + '>Comfortable</option><option value="compact"' + (settings.uiDensity === 'compact' ? ' selected' : '') + '>Compact</option></select></div></div>' +
        '<div class="field-row two"><div class="field"><label>Send message with</label><select class="select" data-field="sendKey"><option value="enter"' + (settings.sendKey === 'enter' ? ' selected' : '') + '>Enter</option><option value="mod-enter"' + (settings.sendKey === 'mod-enter' ? ' selected' : '') + '>Ctrl / ⌘ + Enter</option></select></div>' +
        '<div class="field"><label>Motion</label><label class="switch-row" style="border:0;padding:4px 0"><span class="switch-copy"><strong>Animations</strong><small>Reduce if motion feels distracting</small></span><span class="switch"><input type="checkbox" data-field="animations"' + (settings.animations ? ' checked' : '') + '><span></span></span></label></div></div></section>' +
        '<section class="settings-section"><div class="settings-section-head"><h4>Workspace</h4><p>Where tasks and chat history are kept.</p></div>' +
        '<div class="field-row two"><div class="field"><label>Sidebar width</label><input type="range" min="208" max="420" step="4" value="' + settings.sidebarWidth + '" data-field="sidebarWidth" data-live-label="sidebarWidth" data-suffix="px"></div>' +
        '<div class="field"><label>Language</label><select class="select" data-field="language"><option value="en"' + (settings.language === 'en' ? ' selected' : '') + '>English</option><option value="hi"' + (settings.language === 'hi' ? ' selected' : '') + '>हिन्दी</option><option value="ja"' + (settings.language === 'ja' ? ' selected' : '') + '>日本語</option><option value="zh"' + (settings.language === 'zh' ? ' selected' : '') + '>中文</option></select></div></div></section>';
    }
    if (active === 'models') {
      const matched = PROVIDERS.find((item) => item.url && settings.baseUrl?.startsWith(item.url)) || PROVIDERS.find((item) => item.id === 'custom');
      return '<section class="settings-section"><div class="settings-section-head"><h4>Provider</h4><p>Any OpenAI-compatible chat completions endpoint.</p></div>' +
        '<div class="field"><label>Preset</label><select class="select" data-provider>' + PROVIDERS.map((item) => '<option value="' + item.id + '"' + (item.id === matched.id ? ' selected' : '') + '>' + item.label + '</option>').join('') + '</select></div>' +
        '<div class="field"><label>Base URL</label><input class="input mono" data-field="baseUrl" value="' + escapeHtml(settings.baseUrl) + '" placeholder="https://api.openai.com/v1" spellcheck="false"><small>Include the API version path, but not <code>/chat/completions</code>.</small></div>' +
        '<div class="field-row two"><div class="field"><label>Model</label><input class="input mono" data-field="model" value="' + escapeHtml(settings.model) + '" placeholder="gpt-4o-mini" spellcheck="false"></div>' +
        '<div class="field"><label>API key</label><div class="input-wrap"><input class="input mono" type="password" data-field="apiKey" value="' + escapeHtml(draftKey) + '" placeholder="' + (settings.hasApiKey ? '•••••••••••• (stored)' : 'sk-…') + '" autocomplete="off" spellcheck="false"><button type="button" class="input-addon" data-reveal-key title="Show key">' + icon('eye', 13) + '</button></div></div></div>' +
        '<div class="key-row"><span class="key-note" data-key-state></span><button type="button" class="link-btn danger" data-clear-key hidden>Remove stored key</button></div>' +
        '<div class="inline-actions"><button type="button" class="btn btn-outline btn-sm" data-test-model>' + icon('plug', 13) + '<span>Test connection</span></button><span class="test-note" data-test-note>Checks the endpoint before saving.</span></div>' +
        (testState ? '<div class="test-result ' + (testState.ok ? 'ok' : 'bad') + '">' + icon(testState.ok ? 'check' : 'alert', 12) + '<span>' + escapeHtml(testState.message) + '</span></div>' : '') +
        (models.length ? '<div class="model-chips"><span class="eyebrow">Available at endpoint</span><div class="chip-wrap">' + models.slice(0, 24).map((model) => '<button type="button" class="model-chip" data-use-model="' + escapeHtml(model) + '">' + escapeHtml(model) + '</button>').join('') + '</div></div>' : '') +
        '</section>' +
        '<section class="settings-section"><div class="settings-section-head"><h4>Agent engine</h4><p>Choose the agent loop that runs your tasks.</p></div>' +
        '<div class="engine-picks"><button type="button" class="engine-card ' + ((settings.agentEngine || 'local') === 'local' ? 'active' : '') + '" data-engine="local">' + icon('code', 15) + '<span><strong>Local</strong><small>OpenAI-compatible endpoint with built-in tools</small></span></button>' +
        '<button type="button" class="engine-card ' + (settings.agentEngine === 'claude' ? 'active' : '') + '" data-engine="claude">' + icon('claude', 15) + '<span><strong>Claude Agent</strong><small>Claude Agent SDK with subagents and sandboxing</small></span></button>' +
        '<button type="button" class="engine-card ' + (settings.agentEngine === 'opencode' ? 'active' : '') + '" data-engine="opencode">' + icon('opencode', 15) + '<span><strong>OpenCode</strong><small>Drive the installed OpenCode CLI as the agent engine</small></span></button>' +
        '<button type="button" class="engine-card ' + (settings.agentEngine === 'antigravity' ? 'active' : '') + '" data-engine="antigravity">' + icon('antigravity', 15) + '<span><strong>Antigravity</strong><small>Drive the installed Antigravity CLI (agy) as the agent engine</small></span></button></div>' +
        '<div class="engine-extras' + ((settings.agentEngine && settings.agentEngine !== 'local') ? '' : ' is-hidden') + '" data-engine-extras>' +
        '<div class="field"><label>OpenCode model</label><input class="input mono" data-field="opencodeModel" value="' + escapeHtml(settings.opencodeModel || '') + '" placeholder="opencode/big-pickle" spellcheck="false"><small>Any model id printed by <code>opencode models</code>.</small></div>' +
        '<div class="field"><label>OpenCode API key</label><div class="input-wrap"><input class="input mono" type="password" data-field="opencodeApiKey" value="' + escapeHtml(draftOpenCodeKey) + '" placeholder="' + (settings.hasOpenCodeApiKey ? '•••••••••••• (stored)' : 'opencode.ai/console key') + '" autocomplete="off" spellcheck="false"><button type="button" class="input-addon" data-reveal-opencode-key title="Show key">' + icon('eye', 13) + '</button></div><small>With a key, OpenCode runs hosted by LazyCoder (ACP) so its tools, permissions and goals come from this app. Without one, the installed CLI runs its own loop and its free usage.</small></div>' +
        '<div class="field"><label>Antigravity model</label><input class="input mono" data-field="antigravityModel" value="' + escapeHtml(settings.antigravityModel || '') + '" placeholder="gemini-4-hydrogen-high" spellcheck="false"><small>Any model id printed by <code>agy models</code>.</small></div>' +
        '<div class="field-row two"><div class="field"><label>Anthropic API key</label><div class="input-wrap"><input class="input mono" type="password" data-field="claudeApiKey" value="' + escapeHtml(draftClaudeKey) + '" placeholder="' + (settings.hasClaudeApiKey ? '•••••••••••• (stored)' : 'sk-ant-…') + '" autocomplete="off" spellcheck="false"><button type="button" class="input-addon" data-reveal-claude-key title="Show key">' + icon('eye', 13) + '</button></div></div>' +
        '<div class="field"><label>Claude model</label><input class="input mono" data-field="claudeModel" value="' + escapeHtml(settings.claudeModel || '') + '" placeholder="claude-sonnet-4-5" spellcheck="false"></div></div>' +
        '<label class="switch-row"><span class="switch-copy"><strong>Host CLI engines (ACP)</strong><small>Run agy, and opencode once it has a key above, as ACP agents so file, terminal and permission actions go through this app.</small></span><span class="switch"><input type="checkbox" data-field="acpHost"' + (settings.acpHost !== false ? ' checked' : '') + '><span></span></span></label>' +
        '<label class="switch-row"><span class="switch-copy"><strong>Sandbox commands</strong><small>Use the SDK sandbox for shell commands when the platform supports it.</small></span><span class="switch"><input type="checkbox" data-field="sandbox"' + (settings.sandbox !== false ? ' checked' : '') + '><span></span></span></label>' +
        '<label class="switch-row"><span class="switch-copy"><strong>Subagents</strong><small>Let the agent delegate exploration and review to specialized subagents.</small></span><span class="switch"><input type="checkbox" data-field="subagents"' + (settings.subagents !== false ? ' checked' : '') + '><span></span></span></label>' +
        '</div></section>' +
        '<section class="settings-section"><div class="settings-section-head"><h4>Generation</h4><p>Controls for every request.</p></div>' +
        '<div class="field-row two"><div class="field"><label>Temperature <span class="field-value" data-label-for="temperature">' + Number(settings.temperature).toFixed(1) + '</span></label><input type="range" min="0" max="2" step="0.1" value="' + settings.temperature + '" data-field="temperature" data-live-label="temperature"></div>' +
        '<div class="field"><label>Max output tokens</label><input class="input" type="number" min="128" max="128000" step="128" data-field="maxTokens" value="' + settings.maxTokens + '"></div></div>' +
        '<div class="field-row two"><div class="field"><label>Max tool rounds</label><input class="input" type="number" min="1" max="200" step="1" data-field="maxToolRounds" value="' + (settings.maxToolRounds || 25) + '"><small>Safety cap on tool calls inside one turn.</small></div>' +
        '<div class="field"><label>Max goal rounds</label><input class="input" type="number" min="1" max="50" step="1" data-field="maxGoalRounds" value="' + (settings.maxGoalRounds || 8) + '"><small>Automatic continuation rounds for a goal.</small></div></div>' +
        '<label class="switch-row"><span class="switch-copy"><strong>Agent tools</strong><small>Let the model list, read, search, edit and run commands in this project.</small></span><span class="switch"><input type="checkbox" data-field="enableTools"' + (settings.enableTools ? ' checked' : '') + '><span></span></span></label>' +
        '<div class="field"><label>Custom instructions</label><textarea class="textarea mono" data-field="systemPrompt" rows="5" placeholder="Project conventions, preferred libraries, response style…">' + escapeHtml(settings.systemPrompt || '') + '</textarea><small>Appended to the built-in agent instructions.</small></div></section>';
    }
    if (active === 'secrets') {
      const names = [...new Set([...(settings.secretNames || []), ...Object.keys(secretDraft)])]
        .filter((name) => secretDraft[name] !== null);
      return '<section class="settings-section"><div class="settings-section-head"><h4>Secrets &amp; links</h4><p>Passwords, tokens and URLs the agent may need. Values are encrypted at rest (OS keychain when available) and injected as environment variables into agent processes - never written into the conversation.</p></div>' +
        (names.length
          ? '<div class="secret-list">' + names.map((name) => '<div class="secret-row"><span class="secret-name mono">' + escapeHtml(name) + '</span>' +
            '<span class="secret-tag">' + (Object.hasOwn(secretDraft, name) ? 'unsaved' : 'stored') + '</span><span class="secret-masked">••••••••</span>' +
            '<button type="button" class="link-btn danger" data-secret-remove="' + escapeHtml(name) + '">Remove</button></div>').join('') + '</div>'
          : '<p class="settings-empty">No secrets stored yet.</p>') +
        '<div class="field-row two" style="margin-top:12px"><div class="field"><label>Name</label><input class="input mono" data-secret-name placeholder="DEPLOY_URL" spellcheck="false" autocomplete="off"></div>' +
        '<div class="field"><label>Value</label><input class="input mono" type="password" data-secret-value placeholder="https://… or a password" autocomplete="off" spellcheck="false"></div></div>' +
        '<div class="inline-actions"><button type="button" class="btn btn-outline btn-sm" data-secret-add>' + icon('plus', 12) + '<span>Add secret</span></button>' +
        '<span class="test-note">Reference one in a command as <code>$NAME</code>.</span></div>' +
        (settings.encryptionAvailable === false ? '<div class="notice">' + icon('alert', 14) + '<p>No OS keychain is available, so secrets are stored in plain text in the settings file.</p></div>' : '') +
        '</section>';
    }
    if (active === 'permissions') {
      const permissions = settings.permissions || {};
      const rows = [
        { key: 'read', icon: 'eye', title: 'Read project files', desc: 'List, read and search files in the open project so the model can build context. Without this, LazyCoder cannot inspect your code.' },
        { key: 'write', icon: 'edit', title: 'Edit project files', desc: 'Create and modify files. Every edit is shown as a diff and can be reverted from the task.' },
        { key: 'commands', icon: 'terminal', title: 'Run commands', desc: 'Execute shell commands inside the project, capped at 20 seconds per command. Review prompts before enabling this.' }
      ];
      return '<section class="settings-section"><div class="settings-section-head"><h4>Tool permissions</h4><p>These gates are enforced in the main process, not only in the UI.</p></div>' +
        rows.map((row) => '<label class="permission-row"><span class="permission-icon">' + icon(row.icon, 14) + '</span><span class="permission-copy"><strong>' + row.title + '</strong><small>' + row.desc + '</small></span><span class="switch"><input type="checkbox" data-perm="' + row.key + '"' + (permissions[row.key] ? ' checked' : '') + '><span></span></span></label>').join('') +
        '<div class="notice">' + icon('shield', 14) + '<p><strong>Local by design.</strong> Files never leave this machine except as context in requests to the endpoint you choose. The renderer has no direct filesystem access.</p></div></section>' +
        '<section class="settings-section"><div class="settings-section-head"><h4>Notifications</h4><p>Optional desktop alerts when a long task finishes.</p></div><label class="switch-row"><span class="switch-copy"><strong>Task complete notifications</strong><small>Uses the operating system notification centre.</small></span><span class="switch"><input type="checkbox" data-field="notifications"' + (settings.notifications ? ' checked' : '') + '><span></span></span></label></section>';
    }
    return '<section class="settings-section about-hero"><img src="../../assets/ui/qoderLogo-B1z0eOSP.svg" alt="" class="about-logo"><div><h3>LazyCoder</h3><p class="about-version">Version ' + escapeHtml(settings.version || '0.6.2') + ' · independent reconstruction</p><p class="about-copy">A local-first agentic coding workspace rebuilt from the shipped Electron interface. The renderer, main process and preload are original code. No vendor binary is executed or redistributed.</p></div></section>' +
      '<section class="settings-section"><div class="settings-section-head"><h4>Environment</h4></div><div class="about-grid" id="about-grid"><span>Loading…</span></div>' +
      '<div class="inline-actions"><button type="button" class="btn btn-outline btn-sm" data-open-external="https://github.com/morluto/rea">' + icon('globe', 12) + '<span>REA</span></button><button type="button" class="btn btn-outline btn-sm" data-open-external="https://www.electronjs.org/">' + icon('external', 12) + '<span>Electron</span></button></div></section>' +
      '<section class="settings-section danger-zone"><div class="settings-section-head"><h4>Reset</h4><p>Restore defaults, clear the stored key and mark onboarding incomplete.</p></div><button type="button" class="btn btn-danger-ghost btn-sm" data-reset-settings>Reset all settings</button></section>';
  };

  const applyPreview = (theme) => {
    options.applyTheme?.(theme);
  };

  const collect = (node) => {
    const value = (name) => node.querySelector('[data-field="' + name + '"]');
    const patch = {};
    if (active === 'general') {
      patch.profile = { name: value('profileName').value, email: value('profileEmail').value, color: settings.profile?.color };
      patch.theme = node.querySelector('[data-theme-pick].active')?.dataset.themePick || settings.theme;
      patch.fontSize = Number(value('fontSize').value);
      patch.uiDensity = value('uiDensity').value;
      patch.sendKey = value('sendKey').value;
      patch.animations = value('animations').checked;
      patch.sidebarWidth = Number(value('sidebarWidth').value);
      patch.language = value('language').value;
    } else if (active === 'models') {
      patch.baseUrl = value('baseUrl').value;
      patch.model = value('model').value;
      patch.agentEngine = node.querySelector('[data-engine].active')?.dataset.engine || settings.agentEngine || 'local';
      patch.opencodeModel = value('opencodeModel')?.value ?? settings.opencodeModel ?? '';
      patch.antigravityModel = value('antigravityModel')?.value ?? settings.antigravityModel ?? '';
      patch.claudeModel = value('claudeModel')?.value ?? settings.claudeModel ?? '';
      patch.sandbox = value('sandbox') ? value('sandbox').checked : settings.sandbox;
      patch.subagents = value('subagents') ? value('subagents').checked : settings.subagents;
      patch.acpHost = value('acpHost') ? value('acpHost').checked : settings.acpHost;
      if (value('claudeApiKey')?.value.trim()) patch.claudeApiKey = value('claudeApiKey').value.trim();
      if (value('opencodeApiKey')?.value.trim()) patch.opencodeApiKey = value('opencodeApiKey').value.trim();
      patch.temperature = Number(value('temperature').value);
      patch.maxTokens = Number(value('maxTokens').value);
      patch.maxToolRounds = Number(value('maxToolRounds')?.value) || settings.maxToolRounds;
      patch.maxGoalRounds = Number(value('maxGoalRounds')?.value) || settings.maxGoalRounds;
      patch.enableTools = value('enableTools').checked;
      patch.systemPrompt = value('systemPrompt').value;
      patch.recentModels = [...new Set([value('model').value.trim(), ...(settings.recentModels || [])])].slice(0, 8);
      if (value('apiKey')?.value.trim()) draftKey = value('apiKey').value.trim();
      if (value('claudeApiKey')?.value.trim()) draftClaudeKey = value('claudeApiKey').value.trim();
      if (value('opencodeApiKey')?.value.trim()) draftOpenCodeKey = value('opencodeApiKey').value.trim();
    } else if (active === 'secrets') {
      if (Object.keys(secretDraft).length) patch.secrets = { ...secretDraft };
    } else if (active === 'permissions') {
      const permissions = {};
      for (const input of node.querySelectorAll('[data-perm]')) permissions[input.dataset.perm] = input.checked;
      patch.permissions = permissions;
      patch.notifications = value('notifications')?.checked || false;
    }
    return patch;
  };

  const save = async (node) => {
    const patch = collect(node);
    const merged = { ...settings, ...patch, permissions: { ...settings.permissions, ...(patch.permissions || {}) } };
    const full = {
      profile: merged.profile, theme: merged.theme, fontSize: merged.fontSize, uiDensity: merged.uiDensity,
      sendKey: merged.sendKey, animations: merged.animations, sidebarWidth: merged.sidebarWidth, language: merged.language,
      baseUrl: merged.baseUrl, model: merged.model, temperature: merged.temperature, maxTokens: merged.maxTokens,
      maxToolRounds: merged.maxToolRounds, maxGoalRounds: merged.maxGoalRounds,
      agentEngine: merged.agentEngine, claudeModel: merged.claudeModel, opencodeModel: merged.opencodeModel,
      antigravityModel: merged.antigravityModel, acpHost: merged.acpHost, sandbox: merged.sandbox, subagents: merged.subagents,
      enableTools: merged.enableTools, systemPrompt: merged.systemPrompt, recentModels: merged.recentModels,
      permissions: merged.permissions, notifications: merged.notifications,
      secrets: merged.secrets
    };
    if (clearKey) full.apiKey = '';
    else if (draftKey.trim()) full.apiKey = draftKey.trim();
    if (draftClaudeKey.trim()) full.claudeApiKey = draftClaudeKey.trim();
    if (draftOpenCodeKey.trim()) full.opencodeApiKey = draftOpenCodeKey.trim();
    try {
      settings = await window.qoder.settings.update(full);
      for (const name of Object.keys(secretDraft)) delete secretDraft[name];
      saved = true;
      options.onSaved?.(settings);
      toast('Settings saved', 'success', { timeout: 1800 });
      closeSettings();
    } catch (error) {
      toast(error.message, 'error');
    }
  };

  const testModel = async (node, button) => {
    if (node.querySelector('[data-field]')) settings = { ...settings, ...collect(node) };
    button.disabled = true;
    const note = node.querySelector('[data-test-note]');
    if (note) note.textContent = 'Testing…';
    testState = null;
    try {
      const probe = {
        baseUrl: node.querySelector('[data-field="baseUrl"]').value,
        model: node.querySelector('[data-field="model"]').value,
        apiKey: node.querySelector('[data-field="apiKey"]').value.trim() || undefined
      };
      const result = await window.qoder.settings.test(probe);
      testState = result.ok
        ? { ok: true, message: result.models?.length ? 'Connected. Found ' + result.models.length + ' models.' : (result.note || 'Endpoint connected.') }
        : { ok: false, message: result.error || 'Connection failed.' };
      models = result.models || [];
    } catch (error) {
      testState = { ok: false, message: error.message };
    } finally {
      button.disabled = false;
      if (!closed) {
        options.scrollTop = node.querySelector('.settings-scroll')?.scrollTop || 0;
        render();
      }
    }
  };

  const resetAll = async () => {
    try {
      settings = await window.qoder.settings.reset();
      options.onSaved?.(settings);
      applyPreview(settings.theme);
      saved = true;
      toast('Settings reset', 'info');
      closeSettings();
    } catch (error) { toast(error.message, 'error'); }
  };

  const closeSettings = () => {
    closeModal();
    finishClose();
  };

  render();
  return { close: closeSettings };
}

async function fillAbout(modal, settings) {
  const grid = modal?.querySelector('#about-grid');
  if (!grid) return;
  try {
    const info = await window.qoder.app.info();
    if (!grid.isConnected) return;
    grid.innerHTML = [
      ['Version', info.version],
      ['Electron', info.electron || '—'],
      ['Chromium', info.chrome || '—'],
      ['Node', info.node || '—'],
      ['Platform', info.platform + ' / ' + info.arch],
      ['Data', info.userData]
    ].map(([label, value]) => '<div class="about-row"><span>' + label + '</span>' + (label === 'Data'
      ? '<button type="button" class="mono path-button" data-copy-path="' + escapeHtml(value) + '">' + escapeHtml(value) + '</button>'
      : '<strong>' + escapeHtml(value) + '</strong>') + '</div>').join('');
    const button = grid.querySelector('[data-copy-path]');
    if (button) button.addEventListener('click', async () => { await window.qoder.app.copy(button.dataset.copyPath); toast('Path copied', 'success'); });
  } catch {
    grid.innerHTML = '<span>Environment unavailable</span>';
  }
}