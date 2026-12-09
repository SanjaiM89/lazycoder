import fs from 'node:fs';
import path from 'node:path';

export const DEFAULT_SETTINGS = {
  schemaVersion: 2,
  theme: 'forest-dark',
  baseUrl: 'https://api.openai.com/v1',
  model: 'gpt-4o-mini',
  temperature: 0.7,
  maxTokens: 4096,
  systemPrompt: '',
  fontSize: 13,
  uiDensity: 'comfortable',
  sendKey: 'enter',
  animations: true,
  enableTools: true,
  sidebarWidth: 244,
  onboarded: false,
  language: 'en',
  profile: { name: 'Local user', email: '', color: '#4d9c61' },
  permissions: { read: true, write: false, commands: false },
  projectScripts: {},
  maxGoalRounds: 8,
  maxToolRounds: 25,
  reasoningEffort: 'auto',
  agentEngine: 'local',
  claudeModel: '',
  opencodeModel: '',
  antigravityModel: '',
  sandbox: true,
  subagents: true,
  acpHost: true,
  recentModels: []
};

const THEMES = new Set([
  'forest-light', 'bee-light', 'mint-light', 'light-parchment',
  'forest-dark', 'bee-dark', 'mint-dark', 'parchment-dark', 'system'
]);
const DENSITIES = new Set(['comfortable', 'compact']);
const SEND_KEYS = new Set(['enter', 'mod-enter']);

function clone(value) { return JSON.parse(JSON.stringify(value)); }

export class SettingsService {
  constructor(dir, secret) {
    this.file = path.join(dir, 'settings.json');
    this.secret = secret;
    this.data = clone(DEFAULT_SETTINGS);
    this.apiKey = '';
    this.claudeApiKey = '';
    this.opencodeApiKey = '';
    // Named secrets (links, passwords, tokens) kept out of the transcript and
    // injected into agent processes as environment variables.
    this.secrets = {};
    this.load();
  }

  load() {
    try {
      const raw = JSON.parse(fs.readFileSync(this.file, 'utf8'));
      for (const key of Object.keys(DEFAULT_SETTINGS)) {
        if (raw[key] !== undefined) this.data[key] = raw[key];
      }
      this.data.profile = { ...DEFAULT_SETTINGS.profile, ...(raw.profile || {}) };
      this.data.permissions = { ...DEFAULT_SETTINGS.permissions, ...(raw.permissions || {}) };
      if (this.data.theme === 'dark') this.data.theme = 'forest-dark';
      if (this.data.theme === 'light') this.data.theme = 'forest-light';
      if (raw.apiKeyEnc) {
        try { this.apiKey = this.secret.decrypt(raw.apiKeyEnc); }
        catch { this.apiKey = ''; }
      } else if (raw.apiKeyPlain) {
        this.apiKey = raw.apiKeyPlain;
      }
      if (raw.claudeApiKeyEnc) {
        try { this.claudeApiKey = this.secret.decrypt(raw.claudeApiKeyEnc); }
        catch { this.claudeApiKey = ''; }
      } else if (raw.claudeApiKeyPlain) {
        this.claudeApiKey = raw.claudeApiKeyPlain;
      }
      if (raw.opencodeApiKeyEnc) {
        try { this.opencodeApiKey = this.secret.decrypt(raw.opencodeApiKeyEnc); }
        catch { this.opencodeApiKey = ''; }
      } else if (raw.opencodeApiKeyPlain) {
        this.opencodeApiKey = raw.opencodeApiKeyPlain;
      }
      try {
        const stored = raw.secretsEnc
          ? JSON.parse(this.secret.decrypt(raw.secretsEnc))
          : raw.secretsPlain ? JSON.parse(raw.secretsPlain) : null;
        if (stored && typeof stored === 'object' && !Array.isArray(stored)) {
          for (const [name, value] of Object.entries(stored)) {
            if (/^[A-Z][A-Z0-9_]{0,39}$/.test(name) && typeof value === 'string') this.secrets[name] = value;
          }
        }
      } catch { this.secrets = {}; }
    } catch {
      this.data = clone(DEFAULT_SETTINGS);
    }
  }

