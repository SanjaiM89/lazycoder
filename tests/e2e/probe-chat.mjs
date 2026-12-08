import { _electron as electron } from 'playwright-core';
import { mkdtempSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { startMockModel } from './mock-server.mjs';
delete process.env.ELECTRON_RUN_AS_NODE;

const server = await startMockModel();
const userData = mkdtempSync(join(tmpdir(), 'qoder-chat-'));
const app = await electron.launch({
  args: ['.', '--no-sandbox', '--workspace=' + process.cwd() + '/tests/fixtures/workspace'],
  cwd: process.cwd(),
  env: { ...process.env, LAZYCODER_USER_DATA: userData, DISPLAY: process.env.DISPLAY || ':1' }
});
const page = await app.firstWindow();
const errors = [];
page.on('console', (msg) => { if (msg.type() === 'error') errors.push('[console] ' + msg.text()); });
page.on('pageerror', (err) => errors.push('[pageerror] ' + err.message));
const shot = async (name) => {
  const data = await app.evaluate(async ({ BrowserWindow }) => {
    const win = BrowserWindow.getAllWindows()[0];
    return (await win.webContents.capturePage()).toPNG().toString('base64');
  });
  writeFileSync('tests/e2e/' + name, Buffer.from(data, 'base64'));
};
await page.waitForTimeout(1200);
if (await page.locator('#onboarding:not(.is-hidden)').count()) { await page.click('#ob-signin'); await page.waitForTimeout(250); await page.click('#signin-continue'); await page.waitForTimeout(700); }
await page.evaluate(async ({ baseUrl }) => {
  await window.qoder.settings.update({ apiKey: 'test-key-123', baseUrl, model: 'mock-model', theme: 'forest-light', onboarded: true, animations: true });
}, { baseUrl: server.baseUrl });
await page.reload();
await page.waitForTimeout(1600);
await shot('probe-home-light.png');
await page.fill('#home-composer .composer-input', 'Explain this project');
await page.press('#home-composer .composer-input', 'Enter');
await page.waitForSelector('.message.assistant.streaming', { timeout: 10000 });
await page.waitForTimeout(160);
await shot('probe-chat-streaming.png');
await page.waitForSelector('.message.assistant .msg-content code', { timeout: 15000 });
await page.waitForTimeout(700);
await shot('probe-chat-done.png');
const state = await page.evaluate(() => ({
  view: document.getElementById('task-view').className,
  thread: document.getElementById('thread').innerText.slice(0, 700),
  messages: [...document.querySelectorAll('.message')].map((node) => ({ cls: node.className, text: node.innerText.slice(0, 250) })),
  taskTitle: document.getElementById('task-title')?.textContent,
  tasks: [...document.querySelectorAll('.task-item')].map((node) => node.innerText),
  status: document.getElementById('status-connection')?.innerText,
  composer: document.querySelector('#task-composer .composer-input')?.placeholder,
  bodyClasses: document.body.className
}));
console.log(JSON.stringify(state, null, 2));
await app.close();
await server.close();
