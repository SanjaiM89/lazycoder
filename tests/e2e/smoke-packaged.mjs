import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { _electron as electron } from 'playwright-core';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const binary = path.join(root, 'build', 'LazyCoder', 'lazycoder');
if (!fs.existsSync(binary)) {
  console.error('Packaged binary not found. Run npm run build first.');
  process.exit(1);
}
const userDataDir = fs.mkdtempSync(path.join(os.tmpdir(), 'qoder-pkg-'));
const env = { ...process.env, DISPLAY: process.env.DISPLAY || ':1', LAZYCODER_USER_DATA: userDataDir };
delete env.ELECTRON_RUN_AS_NODE;
const app = await electron.launch({
  executablePath: binary,
  args: ['--no-sandbox', '--user-data-dir=' + userDataDir, '--workspace=' + path.join(root, 'tests', 'fixtures', 'workspace')],
  cwd: root,
  env
});
const page = await app.firstWindow();
const errors = [];
page.on('pageerror', (err) => errors.push(err.message));
await page.waitForSelector('#onboarding:not(.is-hidden)');
await page.click('#ob-signin');
await page.waitForSelector('#signin-notice:not(.is-hidden)');
await page.click('#signin-continue');
await page.waitForSelector('#shell.ready');
await page.waitForSelector('#home:not(.is-hidden)');
await page.waitForTimeout(1200);
assert.equal(await page.locator('.menu-btn').count(), 4);
assert.equal(await page.locator('#status-meter').count(), 1);
assert.equal((await page.textContent('#ws-name')).trim(), 'workspace');
await page.screenshot({ path: path.join(root, 'docs', 'screenshots', '09-packaged.png') });
assert.deepEqual(errors, []);
console.log('PASS packaged application launches, loads the workspace and renders the shell');
await app.close();
