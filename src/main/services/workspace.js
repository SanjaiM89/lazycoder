import fs from 'node:fs';
import fsp from 'node:fs/promises';
import path from 'node:path';
import { execFile } from 'node:child_process';
import { promisify } from 'node:util';

const execFileAsync = promisify(execFile);

const SKIP_DIRS = new Set(['.git', 'node_modules', '.cache', 'dist', 'build', 'out', 'target', '.venv', 'venv', '__pycache__', '.next', '.nuxt', 'coverage']);
const MAX_ENTRIES = 800;
const MAX_FILE_BYTES = 2 * 1024 * 1024;
const MAX_SEARCH_RESULTS = 300;
const MAX_SEARCH_FILES = 2500;
// A turn snapshot keeps small text files in memory so engine-side writes (the
// CLI owns its own file tools) can still be diffed afterwards.
const MAX_SNAPSHOT_FILES = 4000;
const MAX_SNAPSHOT_BYTES = 32 * 1024 * 1024;
const MAX_DETECTED_CHANGES = 40;

const LANGUAGES = {
  '.js': 'javascript', '.mjs': 'javascript', '.cjs': 'javascript', '.jsx': 'jsx',
  '.ts': 'typescript', '.tsx': 'tsx', '.json': 'json', '.css': 'css', '.scss': 'scss',
  '.html': 'html', '.htm': 'html', '.md': 'markdown', '.py': 'python', '.go': 'go',
  '.rs': 'rust', '.java': 'java', '.kt': 'kotlin', '.c': 'c', '.h': 'c', '.cpp': 'cpp',
  '.cc': 'cpp', '.hpp': 'cpp', '.cs': 'csharp', '.rb': 'ruby', '.php': 'php', '.sh': 'shell',
  '.bash': 'shell', '.yml': 'yaml', '.yaml': 'yaml', '.toml': 'toml', '.sql': 'sql',
  '.xml': 'xml', '.svg': 'xml', '.txt': 'text', '.log': 'text', '.dockerfile': 'dockerfile',
  '.vue': 'vue', '.svelte': 'svelte', '.dart': 'dart', '.swift': 'swift', '.ex': 'elixir',
  '.exs': 'elixir', '.lua': 'lua', '.r': 'r', '.ini': 'ini', '.conf': 'config'
};

export function languageOf(file) {
  const base = path.basename(file).toLowerCase();
  if (base === 'dockerfile') return 'dockerfile';
  if (base === 'makefile') return 'makefile';
  if (base === 'cmakelists.txt') return 'cmake';
  return LANGUAGES[path.extname(base)] || 'text';
}

function isProbablyBinary(buffer) {
  const sample = buffer.subarray(0, Math.min(buffer.length, 8000));
  return sample.includes(0);
}

// Walk every file the explorer would show, skipping the same heavy directories.
async function* walkWorkspaceFiles(root) {
  const queue = [root];
  while (queue.length) {
    const dir = queue.shift();
    let dirents;
    try { dirents = await fsp.readdir(dir, { withFileTypes: true }); } catch { continue; }
    for (const dirent of dirents) {
      if (dirent.name === '.git') continue;
      if (dirent.isDirectory() && SKIP_DIRS.has(dirent.name)) continue;
      if (dirent.isSymbolicLink()) continue;
      const abs = path.join(dir, dirent.name);
      let stat;
      try { stat = await fsp.stat(abs); } catch { continue; }
      if (stat.isDirectory()) { queue.push(abs); continue; }
      if (!stat.isFile()) continue;
      yield { abs, rel: path.relative(root, abs).split(path.sep).join('/'), stat };
    }
  }
}

export class WorkspaceService {
  constructor(root = null) {
    this.root = null;
    this.name = null;
    if (root) this.setRoot(root);
  }

  setRoot(root) {
    const resolved = path.resolve(root);
    const real = fs.realpathSync(resolved);
    if (!fs.statSync(real).isDirectory()) throw new Error('Workspace must be a directory');
    this.root = real;
    this.name = path.basename(real);
    return this.info();
  }

  info() {
    return this.root ? { root: this.root, name: this.name } : null;
  }

  clear() { this.root = null; this.name = null; }

  absolutePath(rel) { return this.#resolve(rel); }

  async existingPath(rel) { return this.#safeExisting(rel); }

  #resolve(rel) {
    if (!this.root) throw new Error('No workspace is open');
    if (typeof rel !== 'string') throw new Error('Invalid path');
    const abs = path.resolve(this.root, rel);
    const withSep = this.root.endsWith(path.sep) ? this.root : this.root + path.sep;
    if (abs !== this.root && !abs.startsWith(withSep)) throw new Error('Path escapes the workspace');
    return abs;
  }

  #within(real) {
    const withSep = this.root.endsWith(path.sep) ? this.root : this.root + path.sep;
    return real === this.root || real.startsWith(withSep);
  }

  async #safeExisting(rel) {
    const abs = this.#resolve(rel);
    const real = await fsp.realpath(abs);
    if (!this.#within(real)) throw new Error('Path escapes the workspace');
    return real;
  }

