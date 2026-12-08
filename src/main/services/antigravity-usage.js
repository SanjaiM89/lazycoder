// Antigravity token-usage decoder.
//
// Antigravity stores each conversation in a SQLite database whose metadata
// columns are protobuf blobs. The field layout below is a reconstruction
// informed by the MIT-licensed DeepSeek/T3 Code reader
// (apps/server/src/provider/Drivers/antigravityUsageReader.ts), cross-checked
// against the databases present on this machine. Only token totals and model
// names are extracted; nothing is written back.
import fsp from 'node:fs/promises';
import path from 'node:path';

const ROOT_FIELDS = new Set([1]);
const GEN_FIELDS = new Set([3, 4, 9, 17, 19, 21]);
const STEP_FIELDS = new Set([1, 8, 9, 24, 28]);
const STEP_MODEL_FIELDS = new Set([1, 8, 12]);
const USAGE_FIELDS = new Set([1, 2, 3, 4, 5, 7, 9, 10, 11, 12]);
const RETRY_FIELDS = new Set([2]);
const TIME_WRAPPER_FIELDS = new Set([4]);
const TIMESTAMP_FIELDS = new Set([1, 2]);
const TRAJECTORY_FIELDS = new Set([2]);

const MODEL_IDS = new Map(Object.entries({
  246: 'gemini-2.5-pro', 312: 'gemini-2.5-flash', 313: 'gemini-2.5-flash-thinking',
  330: 'gemini-2.5-flash-lite', 281: 'claude-sonnet-4', 290: 'claude-opus-4',
  333: 'claude-sonnet-4-5', 340: 'claude-haiku-4-5', 343: 'gpt-oss-120b',
  1016: 'gemini-3.1-pro', 1018: 'gemini-3-flash', 1026: 'claude-opus-4-6',
  1035: 'claude-sonnet-4-6', 1047: 'gemini-3-flash', 1050: 'gemini-3.1-flash-lite'
}).map(([id, name]) => [Number(id), name]));

function readFields(bytes, wanted) {
  const result = new Map();
  if (!bytes || typeof bytes.length !== 'number') return result;
  let offset = 0;
  const varint = () => {
    const first = bytes[offset++];
    if (first === undefined) throw new Error('Invalid protobuf varint');
    if (first < 128) return first;
    let value = BigInt(first & 127);
    for (let shift = 7n; shift < 70n; shift += 7n) {
      const byte = bytes[offset++];
      if (byte === undefined || (shift === 63n && byte > 1)) throw new Error('Invalid protobuf varint');
      value |= BigInt(byte & 127) << shift;
      if (byte < 128) return value > BigInt(Number.MAX_SAFE_INTEGER) ? value : Number(value);
    }
    throw new Error('Invalid protobuf varint');
  };
  while (offset < bytes.length) {
    const tag = varint();
    if (typeof tag !== 'number') throw new Error('Invalid protobuf field');
    const number = Math.floor(tag / 8);
    const wire = tag % 8;
    if (number === 0) throw new Error('Invalid protobuf field');
    let value;
    if (wire === 0) value = varint();
    else if (wire === 1 || wire === 2 || wire === 5) {
      const length = wire === 2 ? varint() : wire === 1 ? 8 : 4;
      if (typeof length !== 'number' || length > bytes.length - offset) throw new Error('Truncated protobuf field');
      if (wire !== 2 || (wanted !== undefined && !wanted.has(number))) { offset += length; continue; }
      value = bytes.subarray(offset, offset + length);
      offset += length;
    } else throw new Error('Unsupported protobuf wire type');
    if (wanted !== undefined && !wanted.has(number)) continue;
    const entries = result.get(number);
    if (entries === undefined) result.set(number, [value]);
    else entries.push(value);
  }
  return result;
}

const numberAt = (value, key) => {
  const entry = value.get(key)?.[0];
  if (typeof entry === 'number') return entry;
  if (typeof entry === 'bigint') return Number(entry);
  return 0;
};
const bytesAt = (value, key) => {
  const entry = value.get(key)?.[0];
  return entry instanceof Uint8Array ? entry : undefined;
};
const nested = (value, key, wanted) => {
  const bytes = bytesAt(value, key);
  return bytes === undefined ? new Map() : readFields(bytes, wanted);
};
const textAt = (value, key) => {
  const bytes = bytesAt(value, key);
  if (bytes === undefined) return '';
  try { return new TextDecoder('utf-8', { fatal: true }).decode(bytes).trim(); } catch { return ''; }
};
const timestamp = (value) => {
  const seconds = numberAt(value, 1);
  return seconds > 0 ? seconds * 1000 + Math.floor(numberAt(value, 2) / 1e6) : null;
};