  save() {
    const payload = { ...this.data };
    if (this.apiKey) {
      if (this.secret.available()) payload.apiKeyEnc = this.secret.encrypt(this.apiKey);
      else payload.apiKeyPlain = this.apiKey;
    }
    if (this.claudeApiKey) {
      if (this.secret.available()) payload.claudeApiKeyEnc = this.secret.encrypt(this.claudeApiKey);
      else payload.claudeApiKeyPlain = this.claudeApiKey;
    }
    if (this.opencodeApiKey) {
      if (this.secret.available()) payload.opencodeApiKeyEnc = this.secret.encrypt(this.opencodeApiKey);
      else payload.opencodeApiKeyPlain = this.opencodeApiKey;
    }
    if (Object.keys(this.secrets).length) {
      const json = JSON.stringify(this.secrets);
      if (this.secret.available()) payload.secretsEnc = this.secret.encrypt(json);
      else payload.secretsPlain = json;
    }
    fs.mkdirSync(path.dirname(this.file), { recursive: true });
    const tmp = this.file + '.tmp';
    fs.writeFileSync(tmp, JSON.stringify(payload, null, 2));
    fs.renameSync(tmp, this.file);
  }

  get() {
    return {
      ...clone(this.data), apiKey: this.apiKey, claudeApiKey: this.claudeApiKey,
      opencodeApiKey: this.opencodeApiKey, secrets: { ...this.secrets }
    };
  }

  getPublic() {
    const { apiKey, claudeApiKey, opencodeApiKey, secrets, ...rest } = this.get();
    return {
      ...rest,
      // Values never leave the main process; the UI only lists the names.
      secretNames: Object.keys(secrets),
      hasApiKey: Boolean(apiKey), hasClaudeApiKey: Boolean(claudeApiKey), hasOpenCodeApiKey: Boolean(opencodeApiKey),
      encryptionAvailable: this.secret.available()
    };
  }

  /** Environment variables for agent-owned processes (never the transcript). */
  secretEnv() {
    return { ...this.secrets };
  }

