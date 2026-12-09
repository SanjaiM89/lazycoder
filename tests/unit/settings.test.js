import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { SettingsService, DEFAULT_SETTINGS } from '../../src/main/services/settings.js';

function fakeSecret() {
  return {
    available: () => true,
    encrypt: (plain) => 'enc:' + Buffer.from(plain).toString('base64'),
    decrypt: (enc) => Buffer.from(enc.slice(4), 'base64').toString('utf8')
  };
}

function tmpdir() {
  return fs.mkdtempSync(path.join(os.tmpdir(), 'qoder-settings-'));
}

test('starts with defaults and no key', () => {
  const service = new SettingsService(tmpdir(), fakeSecret());
  assert.deepEqual(service.getPublic(), { ...DEFAULT_SETTINGS, secretNames: [], hasApiKey: false, hasClaudeApiKey: false, hasOpenCodeApiKey: false, encryptionAvailable: true });
});

test('stores an encrypted key and never returns it publicly', () => {
  const dir = tmpdir();
  const service = new SettingsService(dir, fakeSecret());
  const pub = service.update({ apiKey: 'sk-test-123' });
  assert.equal(pub.hasApiKey, true);
  assert.equal(pub.apiKey, undefined);
  const raw = fs.readFileSync(path.join(dir, 'settings.json'), 'utf8');
  assert.ok(raw.includes('apiKeyEnc'));
  assert.ok(!raw.includes('sk-test-123'));

  const reloaded = new SettingsService(dir, fakeSecret());
  assert.equal(reloaded.get().apiKey, 'sk-test-123');
});

test('falls back to plaintext when encryption is unavailable', () => {
  const dir = tmpdir();
  const service = new SettingsService(dir, { available: () => false });
  assert.equal(service.getPublic().encryptionAvailable, false);
  service.update({ apiKey: 'plain-key' });
  const raw = fs.readFileSync(path.join(dir, 'settings.json'), 'utf8');
  assert.ok(raw.includes('apiKeyPlain'));
  const reloaded = new SettingsService(dir, { available: () => false });
  assert.equal(reloaded.get().apiKey, 'plain-key');
});

test('stores an OpenCode API key encrypted and reports it publicly as a flag', () => {
  const dir = tmpdir();
  const service = new SettingsService(dir, fakeSecret());
  const pub = service.update({ opencodeApiKey: 'oc-test-123' });
  assert.equal(pub.hasOpenCodeApiKey, true);
  assert.equal(pub.opencodeApiKey, undefined);
  const raw = fs.readFileSync(path.join(dir, 'settings.json'), 'utf8');
  assert.ok(raw.includes('opencodeApiKeyEnc'));
  assert.ok(!raw.includes('oc-test-123'));

  const reloaded = new SettingsService(dir, fakeSecret());
  assert.equal(reloaded.get().opencodeApiKey, 'oc-test-123');
  assert.equal(reloaded.update({ opencodeApiKey: '' }).hasOpenCodeApiKey, false);
});

test('validates settings fields', () => {
  const service = new SettingsService(tmpdir(), fakeSecret());
  assert.throws(() => service.update({ theme: 'neon' }), /theme/i);
  assert.throws(() => service.update({ baseUrl: 'ftp://example.com' }), /http/);
  assert.throws(() => service.update({ model: '  ' }), /Model/);
  assert.throws(() => service.update({ temperature: 3 }), /Temperature/);
  assert.throws(() => service.update({ fontSize: 9 }), /Font size/);
  assert.throws(() => service.update({ sidebarWidth: 100 }), /Sidebar width/);
});

test('persists valid updates and clears keys', () => {
  const dir = tmpdir();
  const service = new SettingsService(dir, fakeSecret());
  service.update({ apiKey: 'secret', theme: 'forest-light', baseUrl: 'http://localhost:1234/v1/', model: 'm1', temperature: 0.2, fontSize: 16, sidebarWidth: 300 });
  const pub = service.update({ apiKey: '' });
  assert.equal(pub.hasApiKey, false);
  assert.equal(pub.baseUrl, 'http://localhost:1234/v1');
  const reloaded = new SettingsService(dir, fakeSecret());
  assert.equal(reloaded.get().apiKey, '');
  assert.equal(reloaded.get().theme, 'forest-light');
});

test('stores named secrets encrypted and only exposes their names', () => {
  const dir = tmpdir();
  const service = new SettingsService(dir, fakeSecret());
  const pub = service.update({ secrets: { deploy_url: 'https://example.com/hook', DB_PASSWORD: 'hunter2' } });
  assert.deepEqual(pub.secretNames.sort(), ['DB_PASSWORD', 'DEPLOY_URL'].sort());
  assert.equal(pub.secrets, undefined);
  const raw = fs.readFileSync(path.join(dir, 'settings.json'), 'utf8');
  assert.ok(raw.includes('secretsEnc'));
  assert.ok(!raw.includes('hunter2'));
  assert.equal(service.secretEnv().DB_PASSWORD, 'hunter2');

  const reloaded = new SettingsService(dir, fakeSecret());
  assert.equal(reloaded.secretEnv().DEPLOY_URL, 'https://example.com/hook');
  // A null value removes the secret.
  const afterRemove = reloaded.update({ secrets: { DB_PASSWORD: null } });
  assert.deepEqual(afterRemove.secretNames, ['DEPLOY_URL']);
  assert.equal(reloaded.secretEnv().DB_PASSWORD, undefined);
  // Names are normalized to environment-variable style; an empty one is rejected.
  assert.ok(reloaded.update({ secrets: { '9bad name': 'x' } }).secretNames.includes('S_9BAD_NAME'));
  assert.throws(() => reloaded.update({ secrets: { '': 'x' } }), /Secret names/);
});
