// Update policy shared by the main process and the updater UI. The manifest
// is hosted next to the application files on the update host:
//
// {
//   "version": "0.7.0",
//   "severity": "normal" | "critical",
//   "minSupportedVersion": "0.6.0",       // older installs are forced to update
//   "publishedAt": "2026-12-09T10:00:00Z",
//   "notes": "markdown shown in the update popup",
//   "platforms": {
//     "linux":   [{ "format": "deb", "arch": "amd64", "url": "...", "sha256": "...", "size": 0 },
//                 { "format": "appimage" }, { "format": "tar.gz" }, { "format": "rpm" }],
//     "windows": [{ "format": "exe", "variant": "win11" }, { "variant": "win10" }, { "variant": "win7" }],
//     "macos":   [{ "format": "dmg", "arch": "arm64" }, { "format": "dmg", "arch": "x64" }]
//   }
// }

const DAY_MS = 24 * 60 * 60 * 1000;
// A dismissed normal update comes back after a day, and is forced after a week.
export const POSTPONE_MS = DAY_MS;
export const FORCE_AFTER_MS = 7 * DAY_MS;

export function parseVersion(value) {
  const match = /^v?(\d+)\.(\d+)\.(\d+)(?:[-+](.+))?$/.exec(String(value || '').trim());
  if (!match) return null;
  return {
    major: Number(match[1]), minor: Number(match[2]), patch: Number(match[3]),
    suffix: match[4] || ''
  };
}

/** -1 when a < b, 0 when equal, 1 when a > b (a prerelease sorts before its release). */
export function compareVersions(a, b) {
  const left = parseVersion(a);
  const right = parseVersion(b);
  if (!left || !right) return 0;
  for (const key of ['major', 'minor', 'patch']) {
    if (left[key] !== right[key]) return left[key] > right[key] ? 1 : -1;
  }
  if (left.suffix === right.suffix) return 0;
  if (!left.suffix) return 1;
  if (!right.suffix) return -1;
  return left.suffix.localeCompare(right.suffix, undefined, { numeric: true }) > 0 ? 1 : -1;
}

const LINUX_FORMATS = ['deb', 'appimage', 'rpm', 'tar.gz'];
const WINDOWS_VARIANTS = ['win11', 'win10', 'win7'];

// Node calls the machine x64/arm64 while packages say amd64/arm64.
function normalizeArch(value) {
  const arch = String(value || '').toLowerCase();
  if (arch === 'x64' || arch === 'x86_64') return 'amd64';
  if (arch === 'aarch64') return 'arm64';
  if (arch === 'ia32' || arch === 'x86') return '386';
  return arch;
}

/**
 * The installer for this machine, or null: Linux prefers the .deb, then an
 * AppImage, then rpm/tarball; Windows picks the matching Windows variant;
 * macOS picks by architecture.
 */
export function selectUpdateFile(manifest, { platform = process.platform, arch = process.arch } = {}) {
  const key = platform === 'win32' ? 'windows' : platform === 'darwin' ? 'macos' : 'linux';
  const files = Array.isArray(manifest?.platforms?.[key]) ? manifest.platforms[key] : [];
  const usable = files.filter((file) => file && (file.url || (Array.isArray(file.parts) && file.parts.length)));
  if (!usable.length) return null;
  const wanted = normalizeArch(arch);
  const byArch = usable.filter((file) => !file.arch || normalizeArch(file.arch) === wanted);
  const pool = byArch.length ? byArch : usable;
  if (key === 'linux') {
    for (const format of LINUX_FORMATS) {
      const match = pool.find((file) => file.format === format);
      if (match) return match;
    }
    return pool[0];
  }
  if (key === 'windows') {
    for (const variant of WINDOWS_VARIANTS) {
      const match = pool.find((file) => (file.variant || 'win11') === variant);
      if (match) return match;
    }
    return pool[0];
  }
  return pool[0];
}

/**
 * What to do with a manifest for this install.
 * - available: a newer version exists.
 * - forced: critical severity, an unsupported old version, or a normal update
 *   still ignored a week after it was first seen.
 * - reason: 'critical' | 'unsupported' | 'ignored-too-long' | 'update' | null
 */
export function updatePolicy({ manifest, currentVersion, firstSeenAt = null, postponedUntil = null, now = Date.now() }) {
  const latest = parseVersion(manifest?.version);
  const current = parseVersion(currentVersion);
  const none = { available: false, forced: false, severity: 'normal', reason: null };
  if (!latest || !current) return none;
  if (compareVersions(manifest.version, currentVersion) <= 0) return none;
  const severity = manifest.severity === 'critical' ? 'critical' : 'normal';
  const unsupported = manifest.minSupportedVersion && compareVersions(currentVersion, manifest.minSupportedVersion) < 0;
  const ignored = firstSeenAt !== null && now - firstSeenAt >= FORCE_AFTER_MS;
  const forced = severity === 'critical' || Boolean(unsupported) || ignored;
  const reason = severity === 'critical' ? 'critical' : unsupported ? 'unsupported' : ignored ? 'ignored-too-long' : 'update';
  return { available: true, forced, severity, reason, postponed: !forced && postponedUntil !== null && now < postponedUntil };
}
