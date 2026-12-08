import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { loadSqlJs, readAntigravityDatabase } from '../../src/main/services/antigravity-usage.js';

const appRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');

const concat = (...buffers) => Buffer.concat(buffers.map((buffer) => Buffer.from(buffer)));
const varint = (value) => {
  const out = [];
  let rest = value;
  while (rest > 127) { out.push((rest & 127) | 128); rest = Math.floor(rest / 128); }
  out.push(rest);
  return Buffer.from(out);
};
const bytesField = (field, data) => concat(varint(field * 8 + 2), varint(data.length), data);
const varintField = (field, value) => concat(varint(field * 8), varint(value));

function generationBlob() {
  const usage = concat(
    varintField(2, 100), varintField(5, 200), varintField(3, 50),
    varintField(9, 10), varintField(4, 5), bytesField(11, Buffer.from('use-1'))
  );
  const wrapper = bytesField(4, varintField(1, 1700000000));
  const generation = concat(
    varintField(3, 1016), bytesField(4, usage), bytesField(9, wrapper),
    bytesField(19, Buffer.from('Gemini 3.1 Pro'))
  );
  return bytesField(1, generation);
}

test('decodes Antigravity protobuf usage from a conversation database', async () => {
  const SQL = await loadSqlJs(appRoot);
  const db = new SQL.Database();
  db.run('CREATE TABLE gen_metadata (idx INTEGER, data BLOB)');
  db.run('INSERT INTO gen_metadata (idx, data) VALUES (?, ?)', [1, generationBlob()]);
  db.run('CREATE TABLE trajectory_metadata_blob (data BLOB)');
  const records = readAntigravityDatabase(db, 'session-1', 1);
  db.close();
  assert.equal(records.length, 1);
  const [record] = records;
  assert.equal(record.provider, 'antigravity');
  assert.equal(record.model, 'gemini-3.1-pro');
  assert.equal(record.sessionId, 'session-1');
  assert.equal(record.totals.uncachedInputTokens, 100);
  assert.equal(record.totals.cachedInputTokens, 200);
  assert.equal(record.totals.cacheCreationTokens, 5);
  assert.equal(record.totals.outputTokens, 50);
  assert.equal(record.totalTokens, 355);
  assert.equal(record.timestampMs, 1700000000000);
});

test('ignores databases that are not conversation stores', async () => {
  const SQL = await loadSqlJs(appRoot);
  const db = new SQL.Database();
  db.run('CREATE TABLE other (id INTEGER)');
  assert.deepEqual(readAntigravityDatabase(db, 'index', 1), []);
  db.close();
});
