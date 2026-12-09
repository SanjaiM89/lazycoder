// Application updater. The update host (next to the app files) serves a
// manifest plus installers per platform; this service checks it, downloads the
// installer for this machine, verifies it and hands it to the installer.
import fs from 'node:fs';
import fsp from 'node:fs/promises';
import path from 'node:path';
import crypto from 'node:crypto';
import { updatePolicy, selectUpdateFile, POSTPONE_MS } from '../../shared/update.js';

const CHECK_INTERVAL_MS = 6 * 60 * 60 * 1000;

function extensionFor(file) {
  const fromUrl = path.extname(String(file?.url || '').split('?')[0]);
  if (fromUrl) return fromUrl;
  const format = String(file?.format || '');
  return format === 'tar.gz' ? '.tar.gz' : format ? '.' + format : '.bin';
}

export class Updater {
  /**
   * @param {object} options
   * @param {string} options.currentVersion  running app version
   * @param {string} options.manifestUrl      where the update manifest lives
   * @param {string} options.stateDir        user data dir for downloads and state
   * @param {(state: object) => void} options.onState
   * @param {(file: {path: string, format: string}) => void} [options.install]
   */
  constructor({ currentVersion, manifestUrl, stateDir, platform = process.platform, arch = process.arch,
    fetchImpl = fetch, onState = () => {}, install = null, log = () => {} }) {
    this.currentVersion = currentVersion;
    this.manifestUrl = manifestUrl;
    this.stateDir = stateDir;
    this.platform = platform;
    this.arch = arch;
    this.fetchImpl = fetchImpl;
    this.onState = onState;
    this.installHandler = install;
    this.log = log;
    this.meta = { versions: {}, postponedUntil: null, lastCheck: null };
    this.manifest = null;
    this.file = null;
    this.policy = null;
    this.downloadedPath = null;
    this.tokenUrl = null;
    this.state = { status: 'idle', currentVersion, latestVersion: null, severity: 'normal', forced: false, reason: null, notes: '', file: null, progress: null, error: null };
    this.timer = null;
    this.activeDownload = null;
  }

  metaFile() { return path.join(this.stateDir, 'update-state.json'); }
  downloadDir() { return path.join(this.stateDir, 'updates'); }

  async load() {
    try {
      const raw = JSON.parse(await fsp.readFile(this.metaFile(), 'utf8'));
      if (raw && typeof raw === 'object') this.meta = { ...this.meta, ...raw, versions: raw.versions || {} };
    } catch { /* first run */ }
  }

  async saveMeta() {
    await fsp.mkdir(this.stateDir, { recursive: true });
    await fsp.writeFile(this.metaFile(), JSON.stringify(this.meta, null, 2));
  }

  emit(patch = {}) {
    this.state = { ...this.state, ...patch };
    try { this.onState(this.state); } catch { /* renderer closed */ }
  }

  // The renderer asks for the first check once it is ready to show the result,
  // so an update found at launch can never be announced to a missing window.
  start() {
    void this.load();
    this.timer = setInterval(() => void this.check(), CHECK_INTERVAL_MS);
    this.timer.unref?.();
    return this;
  }

  stop() { if (this.timer) { clearInterval(this.timer); this.timer = null; } }

  /** Fetch the manifest and apply the update policy for this install. */
  async check() {
    if (!this.manifestUrl) return this.state;
    try {
      const response = await this.fetchImpl(this.manifestUrl + (this.manifestUrl.includes('?') ? '&' : '?') + 't=' + Date.now(), { cache: 'no-store' });
      if (!response.ok) throw new Error('Update server returned ' + response.status);
      const manifest = await response.json();
      this.manifest = manifest;
      this.tokenUrl = typeof manifest.tokenUrl === 'string' ? manifest.tokenUrl : null;
      const now = Date.now();
      const firstSeenAt = this.meta.versions[manifest.version] ?? now;
      if (this.meta.versions[manifest.version] === undefined) { this.meta.versions[manifest.version] = firstSeenAt; await this.saveMeta(); }
      const policy = updatePolicy({ manifest, currentVersion: this.currentVersion, firstSeenAt, postponedUntil: this.meta.postponedUntil, now });
      this.policy = policy;
      this.file = policy.available ? selectUpdateFile(manifest, { platform: this.platform, arch: this.arch }) : null;
      this.meta.lastCheck = now;
      await this.saveMeta();
      if (!policy.available) {
        this.emit({ status: 'up-to-date', latestVersion: manifest.version, notes: '', file: null, progress: null, error: null });
        return this.state;
      }
      this.emit({
        status: 'available',
        latestVersion: manifest.version,
        severity: policy.severity,
        forced: policy.forced,
        reason: policy.reason,
        postponed: policy.postponed,
        notes: String(manifest.notes || ''),
        file: this.file ? { format: this.file.format, variant: this.file.variant || null, size: Number(this.file.size) || null } : null,
        progress: null,
        error: this.file ? null : 'No installer is published for this platform yet.'
      });
      // Critical and forced updates run on their own; normal ones wait for
      // the user unless they are already postponed.
      if (policy.forced || !policy.postponed) await this.download();
    } catch (error) {
      this.log('update check failed: ' + (error?.message || error));
      this.emit({ status: 'error', error: String(error?.message || error) });
    }
    return this.state;
  }

