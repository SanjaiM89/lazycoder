import { _electron as electron } from 'playwright-core';
import { mkdtempSync, existsSync, unlinkSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { startMockModel } from './mock-server.mjs';
delete process.env.ELECTRON_RUN_AS_NODE;

const server = await startMockModel();
const userData = mkdtempSync(join(tmpdir(), 'qoder-tools-'));
const target = 'tests/fixtures/workspace/src/tool-created.js';
const askTarget = 'tests/fixtures/workspace/src/ask-should-not-write.js';
try { if (existsSync(target)) unlinkSync(target); } catch {}
try { if (existsSync(askTarget)) unlinkSync(askTarget); } catch {}
const app = await electron.launch({
  args: ['.', '--no-sandbox', '--workspace=' + process.cwd() + '/tests/fixtures/workspace'],
  cwd: process.cwd(),
  env: { ...process.env, LAZYCODER_USER_DATA: userData, DISPLAY: process.env.DISPLAY || ':1' }
});
const page = await app.firstWindow();
const errors = [];
page.on('console', (msg) => { if (msg.type() === 'error') errors.push('[console] ' + msg.text()); });
page.on('pageerror', (err) => errors.push('[pageerror] ' + err.message));
await page.waitForTimeout(1200);
if (await page.locator('#onboarding:not(.is-hidden)').count()) { await page.click('#ob-signin'); await page.waitForTimeout(250); await page.click('#signin-continue'); await page.waitForTimeout(600); }
await page.evaluate(async ({ baseUrl }) => {
  await window.qoder.settings.update({ apiKey: 'test-key-123', baseUrl, model: 'mock-model', theme: 'forest-light', onboarded: true, permissions: { read: true, write: true, commands: true } });
}, { baseUrl: server.baseUrl });
await page.reload();
await page.waitForTimeout(1300);
await page.fill('#home-composer .composer-input', 'create file with the tool');
await page.press('#home-composer .composer-input', 'Enter');
await page.waitForSelector('.tool-card', { timeout: 10000 });
await page.waitForSelector('.tool-card.done', { timeout: 10000 });
await page.waitForTimeout(3000);
const { writeFileSync } = await import('node:fs');
const png = await app.evaluate(async ({ BrowserWindow }) => (await BrowserWindow.getAllWindows()[0].webContents.capturePage()).toPNG().toString('base64'));
writeFileSync('tests/e2e/probe-tools.png', Buffer.from(png, 'base64'));
const writeState = await page.evaluate(() => ({
  tool: document.querySelector('.tool-card')?.innerText,
  tools: document.querySelectorAll('.tool-card').length,
  text: document.querySelector('.message.assistant .msg-content')?.innerText,
  changes: document.getElementById('status-changes')?.innerText,
  fileExists: true
}));
const created = existsSync(target);
const body = existsSync(target) ? (await import('node:fs')).readFileSync(target, 'utf8') : '';
await page.fill('#task-composer .composer-input', 'run command echo tool');
await page.click('#task-composer [data-mode="agent"]');
await page.press('#task-composer .composer-input', 'Enter');
await page.waitForFunction(() => document.querySelectorAll('.tool-card').length >= 2, null, { timeout: 10000 });
await page.waitForFunction(() => [...document.querySelectorAll('.tool-card')].at(-1)?.innerText.includes('Running command'), null, { timeout: 10000 });
await page.waitForTimeout(700);
const runState = await page.evaluate(() => ({
  cards: [...document.querySelectorAll('.tool-card')].map((n) => n.innerText),
  messages: document.querySelectorAll('.message').length,
  changes: document.getElementById('status-changes')?.innerText
}));
console.log(JSON.stringify({ created, body, writeState, runState, errors, requests: server.state.requests.map((r) => ({ roles: r.body.messages.map((m) => m.role), last: r.body.messages.at(-1) })) }, null, 2));
await app.close();
await server.close();
try { if (existsSync(target)) unlinkSync(target); } catch {}
try { if (existsSync(askTarget)) unlinkSync(askTarget); } catch {}