function modelName(name) {
  if (!name) return '';
  const normalized = name.toLowerCase().replace(/\s*\(([^)]*)\)\s*$/, '-$1').replace(/\s+/g, '-');
  if (normalized.startsWith('claude-')) {
    return normalized.replace(/^claude-(\d+(?:\.\d+)?)-(sonnet|opus|haiku)/, 'claude-$2-$1').replaceAll('.', '-');
  }
  return normalized;
}

function isConcreteModel(model) {
  return /^(?:gemini-\d|claude-(?:sonnet|opus|haiku)-\d|gpt-)/.test(model) && !/^gemini-3-flash-(?:agent(?:-[ab])?|[ab])$/.test(model);
}

function metadata(bytes, step) {
  const root = readFields(bytes, step ? STEP_FIELDS : ROOT_FIELDS);
  if (!step && bytesAt(root, 1) === undefined) throw new Error('Missing Antigravity generation metadata');
  const data = step ? root : nested(root, 1, GEN_FIELDS);
  const model = step ? nested(data, 24, STEP_MODEL_FIELDS) : data;
  const usage = bytesAt(data, step ? 9 : 4);
  const usages = usage === undefined ? [] : [readFields(usage.slice(), USAGE_FIELDS)];
  for (const retry of data.get(step ? 28 : 17) || []) {
    if (!(retry instanceof Uint8Array)) throw new Error('Invalid retry metadata');
    const retryUsage = bytesAt(readFields(retry, RETRY_FIELDS), 2);
    if (retryUsage !== undefined) usages.push(readFields(retryUsage.slice(), USAGE_FIELDS));
  }
  const names = [textAt(model, step ? 12 : 19), textAt(model, step ? 8 : 21)].map(modelName);
  return {
    model: names.find(isConcreteModel) ?? names.find((name) => name && !/^model[_-]/.test(name)) ?? '',
    modelId: numberAt(model, step ? 1 : 3) || (usage === undefined ? 0 : numberAt(usages[0], 1)),
    timestampMs: step
      ? (timestamp(nested(data, 8, TIMESTAMP_FIELDS)) ?? timestamp(nested(data, 1, TIMESTAMP_FIELDS)))
      : timestamp(nested(nested(data, 9, TIME_WRAPPER_FIELDS), 4, TIMESTAMP_FIELDS)),
    usages
  };
}

function rowsOf(db, sql, params = []) {
  const statement = db.prepare(sql);
  try {
    if (params.length) statement.bind(params);
    const rows = [];
    while (statement.step()) rows.push(statement.getAsObject());
    return rows;
  } finally { statement.free(); }
}

function tableNames(db) {
  return new Set(rowsOf(db, "SELECT name FROM sqlite_master WHERE type = 'table'").map((row) => row.name));
}

