import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { fileURLToPath } from 'node:url';
import asar from '@electron/asar';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const pkg = JSON.parse(fs.readFileSync(path.join(root, 'package.json'), 'utf8'));
const buildDir = path.join(root, 'build');
const appDir = path.join(buildDir, 'app');
const outDir = path.join(buildDir, 'LazyCoder');
const electronDist = path.join(root, 'node_modules', 'electron', 'dist');

if (!fs.existsSync(path.join(electronDist, 'electron'))) {
  console.error('Electron runtime missing. Run "npm install" first.');
  process.exit(1);
}

console.log('Building LazyCoder v' + pkg.version);
fs.rmSync(buildDir, { recursive: true, force: true });
fs.mkdirSync(appDir, { recursive: true });
fs.mkdirSync(outDir, { recursive: true });

fs.writeFileSync(path.join(appDir, 'package.json'), JSON.stringify({
  name: pkg.name,
  productName: 'LazyCoder',
  version: pkg.version,
  description: pkg.description,
  main: pkg.main,
  type: 'module',
  license: pkg.license,
  author: pkg.author
}, null, 2) + '\n');
fs.cpSync(path.join(root, 'src'), path.join(appDir, 'src'), { recursive: true });
// All shipped artwork lives under assets/ (icon plus the ui/ brand bundle that
// the onboarding and shell reference through relative paths), so mirror the
// whole tree into the asar instead of only the window icon.
fs.cpSync(path.join(root, 'assets'), path.join(appDir, 'assets'), { recursive: true });
// Claude Agent SDK engine (root entry is self-contained; the Claude Code
// executable is resolved from the host at runtime).
const sdkSource = path.join(root, 'node_modules', '@anthropic-ai', 'claude-agent-sdk');
if (fs.existsSync(sdkSource)) {
  const sdkTarget = path.join(appDir, 'node_modules', '@anthropic-ai', 'claude-agent-sdk');
  fs.mkdirSync(path.dirname(sdkTarget), { recursive: true });
  fs.cpSync(sdkSource, sdkTarget, { recursive: true });
} else {
  console.warn('  warning: @anthropic-ai/claude-agent-sdk missing; the Claude engine will be unavailable');
}
const sqlJsSource = path.join(root, 'node_modules', 'sql.js');
if (fs.existsSync(path.join(sqlJsSource, 'dist', 'sql-wasm.wasm'))) {
  const sqlJsTarget = path.join(appDir, 'node_modules', 'sql.js');
  fs.mkdirSync(path.join(sqlJsTarget, 'dist'), { recursive: true });
  fs.copyFileSync(path.join(sqlJsSource, 'package.json'), path.join(sqlJsTarget, 'package.json'));
  for (const file of ['sql-wasm.js', 'sql-wasm.wasm']) {
    fs.copyFileSync(path.join(sqlJsSource, 'dist', file), path.join(sqlJsTarget, 'dist', file));
  }
} else {
  console.warn('  warning: sql.js missing; Antigravity usage will be unavailable');
}
fs.copyFileSync(path.join(root, 'LICENSE'), path.join(appDir, 'LICENSE'));

const asarPath = path.join(buildDir, 'app.asar');
await asar.createPackage(appDir, asarPath);
console.log('  packed app.asar (' + (fs.statSync(asarPath).size / 1024).toFixed(1) + ' KB)');

fs.cpSync(electronDist, outDir, { recursive: true, verbatimSymlinks: true });
const defaultAsar = path.join(outDir, 'resources', 'default_app.asar');
if (fs.existsSync(defaultAsar)) fs.rmSync(defaultAsar);
fs.copyFileSync(asarPath, path.join(outDir, 'resources', 'app.asar'));
fs.copyFileSync(path.join(root, 'assets', 'icon.png'), path.join(outDir, 'lazycoder.png'));
fs.copyFileSync(path.join(root, 'LICENSE'), path.join(outDir, 'LICENSE'));

const electronBin = path.join(outDir, 'electron');
const targetBin = path.join(outDir, 'lazycoder');
if (fs.existsSync(electronBin)) fs.renameSync(electronBin, targetBin);
fs.chmodSync(targetBin, 0o755);

const hash = crypto.createHash('sha256');
hash.update(fs.readFileSync(asarPath));
const info = {
  product: 'LazyCoder',
  version: pkg.version,
  electron: pkg.devDependencies.electron,
  builtAt: new Date().toISOString(),
  appAsarSha256: hash.digest('hex'),
  output: path.relative(root, outDir)
};
fs.writeFileSync(path.join(buildDir, 'BUILD_INFO.json'), JSON.stringify(info, null, 2) + '\n');
console.log('  runtime copied (' + (fs.statSync(path.join(outDir, 'resources', 'app.asar')).size / 1024).toFixed(1) + ' KB app.asar)');
console.log('  app.asar sha256 ' + info.appAsarSha256);
console.log('Done -> ' + path.relative(root, outDir) + '/lazycoder');
