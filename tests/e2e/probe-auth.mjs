import { _electron as electron } from 'playwright-core';
import { mkdtempSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
delete process.env.ELECTRON_RUN_AS_NODE;

const userData = mkdtempSync(join(tmpdir(), 'qoder-auth-'));
const app = await electron.launch({
  args: ['.', '--no-sandbox'],
  cwd: process.cwd(),
  env: { ...process.env, LAZYCODER_USER_DATA: userData, DISPLAY: process.env.DISPLAY || ':1' }
});
const page = await app.firstWindow();
const errors = [];
page.on('console', (msg) => { if (msg.type() === 'error') errors.push('[console] ' + msg.text()); });
page.on('pageerror', (err) => errors.push('[pageerror] ' + err.message));
await page.waitForTimeout(1800);
await app.evaluate(async ({ BrowserWindow }) => {
  const win = BrowserWindow.getAllWindows()[0];
  win.setSize(1360, 860);
  win.center();
});
await page.waitForTimeout(700);
const shot = await app.evaluate(async ({ BrowserWindow }) => {
  const win = BrowserWindow.getAllWindows()[0];
  return (await win.webContents.capturePage()).toPNG().toString('base64');
});
writeFileSync('tests/e2e/probe-auth.png', Buffer.from(shot, 'base64'));
const state = await page.evaluate(() => {
  const card = document.querySelector('.auth-card');
  const art = document.querySelector('.auth-art');
  const img = document.querySelector('.auth-art .welcome-video');
  const title = document.querySelector('.auth-title');
  const lede = document.querySelector('.auth-lede');
  const signin = document.querySelector('#ob-signin');
  const lang = document.querySelector('.auth-lang');
  const rect = (node) => node ? { x: Math.round(node.getBoundingClientRect().x), y: Math.round(node.getBoundingClientRect().y), w: Math.round(node.getBoundingClientRect().width), h: Math.round(node.getBoundingClientRect().height) } : null;
  const cs = (node, props) => node ? Object.fromEntries(props.map((p) => [p, getComputedStyle(node)[p]])) : null;
  return {
    viewport: [innerWidth, innerHeight],
    card: rect(card), art: rect(art), video: rect(img), title: rect(title), lede: rect(lede), signin: rect(signin), lang: rect(lang),
    cardStyle: cs(card, ['backgroundColor', 'borderRadius', 'borderColor', 'boxShadow']),
    titleStyle: cs(title, ['fontSize', 'lineHeight', 'fontWeight', 'fontFamily', 'color']),
    ledeStyle: cs(lede, ['fontSize', 'lineHeight', 'color']),
    signinStyle: cs(signin, ['height', 'backgroundColor', 'borderRadius', 'fontSize', 'color']),
    videoStyle: cs(img, ['borderRadius', 'objectFit'])
  };
});
await page.click('#ob-signin');
await page.waitForSelector('#signin-notice:not(.is-hidden)', { timeout: 4000 });
await page.waitForTimeout(250);
const noticeShot = await app.evaluate(async ({ BrowserWindow }) => {
  const win = BrowserWindow.getAllWindows()[0];
  return (await win.webContents.capturePage()).toPNG().toString('base64');
});
writeFileSync('tests/e2e/probe-auth-notice.png', Buffer.from(noticeShot, 'base64'));
const noticeState = await page.evaluate(() => {
  const dialog = document.querySelector('.signin-dialog');
  const rect = dialog ? dialog.getBoundingClientRect() : null;
  return { rect: rect && { x: Math.round(rect.x), y: Math.round(rect.y), w: Math.round(rect.width), h: Math.round(rect.height) }, title: document.querySelector('#signin-title')?.textContent };
});
await page.click('#signin-continue');
await page.waitForSelector('#shell.ready', { timeout: 5000 });
const entered = await page.evaluate(() => ({
  onboardingHidden: document.querySelector('#onboarding').classList.contains('is-hidden'),
  noticeHidden: document.querySelector('#signin-notice').classList.contains('is-hidden')
}));
console.log(JSON.stringify({ state, notice: noticeState, entered, errors }, null, 2));
await app.close();
