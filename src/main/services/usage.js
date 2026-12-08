// Usage collector for the Usage dashboard. Reads this app's own sessions plus
// locally installed agent tools, without writing to any of them.
import fsp from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { execFile } from 'node:child_process';
import { promisify } from 'node:util';

const execFileAsync = promisify(execFile);
const HOUR_MS = 60 * 60 * 1000;
const DAY_MS = 24 * HOUR_MS;
const CACHE_TTL_MS = 60 * 1000;
const MAX_FILES = 4000;

export const USAGE_PROVIDERS = {
  lazycoder: { label: 'LazyCoder', color: '#4d9c61' },
  claude: { label: 'Claude Code', color: '#d97757' },
  opencode: { label: 'OpenCode', color: '#5b9bbd' },
  antigravity: { label: 'Antigravity', color: '#8c7bd1' }
};

const CLAUDE_SYNTHETIC_MODEL = '<synthetic>';

function tokenCount(value) {
  const n = Number(value);
  return Number.isFinite(n) && n > 0 ? Math.round(n) : 0;
}

function makeRecord({ provider, model, sessionId, timestampMs, uncachedInputTokens, cachedInputTokens, cacheCreationTokens, outputTokens, reasoningTokens, costUsd }) {
  const totals = {
    uncachedInputTokens: tokenCount(uncachedInputTokens),
    cachedInputTokens: tokenCount(cachedInputTokens),
    cacheCreationTokens: tokenCount(cacheCreationTokens),
    outputTokens: tokenCount(outputTokens),
    reasoningTokens: tokenCount(reasoningTokens)
  };
  const totalTokens = totals.uncachedInputTokens + totals.cachedInputTokens + totals.cacheCreationTokens + totals.outputTokens;
  if (!totalTokens && !costUsd) return null;
  return {
    provider, model: String(model || 'unknown'), sessionId: String(sessionId || ''),
    timestampMs: Number(timestampMs) || Date.now(), totals, totalTokens,
    costUsd: Number.isFinite(Number(costUsd)) ? Number(costUsd) : 0
  };
}

async function walkFiles(root, filter, out = [], depth = 0) {
  if (depth > 8 || out.length >= MAX_FILES) return out;
  let entries;
  try { entries = await fsp.readdir(root, { withFileTypes: true }); } catch { return out; }
  for (const entry of entries) {
    if (out.length >= MAX_FILES) break;
    const full = path.join(root, entry.name);
    if (entry.isDirectory()) await walkFiles(full, filter, out, depth + 1);
    else if (entry.isFile() && filter(entry.name)) out.push(full);
  }
  return out;
}

async function fileIsRecent(file, sinceMs) {
  try { const stat = await fsp.stat(file); return stat.mtimeMs >= sinceMs; } catch { return false; }
}

async function which(binary) {
  if (!binary) return null;
  const dirs = String(process.env.PATH || '').split(path.delimiter).filter(Boolean);
  for (const dir of dirs) {
    const candidate = path.join(dir, binary);
    try { await fsp.access(candidate); return candidate; } catch { /* next */ }
  }
  return null;
}

export class UsageService {
  constructor({ store, appRoot = process.cwd() } = {}) {
    this.store = store;
    this.appRoot = appRoot;
    this.cache = new Map();
  }

  async summary({ days = 1, force = false } = {}) {
    const windowDays = [1, 7, 30, 90].includes(Number(days)) ? Number(days) : 1;
    const key = 'd' + windowDays;
    const cached = this.cache.get(key);
    if (!force && cached && Date.now() - cached.at < CACHE_TTL_MS) return cached.value;
    const to = Date.now();
    const from = to - windowDays * DAY_MS;
    const records = [];
    const sources = [];
    sources.push(await this.collectOwn(from, records));
    sources.push(await this.collectClaude(from, records));
    sources.push(await this.collectOpenCode(windowDays, from, to, records));
    sources.push(await this.collectAntigravity(from, to, records));
    const providerSessions = {};
    for (const source of sources) if (source.sessions) providerSessions[source.id] = source.sessions;
    const value = this.aggregate({ days: windowDays, from, to, records, sources, providerSessions });
    this.cache.set(key, { at: Date.now(), value });
    return value;
  }