  dismiss() {
    if (this.policy?.forced) return false;
    this.meta.postponedUntil = Date.now() + POSTPONE_MS;
    void this.saveMeta();
    this.emit({ status: 'idle', postponed: true });
    return true;
  }

  /** Download the installer for this machine, verifying its SHA-256. */
  async download() {
    const urls = Array.isArray(this.file?.parts) && this.file.parts.length ? this.file.parts : this.file?.url ? [this.file.url] : [];
    if (!urls.length) return this.state;
    if (this.activeDownload) return this.activeDownload;
    this.activeDownload = (async () => {
      try {
        // The download host may require a short-lived token bound to this
        // machine's IP; the manifest says where to get it.
        let token = null;
        if (this.tokenUrl) {
          try {
            const tokenResponse = await this.fetchImpl(this.tokenUrl, { method: 'POST' });
            if (tokenResponse.ok) token = (await tokenResponse.json())?.token || null;
          } catch { /* only the host can say whether it is required */ }
        }
        const withToken = (url) => token ? url + (url.includes('?') ? '&' : '?') + 'token=' + encodeURIComponent(token) : url;
        const total = Number(this.file.size) || 0;
        await fsp.mkdir(this.downloadDir(), { recursive: true });
        const firstPart = path.basename(String(urls[0]).split('?')[0]).replace(/\.part\d+$/, '');
        const base = String(this.file.fileName || '') || firstPart || ('lazycoder-update' + extensionFor(this.file));
        const target = path.join(this.downloadDir(), base);
        const partial = target + '.part';
        const handle = await fsp.open(partial, 'w');
        const hash = crypto.createHash('sha256');
        let received = 0;
        try {
          for (const url of urls) {
            const response = await this.fetchImpl(withToken(url), { cache: 'no-store' });
            if (!response.ok || !response.body) throw new Error('Download failed (' + response.status + ')');
            const reader = response.body.getReader();
            for (;;) {
              const { done, value } = await reader.read();
              if (done) break;
              hash.update(value);
              await handle.write(value);
              received += value.byteLength;
              this.emit({ status: 'downloading', progress: { received, total, percent: total ? Math.min(100, Math.round((received / total) * 100)) : null } });
            }
          }
        } finally { await handle.close(); }
        const digest = hash.digest('hex');
        if (this.file.sha256 && digest !== String(this.file.sha256).toLowerCase()) {
          await fsp.rm(partial, { force: true });
          throw new Error('The installer failed its integrity check.');
        }
        await fsp.rename(partial, target);
        this.downloadedPath = target;
        this.emit({ status: 'ready', progress: { received, total: total || received, percent: 100 }, file: { ...this.state.file, path: target } });
        // Forced updates install without waiting for a click.
        if (this.policy?.forced) await this.install();
      } catch (error) {
        this.log('update download failed: ' + (error?.message || error));
        this.emit({ status: 'error', error: String(error?.message || error) });
      } finally { this.activeDownload = null; }
    })();
    return this.activeDownload;
  }

  async install() {
    if (!this.downloadedPath) return { ok: false, error: 'Nothing has been downloaded yet.' };
    if (!this.installHandler) return { ok: false, error: 'This build cannot install updates.' };
    this.emit({ status: 'installing' });
    try {
      const result = await this.installHandler({ path: this.downloadedPath, format: this.file?.format || null });
      if (result?.ok === false) this.emit({ status: 'ready', error: result.error || 'The installer could not run.' });
      return result || { ok: true };
    } catch (error) {
      this.emit({ status: 'ready', error: String(error?.message || error) });
      return { ok: false, error: String(error?.message || error) };
    }
  }
}