/** Decode one conversation database. `db` is a sql.js Database. */
export function readAntigravityDatabase(db, sessionId, fallbackTimestamp = Date.now()) {
  const tables = tableNames(db);
  if (!tables.has('gen_metadata') && !tables.has('steps')) return [];
  const readMetadata = (sql, step) => {
    const entries = [];
    for (const row of rowsOf(db, sql)) {
      if (step && row.data === null) continue;
      if (row.data === null || row.data === undefined) continue;
      const idx = Number(row.idx);
      if (!Number.isFinite(idx)) throw new Error('Invalid Antigravity metadata idx');
      entries.push({ idx, entry: metadata(row.data instanceof Uint8Array ? row.data : new Uint8Array(row.data), step) });
    }
    return entries.sort((a, b) => a.idx - b.idx);
  };
  const generations = tables.has('gen_metadata')
    ? readMetadata('SELECT rowid AS row_id, idx, data FROM gen_metadata ORDER BY rowid', false)
    : [];
  let trajectoryTimestamp = null;
  if (tables.has('trajectory_metadata_blob')) {
    for (const row of rowsOf(db, 'SELECT data FROM trajectory_metadata_blob')) {
      if (trajectoryTimestamp !== null) break;
      if (!row.data) continue;
      const bytes = row.data instanceof Uint8Array ? row.data : new Uint8Array(row.data);
      trajectoryTimestamp = timestamp(nested(nested(readFields(bytes, TRAJECTORY_FIELDS), 2, TIMESTAMP_FIELDS), 1, TIMESTAMP_FIELDS)) ??
        timestamp(nested(readFields(bytes, TRAJECTORY_FIELDS), 2, TIMESTAMP_FIELDS));
    }
  }
  const steps = tables.has('steps')
    ? readMetadata('SELECT rowid AS row_id, idx, metadata AS data FROM steps ORDER BY rowid', true)
    : [];
  const generationModels = new Map(generations.map(({ idx, entry }) => [idx, entry]));
  const knownModels = new Map();
  for (const { entry } of [...generations, ...steps]) {
    if (entry.modelId > 0 && isConcreteModel(entry.model)) {
      const previous = knownModels.get(entry.modelId);
      if (previous === undefined) knownModels.set(entry.modelId, entry.model);
      else if (previous !== entry.model) knownModels.set(entry.modelId, null);
    }
  }
  const records = [];
  for (const [source, entries] of [['step', steps], ['generation', generations]]) {
    for (const [index, { idx, entry }] of entries.entries()) {
      for (const [usageIndex, usage] of entry.usages.entries()) {
        const modelId = numberAt(usage, 1) || entry.modelId;
        const generation = source === 'step' ? generationModels.get(idx) : undefined;
        const matches = (meta) => modelId === 0 || meta.modelId === modelId;
        const model =
          matches(entry) && entry.model ? entry.model
            : generation && matches(generation) ? generation.model
              : knownModels.get(modelId) || MODEL_IDS.get(modelId) || (modelId ? 'antigravity-' + modelId : 'antigravity');
        const outputTokens = Math.max(numberAt(usage, 3), numberAt(usage, 9) + numberAt(usage, 10));
        const totals = {
          uncachedInputTokens: numberAt(usage, 2),
          cachedInputTokens: numberAt(usage, 5),
          cacheCreationTokens: numberAt(usage, 4),
          outputTokens,
          reasoningTokens: Math.min(outputTokens, numberAt(usage, 9))
        };
        if (totals.uncachedInputTokens + totals.cachedInputTokens + totals.cacheCreationTokens + outputTokens === 0) continue;
        const keys = [11, 12, 7].flatMap((key) => {
          const id = textAt(usage, key);
          return id ? ['antigravity:' + key + ':' + id] : [];
        });
        records.push({
          provider: 'antigravity',
          sessionId,
          timestampMs: entry.timestampMs ?? trajectoryTimestamp ?? fallbackTimestamp,
          model,
          totals,
          totalTokens: totals.uncachedInputTokens + totals.cachedInputTokens + totals.cacheCreationTokens + outputTokens,
          costUsd: 0,
          dedupeKey: keys[0] ?? 'antigravity:' + sessionId + ':' + source + ':' + index + ':' + usageIndex
        });
      }
    }
  }
  return records;
}

/** Load sql.js lazily so the app still boots when the optional dependency is absent. */
export async function loadSqlJs(directory) {
  const { default: initSqlJs } = await import('sql.js');
  return initSqlJs({ locateFile: (file) => path.join(directory, 'node_modules', 'sql.js', 'dist', file) });
}

/**
 * Read every Antigravity conversation database under the detected roots.
 * `openDatabase` is injectable for tests; by default sql.js is used.
 */
export async function readAntigravityUsage({ roots, appRoot, openDatabase }) {
  const databases = [];
  for (const root of roots) {
    const conversations = path.join(root, 'conversations');
    let entries = [];
    try { entries = await fsp.readdir(conversations); } catch { continue; }
    for (const name of entries) if (name.endsWith('.db')) databases.push(path.join(conversations, name));
  }
  if (!databases.length) return { records: [], sessions: 0, available: roots.length > 0, errors: [] };
  const SQL = openDatabase ? null : await loadSqlJs(appRoot);
  const records = [];
  const errors = [];
  for (const file of databases) {
    try {
      const db = openDatabase
        ? await openDatabase(file)
        : new SQL.Database(new Uint8Array(await fsp.readFile(file)));
      try {
        records.push(...readAntigravityDatabase(db, path.basename(file, '.db'), Date.now()));
      } finally { db.close?.(); }
    } catch (error) {
      errors.push(path.basename(file) + ': ' + String(error.message || error).slice(0, 120));
    }
  }
  const seen = new Set();
  const deduped = records.filter((record) => {
    if (seen.has(record.dedupeKey)) return false;
    seen.add(record.dedupeKey);
    return true;
  });
  return { records: deduped, sessions: databases.length, available: true, errors };
}