  async collectOwn(sinceMs, records) {
    const sessions = new Set();
    for (const session of this.store.sessions || []) {
      for (const message of session.messages || []) {
        if (!message.usage) continue;
        const at = Number(message.createdAt) || session.updatedAt || 0;
        if (at < sinceMs) continue;
        const usage = message.usage;
        const cached = tokenCount(usage.cacheReadTokens);
        const record = makeRecord({
          provider: 'lazycoder', model: message.model || session.model || 'local model', sessionId: session.id,
          timestampMs: at,
          uncachedInputTokens: Math.max(0, tokenCount(usage.inputTokens) - cached),
          cachedInputTokens: cached,
          cacheCreationTokens: usage.cacheWriteTokens,
          outputTokens: usage.outputTokens,
          reasoningTokens: usage.reasoningTokens,
          costUsd: usage.costUsd
        });
        if (record) { records.push(record); sessions.add(session.id); }
      }
    }
    return { id: 'lazycoder', label: 'LazyCoder', status: 'ok', sessions: sessions.size, message: null };
  }

  async collectClaude(sinceMs, records) {
    const home = os.homedir();
    const root = (process.env.CLAUDE_CONFIG_DIR || path.join(home, '.claude')).trim();
    const projects = path.join(root, 'projects');
    let exists = true;
    try { await fsp.access(projects); } catch { exists = false; }
    if (!exists) return { id: 'claude', label: 'Claude Code', status: 'missing', sessions: 0, message: 'No Claude Code transcripts found.' };
    const files = await walkFiles(projects, (name) => name.endsWith('.jsonl'));
    const since = sinceMs - 36 * HOUR_MS;
    const sessions = new Set();
    let scanned = 0;
    for (const file of files) {
      if (!(await fileIsRecent(file, since))) continue;
      scanned += 1;
      let text;
      try { text = await fsp.readFile(file, 'utf8'); } catch { continue; }
      const dedupe = new Map();
      for (const line of text.split('\n')) {
        if (!line.trim()) continue;
        let parsed;
        try { parsed = JSON.parse(line); } catch { continue; }
        if (parsed?.type !== 'assistant') continue;
        const message = parsed.message;
        if (!message || typeof message !== 'object') continue;
        const usage = message.usage;
        if (!usage || typeof usage !== 'object') continue;
        const model = typeof message.model === 'string' ? message.model : '';
        if (!model || model === CLAUDE_SYNTHETIC_MODEL) continue;
        const at = Date.parse(parsed.timestamp);
        if (!Number.isFinite(at) || at < sinceMs) continue;
        const sessionId = typeof parsed.sessionId === 'string' ? parsed.sessionId : path.basename(file, '.jsonl');
        const key = String(message.id || '') + ':' + String(parsed.requestId || '');
        const prev = dedupe.get(key) || { uncached: 0, cached: 0, cacheWrite: 0, output: 0, model, at, sessionId };
        dedupe.set(key, {
          uncached: Math.max(prev.uncached, tokenCount(usage.input_tokens)),
          cached: Math.max(prev.cached, tokenCount(usage.cache_read_input_tokens)),
          cacheWrite: Math.max(prev.cacheWrite, tokenCount(usage.cache_creation_input_tokens)),
          output: Math.max(prev.output, tokenCount(usage.output_tokens)),
          model, at, sessionId
        });
      }
      for (const entry of dedupe.values()) {
        const record = makeRecord({
          provider: 'claude', model: entry.model, sessionId: entry.sessionId, timestampMs: entry.at,
          uncachedInputTokens: entry.uncached, cachedInputTokens: entry.cached,
          cacheCreationTokens: entry.cacheWrite, outputTokens: entry.output
        });
        if (record) { records.push(record); sessions.add(entry.sessionId); }
      }
    }
    return { id: 'claude', label: 'Claude Code', status: 'ok', sessions: sessions.size, message: scanned ? null : 'No recent Claude Code transcripts.' };
  }

