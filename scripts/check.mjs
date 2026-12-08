import fs from 'node:fs';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

const root = process.cwd();
const files = [];
for (const dir of ['src', 'tests', 'scripts']) {
  for (const entry of fs.readdirSync(path.join(root, dir), { recursive: true, withFileTypes: true })) {
    if (entry.isFile() && /\.(js|cjs|mjs)$/.test(entry.name)) files.push(path.join(entry.parentPath || entry.path, entry.name));
  }
}

let failed = false;
for (const file of files) {
  const result = spawnSync(process.execPath, ['--check', file], { encoding: 'utf8' });
  if (result.status !== 0) {
    failed = true;
    console.error('SYNTAX ' + file + '\n' + result.stderr.trim());
  }
}
console.log('syntax: ' + (failed ? 'FAILED' : files.length + ' files ok'));

const html = fs.readFileSync(path.join(root, 'src/renderer/index.html'), 'utf8');
const ids = new Set([...html.matchAll(/id="([^"]+)"/g)].map((m) => m[1]));
const missing = new Set();
const rendererFiles = files.filter((f) => f.includes(path.join('src', 'renderer')));
const simpleId = (selector) => /^#?[A-Za-z][\w-]*$/.test(selector);
for (const file of rendererFiles) {
  const text = fs.readFileSync(file, 'utf8');
  for (const match of text.matchAll(/\$\('([^']+)'\)/g)) {
    const selector = match[1];
    if (!simpleId(selector)) continue;
    const id = selector.replace(/^#/, '');
    if (!ids.has(id)) missing.add(path.basename(file) + ' -> #' + id);
  }
  for (const match of text.matchAll(/getElementById\('([^']+)'\)/g)) {
    const id = match[1].replace(/^#/, '');
    if (!ids.has(id)) missing.add(path.basename(file) + ' -> #' + id);
  }
}
console.log('dom ids: ' + (missing.size ? 'MISSING ' + [...missing].join(', ') : 'all references resolve'));

for (const match of html.matchAll(/(?:src|href)="([^"]+)"/g)) {
  const ref = match[1];
  if (ref.startsWith('http')) continue;
  const target = path.resolve(root, 'src/renderer', ref);
  if (!fs.existsSync(target)) {
    failed = true;
    console.error('MISSING asset: ' + ref);
  }
}
console.log('assets: ' + (failed ? 'FAILED' : 'ok'));

const pkg = JSON.parse(fs.readFileSync(path.join(root, 'package.json'), 'utf8'));
for (const script of Object.values(pkg.scripts)) {
  for (const match of script.matchAll(/node ([^\s]+\.mjs)/g)) {
    if (!fs.existsSync(path.join(root, match[1]))) {
      failed = true;
      console.error('MISSING script target: ' + match[1]);
    }
  }
}
if (failed) process.exit(1);
console.log('static checks passed');
