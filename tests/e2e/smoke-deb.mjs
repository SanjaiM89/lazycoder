import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { _electron as electron } from 'playwright-core';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const binary = process.argv[2] || '/tmp/qoder-deb-extract/opt/lazycoder/lazycoder';
if (!fs.existsSync(binary)) {
  console.error('Deb payload not found at ' + binary + '. Extract the .deb first.');
  process.exit(1);
}
const env = { ...process.env, DISPLAY: process.env.DISPLAY || ':1', LAZYCODER_USER_DATA: fs.mkdtempSync(path.join(os.tmpdir(), 'qoder-deb-')) };
delete env.ELECTRON_RUN_AS_NODE;
const app = await electron.launch({
  executablePath: binary,
  args: ['--no-sandbox', '--workspace=' + path.join(root, 'tests', 'fixtures', 'workspace')],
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
assert.equal(await page.locator('.menu-btn').count(), 4);
assert.equal((await page.textContent('#ws-name')).trim(), 'workspace');
assert.deepEqual(errors, []);
console.log('PASS extracted .deb payload launches and loads the workspace');
await app.close();
