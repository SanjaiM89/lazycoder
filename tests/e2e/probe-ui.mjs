import { _electron as electron } from 'playwright-core';
import { mkdtempSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
delete process.env.ELECTRON_RUN_AS_NODE;

const userData = mkdtempSync(join(tmpdir(), 'qoder-probe-'));
const app = await electron.launch({
  args: ['.', '--no-sandbox', '--workspace=/tmp/qoder-probe-ws'],
  cwd: process.cwd(),
  env: { ...process.env, LAZYCODER_USER_DATA: userData, DISPLAY: process.env.DISPLAY || ':1' }
});
const page = await app.firstWindow();
const errors = [];
page.on('console', (msg) => { if (msg.type() === 'error') errors.push('[console] ' + msg.text()); });
page.on('pageerror', (err) => errors.push('[pageerror] ' + err.message));
await page.waitForTimeout(1500);
if (await page.locator('#onboarding:not(.is-hidden)').count()) { await page.click('#ob-signin'); await page.waitForTimeout(250); await page.click('#signin-continue'); await page.waitForTimeout(900); }
const nativeShot = async (name) => {
  const shot = await app.evaluate(async ({ BrowserWindow }) => {
    const win = BrowserWindow.getAllWindows()[0];
    const image = await win.webContents.capturePage();
    return image.toPNG().toString('base64');
  });
  writeFileSync('tests/e2e/' + name, Buffer.from(shot, 'base64'));
};
await nativeShot('probe-home.png');
const initial = await page.evaluate(() => ({
  workspace: document.getElementById('ws-name')?.textContent,
  tasks: document.querySelectorAll('.task-item').length,
  treeRows: document.querySelectorAll('.tree-row').length,
  homeVisible: !document.getElementById('home').classList.contains('is-hidden'),
  suggestions: [...document.querySelectorAll('.suggestion')].map((node) => ({ title: node.querySelector('strong')?.textContent, desc: node.querySelector('small')?.textContent, h: node.getBoundingClientRect().height })),
  overflow: [document.getElementById('home').scrollWidth, document.getElementById('home').clientWidth],
  shellReady: document.getElementById('shell').className
}));
await page.click('[data-view="files"]');
await page.waitForTimeout(500);
const tree = await page.evaluate(() => [...document.querySelectorAll('.tree-row')].map((node) => ({ text: node.textContent.trim(), path: node.dataset.file || node.dataset.dir })));
await page.click('.tree-row[data-dir="src"]');
await page.waitForTimeout(300);
await page.click('.tree-row[data-file="src/greet.js"]');
await page.waitForTimeout(500);
await nativeShot('probe-editor.png');
const editorState = await page.evaluate(() => ({
  context: document.getElementById('context')?.className,
  tabs: [...document.querySelectorAll('.context-tab')].map((node) => node.textContent.trim()),
  crumb: document.getElementById('crumb-file')?.textContent,
  highlight: document.querySelector('.editor-highlight')?.textContent?.slice(0, 120),
  inputValue: document.querySelector('.editor-input')?.value?.slice(0, 120),
  activeRow: document.querySelector('.tree-row.active')?.dataset.file
}));
await page.keyboard.press('Control+,');
await page.waitForTimeout(500);
await nativeShot('probe-settings.png');
const settingsState = await page.evaluate(() => ({
  modal: document.getElementById('modal')?.className,
  title: document.querySelector('.modal-title')?.textContent,
  tabs: [...document.querySelectorAll('.settings-tab')].map((node) => node.textContent.trim()),
  labels: document.querySelector('.modal')?.innerText.slice(0, 500),
  theme: (() => { const card = document.querySelector('.theme-card'); const sw = card?.querySelector('.theme-swatch'); const kids = sw ? [...sw.children] : []; return { html: card?.outerHTML, sw: sw ? { bg: getComputedStyle(sw).backgroundColor, display: getComputedStyle(sw).display, w: sw.getBoundingClientRect().width, h: sw.getBoundingClientRect().height } : null, kids: kids.map((k) => ({ tag: k.tagName, bg: getComputedStyle(k).backgroundColor, display: getComputedStyle(k).display, flex: getComputedStyle(k).flex, w: k.getBoundingClientRect().width, h: k.getBoundingClientRect().height })) }; })()
}));
await page.keyboard.press('Escape');
await page.waitForTimeout(300);
await page.keyboard.press('Control+' + String.fromCharCode(96));
await page.waitForTimeout(1200);
await nativeShot('probe-terminal.png');
const terminalState = await page.evaluate(() => ({
  panel: document.getElementById('terminal-panel')?.className,
  output: document.getElementById('terminal-output')?.textContent?.slice(0, 300),
  cwd: document.getElementById('terminal-cwd')?.textContent,
  inputDisabled: document.getElementById('terminal-input')?.disabled
}));
console.log(JSON.stringify({ initial, tree, editorState, settingsState, terminalState, errors }, null, 2));
await app.close();