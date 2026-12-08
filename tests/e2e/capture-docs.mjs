import { _electron as electron } from 'playwright-core';
import { mkdtempSync, mkdirSync, writeFileSync, existsSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { startMockModel } from './mock-server.mjs';
delete process.env.ELECTRON_RUN_AS_NODE;

const root = process.cwd();
const fixture = join(root, 'tests/fixtures/workspace');
const out = join(root, 'docs/screenshots');
mkdirSync(out, { recursive: true });
if (existsSync(join(root, 'tests/fixtures/workspace/src/tool-created.js'))) {
  rmSync(join(root, 'tests/fixtures/workspace/src/tool-created.js'), { force: true });
}
const userData = mkdtempSync(join(tmpdir(), 'qoder-docs-'));
const mock = await startMockModel();
let app;

async function launch() {
  const instance = await electron.launch({
    args: ['.', '--no-sandbox', '--workspace=' + fixture],
    cwd: root,
    env: { ...process.env, LAZYCODER_USER_DATA: userData, DISPLAY: process.env.DISPLAY || ':1' }
  });
  const page = await instance.firstWindow();
  await page.waitForTimeout(1200);
  await instance.evaluate(async ({ BrowserWindow }) => {
    const win = BrowserWindow.getAllWindows()[0];
    win.setSize(1360, 860);
    win.center();
  });
  await page.waitForTimeout(600);
  return { instance, page };
}

async function shot(instance, name) {
  const png = await instance.evaluate(async ({ BrowserWindow }) => {
    const win = BrowserWindow.getAllWindows()[0];
    return (await win.webContents.capturePage()).toPNG().toString('base64');
  });
  writeFileSync(join(out, name), Buffer.from(png, 'base64'));
}

try {
  let session = await launch();
  app = session.instance;
  let page = session.page;
  await shot(app, '01-welcome.png');

  await page.click('#ob-signin');
  await page.waitForSelector('#signin-notice:not(.is-hidden)');
  await page.click('#signin-continue');
  await page.waitForSelector('#shell.ready', { timeout: 8000 });

  await page.click('.menu-btn[data-menu="file"]');
  await page.click('.popover [data-menu-id="settings"]');
  await page.waitForSelector('.settings-modal');
  await page.click('[data-tab="models"]');
  await page.fill('[data-field="baseUrl"]', mock.baseUrl);
  await page.fill('[data-field="model"]', 'mock-model');
  await page.fill('[data-field="apiKey"]', 'test-key-123');
  await page.click('[data-tab="permissions"]');
  await page.check('[data-perm="write"]');
  await page.check('[data-perm="commands"]');
  await shot(app, '02-settings.png');
  await page.click('[data-settings-save]');
  await page.waitForSelector('.settings-modal', { state: 'hidden' });

  await page.fill('#home-composer .composer-input', 'Explain this project');
  await page.press('#home-composer .composer-input', 'Enter');
  await page.waitForSelector('.tool-card.done, .message.assistant:not(.streaming)', { timeout: 15000 }).catch(() => {});
  await page.waitForTimeout(1200);
  await shot(app, '03-chat.png');

  await page.click('.dock [data-view="files"]');
  await page.waitForSelector('.tree-row[data-dir="src"]');
  await page.click('.tree-row[data-dir="src"]');
  await page.waitForSelector('.tree-row[data-file="src/math.js"]');
  await page.click('.tree-row[data-file="src/math.js"]');
  await page.waitForSelector('#context:not(.is-hidden) .editor-input');
  await page.waitForTimeout(400);
  await shot(app, '04-file-viewer.png');
  await page.click('#context-close').catch(() => {});

  await page.click('#new-task');
  await page.waitForSelector('#home:not(.is-hidden)');
  await page.fill('#home-composer .composer-input', 'create file with the tool');
  await page.press('#home-composer .composer-input', 'Enter');
  await page.waitForFunction(() => /1 change/.test(document.querySelector('#status-changes')?.innerText || ''), null, { timeout: 20000 });
  await page.click('#status-changes');
  await page.waitForSelector('.popover-change');
  await page.click('.popover-change');
  await page.waitForSelector('#context .diff-table tr.add');
  await page.waitForTimeout(400);
  await shot(app, '05-review.png');
  await page.click('#context-close');
  await page.waitForTimeout(300);

  await page.keyboard.press('Control+k');
  await page.waitForSelector('#palette:not(.is-hidden)');
  await page.fill('#palette-input', 'theme');
  await page.waitForTimeout(300);
  await shot(app, '06-palette.png');
  await page.keyboard.press('Escape');

  await page.click('#dock-home');
  await page.waitForTimeout(500);
  await shot(app, '07-light-theme.png');

  await app.close();
  app = null;
  session = await launch();
  app = session.instance;
  page = session.page;
  await page.waitForSelector('#home:not(.is-hidden)', { timeout: 10000 });
  await page.waitForTimeout(600);
  await shot(app, '08-restored.png');
  console.log('captured welcome, settings, chat, file, review, palette, theme, restored');
} finally {
  if (app) await app.close().catch(() => {});
  await mock.close();
}
