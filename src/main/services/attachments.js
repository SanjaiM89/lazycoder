// On-disk storage for composer attachments, mirroring T3 Code's attachments
// directory: pasted images and text files are written under the app data dir so
// engines (and the user) get a real file path, and old turns are pruned.
import fs from 'node:fs';
import fsp from 'node:fs/promises';
import path from 'node:path';

const MAX_AGE_MS = 7 * 24 * 60 * 60 * 1000;

function extensionFor(attachment) {
  const fromName = path.extname(String(attachment?.name || ''));
  if (fromName) return fromName.slice(0, 12);
  const subtype = String(attachment?.type || '').split('/')[1] || '';
  if (subtype) return '.' + subtype.replace(/[^a-z0-9]/gi, '').slice(0, 6);
  return '.txt';
}

export class AttachmentStore {
  constructor(root) {
    this.root = root;
  }

  dirFor(sessionId) {
    const safe = String(sessionId || 'session').replace(/[^a-zA-Z0-9_-]/g, '_').slice(0, 80);
    return path.join(this.root, safe);
  }

  /**
   * Write one attachment (image data URL or text) to disk and return its
   * absolute path. Returns null when there is nothing to write.
   */
  async save(sessionId, attachment) {
    const dataUrl = typeof attachment?.dataUrl === 'string' ? attachment.dataUrl : '';
    const text = typeof attachment?.text === 'string' ? attachment.text : '';
    if (!dataUrl && !text) return null;
    const dir = this.dirFor(sessionId);
    await fsp.mkdir(dir, { recursive: true });
    const base = path.basename(String(attachment?.name || 'attachment')).replace(/[^a-zA-Z0-9._-]/g, '_').slice(0, 120) || 'attachment';
    const name = path.extname(base) ? base : base + extensionFor(attachment);
    let target = path.join(dir, name);
    for (let sequence = 2; fs.existsSync(target); sequence += 1) {
      target = path.join(dir, path.parse(name).name + '-' + sequence + path.parse(name).ext);
    }
    const comma = dataUrl.indexOf(',');
    if (dataUrl && comma !== -1) await fsp.writeFile(target, Buffer.from(dataUrl.slice(comma + 1), 'base64'));
    else await fsp.writeFile(target, text, 'utf8');
    return target;
  }

  async remove(sessionId) {
    await fsp.rm(this.dirFor(sessionId), { recursive: true, force: true });
  }

  /** Delete directories older than a week; runs once at startup. */
  async prune(now = Date.now()) {
    let entries = [];
    try { entries = await fsp.readdir(this.root); } catch { return 0; }
    let removed = 0;
    for (const name of entries) {
      const dir = path.join(this.root, name);
      try {
        const stat = await fsp.stat(dir);
        if (!stat.isDirectory() || now - stat.mtimeMs <= MAX_AGE_MS) continue;
        await fsp.rm(dir, { recursive: true, force: true });
        removed += 1;
      } catch { /* raced with another cleanup */ }
    }
    return removed;
  }
}
