#!/usr/bin/env node
// Validates registry/catalog.json, writes the static registry tree under
// registry/public, and copies the signed manifest + catalog into
// resources/registry for offline bundled use. The Ed25519 private key is read
// from MCP_REGISTRY_SIGNING_KEY (path to a PKCS#8 PEM file) or --key <path>.
// Never commit the private key.
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repoRoot = path.resolve(here, '..', '..');
const registryDir = path.join(repoRoot, 'registry');
const catalogPath = path.join(registryDir, 'catalog.json');
const publicDir = path.join(registryDir, 'public');
const resourceDir = path.join(repoRoot, 'resources', 'registry');
const PAGE_SIZE = 30;
const SCHEMA_VERSION = 1;
const KEY_ID = 'lazycoder-registry-2026-01';

const args = process.argv.slice(2);
const keyArgIndex = args.indexOf('--key');
let keyPath = keyArgIndex >= 0 ? args[keyArgIndex + 1] : (process.env.MCP_REGISTRY_SIGNING_KEY || '');
if (!keyPath) {
  console.error('Missing signing key. Set MCP_REGISTRY_SIGNING_KEY to a private key path or pass --key <path>.');
  process.exit(2);
}
keyPath = path.resolve(keyPath);

function fail(message) {
  console.error('Registry validation failed:', message);
  process.exit(1);
}

const isStringArray = (v) => Array.isArray(v) && v.every((x) => typeof x === 'string');
const catalog = JSON.parse(fs.readFileSync(catalogPath, 'utf8'));
if (catalog.schemaVersion !== SCHEMA_VERSION) fail('schemaVersion must be 1');
if (!Array.isArray(catalog.entries) || catalog.entries.length === 0) fail('entries must be a non-empty array');