  async collectOpenCode(days, from, to, records) {
    const home = os.homedir();
    const dataDir = path.join(process.env.XDG_DATA_HOME || path.join(home, '.local', 'share'), 'opencode');
    const binary = process.env.OPENCODE_BIN || await which('opencode') || await which('opencode-ai') ||
      (await fsp.access(path.join(home, '.opencode', 'bin', 'opencode')).then(() => path.join(home, '.opencode', 'bin', 'opencode'), () => null));
    let hasData = true;
    try { await fsp.access(dataDir); } catch { hasData = false; }
    if (!binary) {
      return { id: 'opencode', label: 'OpenCode', status: hasData ? 'partial' : 'missing', sessions: 0, message: hasData ? 'OpenCode data found, but its CLI is not available for usage totals.' : 'OpenCode is not installed.' };
    }
    let stats;
    try {
      const { stdout } = await execFileAsync(binary, ['stats', '--json', '--full', '--days', String(Math.max(1, days))], { timeout: 30000, maxBuffer: 64 * 1024 * 1024, env: { ...process.env } });
      stats = JSON.parse(stdout);
    } catch (error) {
      return { id: 'opencode', label: 'OpenCode', status: 'partial', sessions: 0, message: 'OpenCode usage could not be read: ' + String(error.message || error).slice(0, 160) };
    }
    const rangeTo = Number(stats.range?.to) || to;
    const sessions = Number(stats.sessions) || 0;
    const models = Array.isArray(stats.models) ? stats.models : [];
    if (models.length) {
      for (const entry of models) {
        const model = entry.model || {};
        const name = model.providerID && model.providerID !== 'opencode' ? model.providerID + '/' + model.id : String(model.id || 'unknown');
        const record = makeRecord({
          provider: 'opencode', model: name, sessionId: 'opencode:stats', timestampMs: rangeTo,
          uncachedInputTokens: entry.tokens?.input, cachedInputTokens: entry.tokens?.cache?.read,
          cacheCreationTokens: entry.tokens?.cache?.write, outputTokens: entry.tokens?.output,
          reasoningTokens: entry.tokens?.reasoning, costUsd: entry.cost
        });
        if (record) records.push(record);
      }
    } else {
      const record = makeRecord({
        provider: 'opencode', model: 'opencode', sessionId: 'opencode:stats', timestampMs: rangeTo,
        uncachedInputTokens: stats.tokens?.input, cachedInputTokens: stats.tokens?.cache?.read,
        cacheCreationTokens: stats.tokens?.cache?.write, outputTokens: stats.tokens?.output,
        reasoningTokens: stats.tokens?.reasoning, costUsd: stats.cost
      });
      if (record) records.push(record);
    }
    return { id: 'opencode', label: 'OpenCode', status: 'ok', sessions, message: null };
  }

  async collectAntigravity(from, to, records) {
    const home = os.homedir();
    const roots = [
      ...['antigravity', 'antigravity-cli', 'antigravity-ide', 'antigravity-backup'].map((name) => path.join(home, '.gemini', name)),
      path.join(home, '.config', 'antigravity')
    ].filter((dir) => { try { return fs.existsSync(dir); } catch { return false; } });
    if (!roots.length) return { id: 'antigravity', label: 'Antigravity', status: 'missing', sessions: 0, message: 'Antigravity is not installed.' };
    try {
      const result = await readAntigravityUsage({ roots, appRoot: this.appRoot });
      for (const record of result.records) {
        if (record.timestampMs < from || record.timestampMs > to) continue;
        records.push({
          provider: 'antigravity', model: record.model, timestampMs: record.timestampMs, sessionId: record.sessionId,
          input: record.totals.uncachedInputTokens, cacheRead: record.totals.cachedInputTokens,
          cacheWrite: record.totals.cacheCreationTokens, output: record.totals.outputTokens,
          reasoning: record.totals.reasoningTokens, costUsd: 0
        });
      }
      const message = result.errors.length ? 'Some Antigravity databases could not be read.' : null;
      return { id: 'antigravity', label: 'Antigravity', status: message ? 'partial' : 'ok', sessions: result.sessions, message };
    } catch (error) {
      return { id: 'antigravity', label: 'Antigravity', status: 'partial', sessions: 0, message: 'Antigravity usage could not be read: ' + String(error.message || error).slice(0, 140) };
    }
  }