  async #safeParent(rel) {
    const abs = this.#resolve(rel);
    if (abs === this.root) throw new Error('Invalid relative path');
    let existing = path.dirname(abs);
    while (existing !== this.root) {
      try { await fsp.access(existing); break; }
      catch { existing = path.dirname(existing); }
    }
    const parent = await fsp.realpath(existing);
    if (!this.#within(parent)) throw new Error('Path escapes the workspace');
    const stat = await fsp.lstat(abs).catch(() => null);
    if (stat && stat.isSymbolicLink()) throw new Error('Refusing to write through a symlink');
    return abs;
  }

  async list(rel = '') {
    if (!this.root) throw new Error('No workspace is open');
    const real = await this.#safeExisting(rel || '.');
    const stat = await fsp.stat(real);
    if (!stat.isDirectory()) throw new Error('Not a directory');
    const dirents = await fsp.readdir(real, { withFileTypes: true });
    const entries = [];
    for (const dirent of dirents) {
      if (dirent.name === '.git') continue;
      if (dirent.isDirectory() && SKIP_DIRS.has(dirent.name)) continue;
      if (entries.length >= MAX_ENTRIES) break;
      const child = path.join(real, dirent.name);
      if (dirent.isSymbolicLink()) {
        try { if (!this.#within(await fsp.realpath(child))) continue; } catch { continue; }
      }
      let childStat;
      try { childStat = await fsp.stat(child); } catch { continue; }
      const isDir = dirent.isDirectory() || childStat.isDirectory();
      if (isDir && SKIP_DIRS.has(dirent.name)) continue;
      entries.push({
        name: dirent.name,
        path: path.relative(this.root, child).split(path.sep).join('/'),
        type: isDir ? 'directory' : 'file',
        size: childStat.size,
        mtime: childStat.mtimeMs,
        extension: path.extname(dirent.name).slice(1).toLowerCase()
      });
    }
    entries.sort((a, b) => (a.type === b.type ? a.name.localeCompare(b.name) : a.type === 'directory' ? -1 : 1));
    return entries;
  }

  async read(rel) {
    const real = await this.#safeExisting(rel);
    const stat = await fsp.stat(real);
    if (!stat.isFile()) throw new Error('Not a file');
    if (stat.size > MAX_FILE_BYTES) throw new Error('File is too large to preview (limit 2 MB)');
    const buffer = await fsp.readFile(real);
    if (isProbablyBinary(buffer)) throw new Error('Binary files cannot be previewed');
    const content = buffer.toString('utf8');
    return {
      path: rel, name: path.basename(real), content, language: languageOf(real),
      size: stat.size, lines: content.split('\n').length, mtime: stat.mtimeMs
    };
  }

  async write(rel, content) {
    const abs = await this.#safeParent(rel);
    const text = String(content ?? '');
    if (Buffer.byteLength(text, 'utf8') > MAX_FILE_BYTES) throw new Error('File is too large to save (limit 2 MB)');
    await fsp.mkdir(path.dirname(abs), { recursive: true });
    await fsp.writeFile(abs, text, 'utf8');
    const stat = await fsp.stat(abs);
    return { path: rel, size: stat.size, mtime: stat.mtimeMs };
  }

  async create(rel, content = '') {
    const abs = await this.#safeParent(rel);
    await fsp.mkdir(path.dirname(abs), { recursive: true });
    const handle = await fsp.open(abs, 'wx');
    try { await handle.writeFile(String(content), 'utf8'); }
    finally { await handle.close(); }
    return { path: rel, size: Buffer.byteLength(String(content)), created: true };
  }

  async mkdir(rel) {
    const abs = await this.#safeParent(rel);
    await fsp.mkdir(abs, { recursive: false });
    return { path: rel, type: 'directory' };
  }

  async rename(from, to) {
    const source = await this.#safeExisting(from);
    const target = await this.#safeParent(to);
    const exists = await fsp.stat(target).catch(() => null);
    if (exists) throw new Error('A file with that name already exists');
    await fsp.rename(source, target);
    return { from, to };
  }

  async remove(rel) {
    const real = await this.#safeExisting(rel);
    if (real === this.root) throw new Error('Cannot delete the workspace root');
    await fsp.rm(real, { recursive: true, force: false });
    return { path: rel, deleted: true };
  }

  async search(query) {
    if (!this.root) throw new Error('No workspace is open');
    const needle = String(query || '').trim();
    if (!needle) return [];
    const lower = needle.toLowerCase();
    const results = [];
    const queue = [[this.root, '', 0]];
    let visited = 0;
    while (queue.length && results.length < MAX_SEARCH_RESULTS && visited < MAX_SEARCH_FILES) {
      const [abs, rel, depth] = queue.shift();
      if (depth > 12) continue;
      let dirents;
      try { dirents = await fsp.readdir(abs, { withFileTypes: true }); } catch { continue; }
      dirents.sort((a, b) => Number(b.isDirectory()) - Number(a.isDirectory()) || a.name.localeCompare(b.name));
      for (const dirent of dirents) {
        if (dirent.name === '.git') continue;
        if (dirent.isDirectory() && SKIP_DIRS.has(dirent.name)) continue;
        const childRel = rel ? rel + '/' + dirent.name : dirent.name;
        if (dirent.isDirectory()) { queue.push([path.join(abs, dirent.name), childRel, depth + 1]); continue; }
        visited += 1;
        if (visited > MAX_SEARCH_FILES) break;
        if (dirent.name.toLowerCase().includes(lower)) {
          results.push({ name: dirent.name, path: childRel, type: 'file', match: 'name' });
          if (results.length >= MAX_SEARCH_RESULTS) break;
          continue;
        }
        const ext = path.extname(dirent.name).toLowerCase();
        if (!LANGUAGES[ext] && ext !== '.env') continue;
        try {
          const stat = await fsp.stat(path.join(abs, dirent.name));
          if (stat.size > 400000) continue;
          const buffer = await fsp.readFile(path.join(abs, dirent.name));
          if (isProbablyBinary(buffer)) continue;
          const content = buffer.toString('utf8');
          const idx = content.toLowerCase().indexOf(lower);
          if (idx !== -1) {
            const before = content.slice(0, idx);
            const line = before.split('\n').length;
            const lineStart = before.lastIndexOf('\n') + 1;
            const lineEnd = content.indexOf('\n', idx);
            results.push({
              name: dirent.name, path: childRel, type: 'file', match: 'content', line,
              preview: content.slice(lineStart, lineEnd === -1 ? content.length : lineEnd).trim().slice(0, 220)
            });
          }
        } catch { /* unreadable file */ }
      }
    }
    return results;
  }

  /**
   * Capture the workspace before a turn: metadata for every file plus the text
   * of files that fit the memory budget. Engines that run their own file tools
   * write behind the app's back; diffing against this snapshot afterwards lets
   * the changes card and diff pane stay accurate.
   */
  async snapshot() {
    if (!this.root) return null;
    const files = new Map();
    let budget = MAX_SNAPSHOT_BYTES;
    for await (const file of walkWorkspaceFiles(this.root)) {
      if (files.size >= MAX_SNAPSHOT_FILES) break;
      const entry = { mtime: file.stat.mtimeMs, size: file.stat.size, content: null };
      if (file.stat.size <= MAX_FILE_BYTES && file.stat.size <= budget) {
        try {
          const buffer = await fsp.readFile(file.abs);
          if (!isProbablyBinary(buffer)) {
            entry.content = buffer.toString('utf8');
            budget -= buffer.length;
          }
        } catch { /* unreadable file */ }
      }
      files.set(file.rel, entry);
    }
    return { root: this.root, files };
  }

  /** Changes (content diffs) between a snapshot and the workspace now. */
  async diffSince(snapshot) {
    if (!snapshot || snapshot.root !== this.root) return [];
    const changes = [];
    const seen = new Set();
    for await (const file of walkWorkspaceFiles(this.root)) {
      seen.add(file.rel);
      const before = snapshot.files.get(file.rel);
      if (before && before.mtime === file.stat.mtimeMs && before.size === file.stat.size) continue;
      let buffer;
      try { buffer = await fsp.readFile(file.abs); } catch { continue; }
      if (buffer.length > MAX_FILE_BYTES || isProbablyBinary(buffer)) continue;
      const after = buffer.toString('utf8');
      const prior = before?.content ?? '';
      if (prior === after) continue;
      changes.push({ path: file.rel, before: prior, after, created: !before });
      if (changes.length >= MAX_DETECTED_CHANGES) return changes;
    }
    for (const [rel, entry] of snapshot.files) {
      if (seen.has(rel) || entry.content === null) continue;
      changes.push({ path: rel, before: entry.content, after: '', created: false, deleted: true });
      if (changes.length >= MAX_DETECTED_CHANGES) break;
    }
    return changes;
  }

  async git() {
    if (!this.root) return null;
    try {
      const { stdout } = await execFileAsync('git', ['status', '--porcelain=v1', '-b'], {
        cwd: this.root, encoding: 'utf8', timeout: 5000, maxBuffer: 512 * 1024
      });
      const lines = stdout.split('\n').filter(Boolean);
      const header = lines.find((line) => line.startsWith('## ')) || '';
      const branch = header.replace(/^##\s*/, '').split('...')[0].trim();
      const files = lines.filter((line) => !line.startsWith('## ')).map((line) => ({
        status: line.slice(0, 2).trim(), path: line.slice(3)
      }));
      return { available: true, branch, ahead: /ahead (\d+)/.exec(header)?.[1] || '0', files };
    } catch (error) {
      const message = String(error.stderr || error.message || error).trim();
      return { available: false, error: message };
    }
  }

  async initGit() {
    if (!this.root) throw new Error('No workspace is open');
    await execFileAsync('git', ['init'], { cwd: this.root, timeout: 8000 });
    return this.git();
  }
}