  update(patch = {}) {
    const next = { ...this.data };
    if (patch.theme !== undefined) {
      if (!THEMES.has(patch.theme)) throw new Error('Unknown theme');
      next.theme = patch.theme;
    }
    if (patch.baseUrl !== undefined) {
      const url = String(patch.baseUrl).trim();
      let parsed;
      try { parsed = new URL(url); } catch { throw new Error('Base URL must be a valid http(s) URL'); }
      if (!/^https?:$/.test(parsed.protocol)) throw new Error('Base URL must use http or https');
      next.baseUrl = url.replace(/\/+$/, '');
    }
    if (patch.model !== undefined) {
      const model = String(patch.model).trim();
      if (!model) throw new Error('Model name is required');
      next.model = model.slice(0, 120);
    }
    if (patch.temperature !== undefined) {
      const t = Number(patch.temperature);
      if (!Number.isFinite(t) || t < 0 || t > 2) throw new Error('Temperature must be between 0 and 2');
      next.temperature = t;
    }
    if (patch.maxTokens !== undefined) {
      const n = Number(patch.maxTokens);
      if (!Number.isInteger(n) || n < 128 || n > 128000) throw new Error('Max tokens must be 128-128000');
      next.maxTokens = n;
    }
    if (patch.fontSize !== undefined) {
      const size = Number(patch.fontSize);
      if (!Number.isInteger(size) || size < 11 || size > 20) throw new Error('Font size must be 11-20');
      next.fontSize = size;
    }
    if (patch.sidebarWidth !== undefined) {
      const width = Number(patch.sidebarWidth);
      if (!Number.isFinite(width) || width < 208 || width > 420) throw new Error('Sidebar width must be 208-420');
      next.sidebarWidth = width;
    }
    if (patch.uiDensity !== undefined) {
      if (!DENSITIES.has(patch.uiDensity)) throw new Error('Unknown density');
      next.uiDensity = patch.uiDensity;
    }
    if (patch.sendKey !== undefined) {
      if (!SEND_KEYS.has(patch.sendKey)) throw new Error('Unknown send key preference');
      next.sendKey = patch.sendKey;
    }
    if (patch.language !== undefined) next.language = String(patch.language).slice(0, 12);
    if (patch.systemPrompt !== undefined) next.systemPrompt = String(patch.systemPrompt).slice(0, 12000);
    if (patch.animations !== undefined) next.animations = Boolean(patch.animations);
    if (patch.reasoningEffort !== undefined) {
      if (!['auto', 'low', 'medium', 'high'].includes(patch.reasoningEffort)) throw new Error('Unknown reasoning level');
      next.reasoningEffort = patch.reasoningEffort;
    }
    if (patch.maxGoalRounds !== undefined) {
      const rounds = Number(patch.maxGoalRounds);
      if (!Number.isInteger(rounds) || rounds < 1 || rounds > 50) throw new Error('Goal round limit must be 1-50');
      next.maxGoalRounds = rounds;
    }
    if (patch.maxToolRounds !== undefined) {
      const rounds = Number(patch.maxToolRounds);
      if (!Number.isInteger(rounds) || rounds < 1 || rounds > 200) throw new Error('Tool round limit must be 1-200');
      next.maxToolRounds = rounds;
    }
    if (patch.enableTools !== undefined) next.enableTools = Boolean(patch.enableTools);
    if (patch.onboarded !== undefined) next.onboarded = Boolean(patch.onboarded);
    if (patch.profile !== undefined) {
      next.profile = {
        name: String(patch.profile.name ?? next.profile.name).trim().slice(0, 60) || 'Local user',
        email: String(patch.profile.email ?? next.profile.email).trim().slice(0, 120),
        color: /^#[0-9a-f]{6}$/i.test(String(patch.profile.color || '')) ? patch.profile.color : next.profile.color
      };
    }
    if (patch.permissions !== undefined) {
      next.permissions = {
        read: Boolean(patch.permissions.read),
        write: Boolean(patch.permissions.write),
        commands: Boolean(patch.permissions.commands)
      };
    }
    if (patch.projectScripts !== undefined && patch.projectScripts && typeof patch.projectScripts === 'object') {
      const cleaned = {};
      for (const [root, scripts] of Object.entries(patch.projectScripts).slice(0, 50)) {
        if (!Array.isArray(scripts)) continue;
        const list = scripts.slice(0, 20).map((script) => ({
          name: String(script?.name || '').trim().slice(0, 60),
          command: String(script?.command || '').trim().slice(0, 500)
        })).filter((script) => script.name && script.command);
        if (list.length) cleaned[String(root).slice(0, 2000)] = list;
      }
      next.projectScripts = cleaned;
    }
    if (patch.recentModels !== undefined && Array.isArray(patch.recentModels)) {
      next.recentModels = patch.recentModels.map((m) => String(m).slice(0, 120)).filter(Boolean).slice(0, 8);
    }
    if (patch.secrets !== undefined && patch.secrets && typeof patch.secrets === 'object') {
      const nextSecrets = {};
      for (const [rawName, rawValue] of Object.entries(this.secrets)) nextSecrets[rawName] = rawValue;
      for (const [rawName, rawValue] of Object.entries(patch.secrets).slice(0, 100)) {
        const name = String(rawName || '').trim().toUpperCase().replace(/[^A-Z0-9_]/g, '_').replace(/^([0-9])/, 'S_$1').slice(0, 40);
        if (!/^[A-Z][A-Z0-9_]*$/.test(name)) throw new Error('Secret names use letters, digits and underscores, starting with a letter');
        if (rawValue === null || rawValue === '') delete nextSecrets[name];
        else nextSecrets[name] = String(rawValue).slice(0, 8192);
      }
      this.secrets = nextSecrets;
    }
    if (patch.apiKey !== undefined) this.apiKey = String(patch.apiKey).trim();
    if (patch.claudeApiKey !== undefined) this.claudeApiKey = String(patch.claudeApiKey).trim();
    if (patch.opencodeApiKey !== undefined) this.opencodeApiKey = String(patch.opencodeApiKey).trim();
    if (patch.agentEngine !== undefined) {
      if (!['local', 'claude', 'opencode', 'antigravity'].includes(patch.agentEngine)) throw new Error('Unknown agent engine');
      next.agentEngine = patch.agentEngine;
    }
    if (patch.claudeModel !== undefined) next.claudeModel = String(patch.claudeModel).trim().slice(0, 120);
    if (patch.opencodeModel !== undefined) next.opencodeModel = String(patch.opencodeModel).trim().slice(0, 160);
    if (patch.antigravityModel !== undefined) next.antigravityModel = String(patch.antigravityModel).trim().slice(0, 160);
    if (patch.sandbox !== undefined) next.sandbox = Boolean(patch.sandbox);
    if (patch.subagents !== undefined) next.subagents = Boolean(patch.subagents);
    if (patch.acpHost !== undefined) next.acpHost = Boolean(patch.acpHost);
    this.data = next;
    this.save();
    return this.getPublic();
  }

  reset() {
    this.data = clone(DEFAULT_SETTINGS);
    this.apiKey = '';
    this.claudeApiKey = '';
    this.opencodeApiKey = '';
    this.secrets = {};
    this.save();
    return this.getPublic();
  }
}