  aggregate({ days, from, to, records, sources, providerSessions = {} }) {
    const resolution = days <= 1 ? 'hour' : 'day';
    const bucketMs = days <= 1 ? HOUR_MS : DAY_MS;
    const start = Math.floor(from / bucketMs) * bucketMs;
    const bucketCount = Math.ceil((to - start) / bucketMs);
    const hourly = Array.from({ length: bucketCount }, (_, index) => ({ t: start + index * bucketMs, byProvider: {} }));
    const providers = new Map();
    const models = new Map();
    const totals = { uncachedInputTokens: 0, cachedInputTokens: 0, cacheCreationTokens: 0, outputTokens: 0, reasoningTokens: 0, totalTokens: 0, costUsd: 0 };
    for (const record of records) {
      const index = Math.min(hourly.length - 1, Math.max(0, Math.floor((record.timestampMs - start) / bucketMs)));
      const bucket = hourly[index];
      if (bucket) bucket.byProvider[record.provider] = (bucket.byProvider[record.provider] || 0) + record.totalTokens;
      const provider = providers.get(record.provider) || { id: record.provider, sessions: new Set(), totalTokens: 0, costUsd: 0 };
      if (record.sessionId) provider.sessions.add(record.sessionId);
      provider.totalTokens += record.totalTokens;
      provider.costUsd += record.costUsd;
      providers.set(record.provider, provider);
      const modelKey = record.provider + '\0' + record.model;
      const model = models.get(modelKey) || { provider: record.provider, model: record.model, totalTokens: 0, costUsd: 0, sessions: new Set() };
      model.totalTokens += record.totalTokens;
      model.costUsd += record.costUsd;
      if (record.sessionId) model.sessions.add(record.sessionId);
      models.set(modelKey, model);
      totals.uncachedInputTokens += record.totals.uncachedInputTokens;
      totals.cachedInputTokens += record.totals.cachedInputTokens;
      totals.cacheCreationTokens += record.totals.cacheCreationTokens;
      totals.outputTokens += record.totals.outputTokens;
      totals.reasoningTokens += record.totals.reasoningTokens;
      totals.totalTokens += record.totalTokens;
      totals.costUsd += record.costUsd;
    }
    const providerList = [...providers.values()].map((entry) => ({
      kind: entry.id,
      sessions: providerSessions[entry.id] ?? entry.sessions.size,
      tokens: entry.totalTokens,
      costUsd: entry.costUsd,
      share: totals.totalTokens ? entry.totalTokens / totals.totalTokens : 0,
      costShare: totals.costUsd ? entry.costUsd / totals.costUsd : 0
    })).sort((a, b) => b.tokens - a.tokens);
    const modelList = [...models.values()].map((entry) => ({
      provider: entry.provider,
      model: entry.model,
      sessions: entry.sessions.size,
      tokens: entry.totalTokens,
      costUsd: entry.costUsd,
      share: totals.totalTokens ? entry.totalTokens / totals.totalTokens : 0
    })).sort((a, b) => b.tokens - a.tokens);
    const sessionTotal = providerList.reduce((sum, entry) => sum + entry.sessions, 0);
    return {
      days, from, to, resolution,
      providers: providerList,
      models: modelList,
      series: hourly.map((bucket) => ({ start: bucket.t, values: bucket.byProvider })),
      totals: {
        tokens: totals.totalTokens,
        input: totals.uncachedInputTokens,
        cacheRead: totals.cachedInputTokens,
        cacheWrite: totals.cacheCreationTokens,
        output: totals.outputTokens,
        reasoning: totals.reasoningTokens,
        costUsd: totals.costUsd,
        sessions: sessionTotal
      },
      sources: sources.map((source) => ({
        kind: source.id,
        label: source.label,
        available: source.status !== 'missing',
        sessions: source.sessions,
        tokens: source.tokens || 0,
        note: source.message
      }))
    };
  }
}