const ids = new Set();
const allCategories = new Set();
for (const [index, e] of catalog.entries.entries()) {
  const where = `entries[${index}]${e && e.id ? ` (${e.id})` : ''}`;
  for (const key of ['id', 'name', 'vendor', 'category', 'description', 'type', 'auth',
                     'availability', 'sourceDocs', 'platforms']) {
    if (typeof e[key] !== 'string' && !Array.isArray(e[key])) fail(`${where}: missing ${key}`);
  }
  if (!/^[a-z0-9][a-z0-9-]*$/.test(e.id)) fail(`${where}: invalid id`);
  if (ids.has(e.id)) fail(`${where}: duplicate id`);
  ids.add(e.id);
  allCategories.add(e.category);
  if (!['stdio', 'remote', 'template'].includes(e.type)) fail(`${where}: bad type`);
  if (!['none', 'api-key', 'oauth', 'hosted-template'].includes(e.auth)) fail(`${where}: bad auth`);
  if (!['ready', 'needs-setup', 'documented'].includes(e.availability)) fail(`${where}: bad availability`);
  if (!/^https:\/\//.test(e.sourceDocs)) fail(`${where}: sourceDocs must be https`);
  if (!isStringArray(e.platforms) || e.platforms.length === 0) fail(`${where}: platforms required`);
  if (!isStringArray(e.setup) || e.setup.length === 0) fail(`${where}: setup checklist required`);
  if (e.type === 'stdio') {
    if (typeof e.command !== 'string' || !e.command) fail(`${where}: stdio requires command`);
    if (!isStringArray(e.args || [])) fail(`${where}: args must be strings`);
    if (e.command === 'python' || e.command === 'node') fail(`${where}: use a published entrypoint`);
  }
  if (e.type === 'remote') {
    if (typeof e.url !== 'string' || !e.url) fail(`${where}: remote requires url`);
    const parsed = new URL(e.url);
    const local = parsed.hostname === '127.0.0.1' || parsed.hostname === 'localhost';
    if (parsed.protocol !== 'https:' && !(local && parsed.protocol === 'http:')) {
      fail(`${where}: remote URL must be https (http allowed only for loopback)`);
    }
  }
  if (e.type === 'template') {
    if (e.url) fail(`${where}: templates must not guess a URL`);
    if (e.availability !== 'needs-setup') fail(`${where}: templates must be needs-setup`);
  }
  if (e.fields) {
    for (const f of e.fields) {
      if (!f.key || !f.label || !['env', 'args', 'header'].includes(f.into)) {
        fail(`${where}: invalid field definition`);
      }
    }
  }
  if (e.editor) {
    if (!e.testConnection) fail(`${where}: editor entries need testConnection guidance`);
    if (!e.safety) fail(`${where}: editor entries need a safety note`);
  }
}

// Deterministic ordering by category then name keeps manifest hashes stable.
const entries = [...catalog.entries].sort((a, b) =>
  a.category.localeCompare(b.category) || a.name.localeCompare(b.name) || a.id.localeCompare(b.id));

const normalizedCatalog = {
  schemaVersion: SCHEMA_VERSION,
  categories: [...allCategories].sort(),
  entries,
};

function sha256(bytes) {
  return crypto.createHash('sha256').update(bytes).digest('hex');
}
function jsonBytes(value) {
  return Buffer.from(JSON.stringify(value, null, 2) + '\n', 'utf8');
}

const files = new Map();
const catalogBytes = jsonBytes(normalizedCatalog);
files.set('v1/catalog.json', catalogBytes);

const pages = Math.max(1, Math.ceil(entries.length / PAGE_SIZE));
for (let page = 1; page <= pages; page++) {
  const slice = entries.slice((page - 1) * PAGE_SIZE, page * PAGE_SIZE);
  files.set(`v1/index/${page}.json`, jsonBytes({
    schemaVersion: SCHEMA_VERSION,
    page,
    pageSize: PAGE_SIZE,
    total: entries.length,
    pages,
    entries: slice,
  }));
}
files.set('v1/search.json', jsonBytes({
  schemaVersion: SCHEMA_VERSION,
  entries: entries.map((e) => ({
    id: e.id, name: e.name, vendor: e.vendor, category: e.category,
    description: e.description, auth: e.auth, type: e.type,
    availability: e.availability, icon: e.icon || '', keywords: e.keywords || [],
  })),
}));
for (const e of entries) {
  files.set(`v1/servers/${e.id}.json`, jsonBytes({ schemaVersion: SCHEMA_VERSION, server: e }));
}
files.set('oauth/client-metadata.json', jsonBytes({
  client_id: 'https://mcp.lazyconverter.space/oauth/client-metadata.json',
  client_name: 'LazyCode',
  client_uri: 'https://lazyconverter.space',
  redirect_uris: ['http://127.0.0.1/callback', 'http://localhost/callback'],
  grant_types: ['authorization_code', 'refresh_token'],
  response_types: ['code'],
  token_endpoint_auth_method: 'none',
  software_id: 'lazycode-mcp',
  software_version: '1.0',
}));
files.set('index.html', Buffer.from(`<!doctype html>
<html lang="en"><head><meta charset="utf-8"><title>LazyCode MCP Registry</title>
<meta name="viewport" content="width=device-width,initial-scale=1">
<style>body{font:16px/1.5 system-ui,sans-serif;max-width:720px;margin:40px auto;padding:0 20px;color:#18181b}code{background:#f4f4f5;padding:2px 5px;border-radius:4px}</style></head>
<body><h1>LazyCode MCP Registry</h1>
<p>Signed catalog of reviewed Model Context Protocol servers for LazyCode.</p>
<ul>
<li><a href="/v1/manifest.json"><code>/v1/manifest.json</code></a> — Ed25519-signed manifest of SHA-256 file hashes</li>
<li><a href="/v1/catalog.json"><code>/v1/catalog.json</code></a> — full catalog</li>
<li><code>/v1/index/{page}.json</code> — paged catalog (${PAGE_SIZE} per page)</li>
<li><code>/v1/servers/{id}.json</code> — single server details</li>
<li><a href="/v1/search.json"><code>/v1/search.json</code></a> — compact search index</li>
<li><a href="/oauth/client-metadata.json"><code>/oauth/client-metadata.json</code></a> — OAuth client metadata (CIMD)</li>
</ul></body></html>\n`, 'utf8'));

const manifestFiles = {};
for (const key of [...files.keys()].sort()) manifestFiles[key] = sha256(files.get(key));
const generatedAt = new Date().toISOString().replace(/\.\d{3}Z$/, 'Z');
const payload = [
  'lazycoder-mcp-registry-v1',
  String(SCHEMA_VERSION),
  generatedAt,
  KEY_ID,
  ...Object.keys(manifestFiles).map((key) => `${key}\t${manifestFiles[key]}`),
  '',
].join('\n');
const privateKey = crypto.createPrivateKey(fs.readFileSync(keyPath, 'utf8'));
const signature = crypto.sign(null, Buffer.from(payload, 'utf8'), privateKey).toString('base64');
const manifest = {
  schemaVersion: SCHEMA_VERSION,
  generatedAt,
  keyId: KEY_ID,
  files: manifestFiles,
  signature,
};

// Write public tree from scratch.
fs.rmSync(publicDir, { recursive: true, force: true });
for (const [rel, bytes] of files) {
  const dest = path.join(publicDir, ...rel.split('/'));
  fs.mkdirSync(path.dirname(dest), { recursive: true });
  fs.writeFileSync(dest, bytes);
}
const manifestBytes = jsonBytes(manifest);
fs.mkdirSync(path.join(publicDir, 'v1'), { recursive: true });
fs.writeFileSync(path.join(publicDir, 'v1', 'manifest.json'), manifestBytes);

// Bundled snapshot: exact bytes for manifest + full catalog.
fs.rmSync(resourceDir, { recursive: true, force: true });
fs.mkdirSync(path.join(resourceDir, 'v1'), { recursive: true });
fs.writeFileSync(path.join(resourceDir, 'manifest.json'), manifestBytes);
fs.writeFileSync(path.join(resourceDir, 'v1', 'catalog.json'), catalogBytes);

console.log(`Published ${entries.length} entries (${pages} page(s)) with key ${KEY_ID}.`);
console.log(`Manifest: ${path.relative(repoRoot, path.join(publicDir, 'v1', 'manifest.json'))}`);
console.log(`Catalog SHA-256: ${manifestFiles['v1/catalog.json']}`);
console.log(`Bundled snapshot: ${path.relative(repoRoot, resourceDir)}`);
