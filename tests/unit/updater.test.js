import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import crypto from 'node:crypto';
import { Updater } from '../../src/main/services/updater.js';

const dir = () => fs.mkdtempSync(path.join(os.tmpdir(), 'qoder-update-'));

function response({ json = null, bytes = null, ok = true, status = 200 } = {}) {
  return {
    ok, status,
    headers: { get: () => (bytes ? String(bytes.length) : null) },
    json: async () => json,
    body: bytes ? {
      getReader() {
        let sent = false;
        return { read: async () => (sent ? { done: true } : ((sent = true), { done: false, value: bytes })) };
      }
    } : null
  };
}

function manifestFor(version, extra = {}) {
  return {
    version, severity: 'normal', minSupportedVersion: '0.5.0', notes: '## Notes\n- one fix',
    platforms: { linux: [{ format: 'deb', url: 'https://host/lazy_0.7.0_amd64.deb', sha256: '', size: 6 }] },
    ...extra
  };
}

const installer = Buffer.from('deb-payload');
const sha = crypto.createHash('sha256').update(installer).digest('hex');

test('checks the manifest, downloads and verifies the installer', async () => {
  const stateDir = dir();
  const states = [];
  const manifest = manifestFor('0.7.0');
  manifest.platforms.linux[0].sha256 = sha;
  manifest.platforms.linux[0].size = installer.length;
  const fetchImpl = async (url) => url.includes('manifest') ? response({ json: manifest }) : response({ bytes: installer });
  const updater = new Updater({ currentVersion: '0.6.2', manifestUrl: 'https://host/updates/manifest.json', stateDir, platform: 'linux', arch: 'x64', fetchImpl, onState: (state) => states.push(state) });
  await updater.load();
  await updater.check();
  assert.equal(updater.state.status, 'ready');
  assert.equal(updater.state.latestVersion, '0.7.0');
  assert.ok(states.some((state) => state.status === 'downloading' && state.progress.received > 0));
  assert.ok(fs.existsSync(updater.downloadedPath));
  assert.equal(fs.readFileSync(updater.downloadedPath).length, installer.length);
  // The manifest is cached on disk so a postpone survives a restart.
  assert.ok(fs.existsSync(path.join(stateDir, 'update-state.json')));
});

test('a bad checksum discards the download', async () => {
  const updater = new Updater({
    currentVersion: '0.6.2', manifestUrl: 'https://host/manifest.json', stateDir: dir(), platform: 'linux', arch: 'x64',
    fetchImpl: async (url) => url.includes('manifest')
      ? response({ json: manifestFor('0.7.0', { platforms: { linux: [{ format: 'deb', url: 'https://host/x.deb', sha256: 'deadbeef' }] } }) })
      : response({ bytes: installer })
  });
  await updater.check();
  assert.equal(updater.state.status, 'error');
  assert.match(updater.state.error, /integrity/);
});

test('critical updates install automatically after the download', async () => {
  const installed = [];
  const manifest = manifestFor('0.7.0', { severity: 'critical' });
  manifest.platforms.linux[0].sha256 = sha;
  const updater = new Updater({
    currentVersion: '0.6.2', manifestUrl: 'https://host/manifest.json', stateDir: dir(), platform: 'linux', arch: 'x64',
    fetchImpl: async (url) => url.includes('manifest') ? response({ json: manifest }) : response({ bytes: installer }),
    install: async (file) => { installed.push(file); return { ok: true } }
  });
  await updater.check();
  assert.equal(updater.state.forced, true);
  assert.equal(installed.length, 1);
  assert.equal(installed[0].format, 'deb');
});

test('a dismissed normal update is postponed, a forced one cannot be', async () => {
  const manifest = manifestFor('0.7.0');
  const updater = new Updater({
    currentVersion: '0.6.2', manifestUrl: 'https://host/manifest.json', stateDir: dir(), platform: 'linux', arch: 'x64',
    fetchImpl: async () => response({ json: manifest })
  });
  await updater.check();
  assert.equal(updater.dismiss(), true);
  const forcedUpdater = new Updater({
    currentVersion: '0.6.2', manifestUrl: 'https://host/manifest.json', stateDir: dir(), platform: 'linux', arch: 'x64',
    fetchImpl: async () => response({ json: manifestFor('0.7.0', { severity: 'critical' }) })
  });
  await forcedUpdater.check();
  assert.equal(forcedUpdater.dismiss(), false);
});

test('no update when the version matches or the server fails', async () => {
  const current = new Updater({
    currentVersion: '0.7.0', manifestUrl: 'https://host/manifest.json', stateDir: dir(), platform: 'linux', arch: 'x64',
    fetchImpl: async () => response({ json: manifestFor('0.7.0') })
  });
  await current.check();
  assert.equal(current.state.status, 'up-to-date');
  const offline = new Updater({
    currentVersion: '0.6.2', manifestUrl: 'https://host/manifest.json', stateDir: dir(), platform: 'linux', arch: 'x64',
    fetchImpl: async () => { throw new Error('offline'); }
  });
  await offline.check();
  assert.equal(offline.state.status, 'error');
});
