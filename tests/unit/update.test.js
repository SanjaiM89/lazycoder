import test from 'node:test';
import assert from 'node:assert/strict';
import { compareVersions, parseVersion, selectUpdateFile, updatePolicy, FORCE_AFTER_MS } from '../../src/shared/update.js';

const manifest = {
  version: '0.7.0',
  severity: 'normal',
  minSupportedVersion: '0.6.0',
  notes: 'Fixes',
  platforms: {
    linux: [
      { format: 'tar.gz', url: 'https://host/lazy.tar.gz' },
      { format: 'deb', arch: 'amd64', url: 'https://host/lazy.deb', sha256: 'abc' },
      { format: 'appimage', url: 'https://host/lazy.AppImage' }
    ],
    windows: [
      { format: 'exe', variant: 'win10', url: 'https://host/lazy-win10.exe' },
      { format: 'exe', variant: 'win11', url: 'https://host/lazy-win11.exe' },
      { format: 'exe', variant: 'win7', url: 'https://host/lazy-win7.exe' }
    ],
    macos: [{ format: 'dmg', arch: 'arm64', url: 'https://host/arm.dmg' }, { format: 'dmg', arch: 'x64', url: 'https://host/x64.dmg' }]
  }
};

test('versions compare numerically and prereleases sort before releases', () => {
  assert.equal(compareVersions('0.6.2', '0.6.2'), 0);
  assert.equal(compareVersions('0.6.10', '0.6.9'), 1);
  assert.equal(compareVersions('0.6.2', '0.7.0'), -1);
  assert.equal(compareVersions('1.0.0', '0.99.99'), 1);
  assert.equal(compareVersions('1.0.0-beta.2', '1.0.0-beta.10'), -1);
  assert.equal(compareVersions('1.0.0', '1.0.0-rc.1'), 1);
  assert.deepEqual(parseVersion('v2.3.4'), { major: 2, minor: 3, patch: 4, suffix: '' });
  assert.deepEqual(parseVersion('2.3.4'), { major: 2, minor: 3, patch: 4, suffix: '' });
});

test('selects the installer for this platform and architecture', () => {
  assert.equal(selectUpdateFile(manifest, { platform: 'linux', arch: 'x64' }).format, 'deb');
  assert.equal(selectUpdateFile(manifest, { platform: 'win32', arch: 'x64' }).variant, 'win11');
  assert.equal(selectUpdateFile(manifest, { platform: 'darwin', arch: 'arm64' }).url, 'https://host/arm.dmg');
  assert.equal(selectUpdateFile({ version: '1.0.0', platforms: {} }, { platform: 'linux' }), null);
  // Falls back to another architecture when none matches.
  assert.equal(selectUpdateFile(manifest, { platform: 'darwin', arch: 'ia32' }).url, 'https://host/arm.dmg');
});

test('policy decides availability, forcing and postponement', () => {
  const now = Date.now();
  assert.equal(updatePolicy({ manifest, currentVersion: '0.7.0', now }).available, false);
  assert.equal(updatePolicy({ manifest, currentVersion: '0.8.0', now }).available, false);
  const normal = updatePolicy({ manifest, currentVersion: '0.6.2', now });
  assert.equal(normal.available, true);
  assert.equal(normal.forced, false);
  assert.equal(normal.reason, 'update');
  // Postponed normal updates stay hidden until the postpone expires.
  assert.equal(updatePolicy({ manifest, currentVersion: '0.6.2', postponedUntil: now + 1000, now }).postponed, true);
  assert.equal(updatePolicy({ manifest, currentVersion: '0.6.2', postponedUntil: now - 1000, now }).postponed, false);
  // Critical severity always forces.
  const critical = updatePolicy({ manifest: { ...manifest, severity: 'critical' }, currentVersion: '0.6.2', now });
  assert.equal(critical.forced, true);
  assert.equal(critical.reason, 'critical');
  // An install below the supported floor is forced.
  const unsupported = updatePolicy({ manifest: { ...manifest, minSupportedVersion: '0.6.5' }, currentVersion: '0.6.2', now });
  assert.equal(unsupported.forced, true);
  assert.equal(unsupported.reason, 'unsupported');
  // Ignoring a normal update for a week forces it.
  const ignored = updatePolicy({ manifest, currentVersion: '0.6.2', firstSeenAt: now - FORCE_AFTER_MS, now });
  assert.equal(ignored.forced, true);
  assert.equal(ignored.reason, 'ignored-too-long');
  // A broken manifest never forces anything.
  assert.equal(updatePolicy({ manifest: { version: 'not-a-version' }, currentVersion: '0.6.2', now }).available, false);
});
