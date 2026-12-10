import { _electron as electron } from 'playwright-core';
import { spawn } from 'node:child_process';
import assert from 'node:assert/strict';
import { mkdtempSync, mkdirSync, readFileSync, writeFileSync, existsSync, rmSync, cpSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { basename, join } from 'node:path';
import { startMockModel } from './mock-server.mjs';

delete process.env.ELECTRON_RUN_AS_NODE;

const root = process.cwd();
const fixtureSource = join(root, 'tests/fixtures/workspace');
const fixture = mkdtempSync(join(tmpdir(), 'qoder-e2e-ws-'));
cpSync(fixtureSource, fixture, { recursive: true });
const mathPath = join(fixture, 'src/math.js');
const mathOriginal = readFileSync(mathPath, 'utf8');
const createdPath = join(fixture, 'src/tool-created.js');
const userData = mkdtempSync(join(tmpdir(), 'qoder-e2e-'));
let secondProject = null;
const outDir = join(root, 'tests/e2e/out');
mkdirSync(outDir, { recursive: true });
const results = [];
const errors = [];

function step(name) { console.log('STEP ' + name); results.push({ name, ok: false, at: Date.now() }); return results.at(-1); }
function pass(entry) { entry.ok = true; }

// A previous interrupted run may have left the agent-created file behind; the
// diff step needs a genuine create, so reset the fixture up front.
try { if (existsSync(createdPath)) rmSync(createdPath, { force: true }); } catch {}
const server = await startMockModel();
// A real process inside the workspace: the background-terminal check resolves
// it from its pid and the stop action must terminate it.
const sleeper = spawn('sleep', ['120'], { cwd: fixture, stdio: 'ignore' });
server.state.backgroundPid = sleeper.pid;
const sleeperExited = new Promise((resolve) => sleeper.once('exit', resolve));
let app;
try {
  app = await electron.launch({
    args: ['.', '--no-sandbox', '--user-data-dir=' + userData, '--workspace=' + fixture],
    cwd: root,
    env: { ...process.env, LAZYCODER_USER_DATA: userData, DISPLAY: process.env.DISPLAY || ':1' }
  });
  const page = await app.firstWindow();
  page.on('console', (msg) => { if (msg.type() === 'error') errors.push('[console] ' + msg.text()); });
  page.on('pageerror', (err) => errors.push('[pageerror] ' + err.message));
  const shot = async (name) => {
    const png = await app.evaluate(async ({ BrowserWindow }) => (await BrowserWindow.getAllWindows()[0].webContents.capturePage()).toPNG().toString('base64'));
    writeFileSync(join(outDir, name + '.png'), Buffer.from(png, 'base64'));
  };

  let entry = step('onboarding and shell');
  // Wait until the boot overlay hands over to either the shell or onboarding.
  await page.waitForFunction(() => document.querySelector('#shell.ready') || document.querySelector('#onboarding:not(.is-hidden)'), null, { timeout: 20000 });
  if (await page.locator('#onboarding:not(.is-hidden)').count()) {
    await page.click('#ob-signin');
    // The dialog animates in for ~280 ms; clicking mid-animation can miss it.
    await page.waitForFunction(() => {
      const dialog = document.querySelector('#signin-notice .signin-dialog');
      return Boolean(dialog) && dialog.getAnimations().every((animation) => animation.playState !== 'running');
    }, null, { timeout: 5000 });
    await page.click('#signin-continue');
    await page.waitForTimeout(700);
  }
  await page.waitForSelector('#shell.ready', { timeout: 20000 });
  await page.waitForSelector('#home:not(.is-hidden)', { timeout: 8000 });
  pass(entry);

  entry = step('settings provider, draft retention and theme');
  await page.click('.menu-btn[data-menu="file"]');
  await page.click('.popover [data-menu-id="settings"]');
  await page.waitForSelector('.settings-modal', { timeout: 5000 });
  await page.click('[data-tab="models"]');
  assert.equal(await page.locator('[data-engine]').count(), 4);
  assert.equal(await page.locator('[data-engine-extras].is-hidden').count(), 1);
  await page.fill('[data-field="baseUrl"]', server.baseUrl);
  await page.fill('[data-field="model"]', 'mock-model');
  await page.fill('[data-field="apiKey"]', 'test-key-123');
  await page.click('[data-test-model]');
  await page.waitForSelector('.test-result.ok', { timeout: 8000 });
  assert.match(await page.locator('.test-result.ok').innerText(), /mock-model|Connected|reachable/i);
  await page.click('[data-tab="general"]');
  await page.waitForSelector('.theme-grid');
  assert.equal(await page.locator('[data-theme-pick]').count(), 9);
  assert.equal(await page.locator('.theme-card .theme-swatch').count(), 9);
  await page.click('[data-theme-pick="forest-light"]');
  await page.click('[data-tab="models"]');
  assert.equal(await page.inputValue('[data-field="apiKey"]'), 'test-key-123');
  assert.equal(await page.inputValue('[data-field="baseUrl"]'), server.baseUrl);
  await page.click('[data-tab="permissions"]');
  await page.check('[data-perm="write"]');
  await page.check('[data-perm="commands"]');
  // Secrets are write-only: the value is stored encrypted and never listed.
  await page.click('[data-tab="secrets"]');
  await page.fill('[data-secret-name]', 'E2E_SECRET');
  await page.fill('[data-secret-value]', 'value-123');
  await page.click('[data-secret-add]');
  await page.waitForSelector('.secret-row', { timeout: 5000 });
  assert.match(await page.locator('.secret-row').innerText(), /E2E_SECRET/);
  assert.equal(await page.locator('.secret-row').innerText().then((text) => text.includes('value-123')), false);
  await page.click('[data-settings-save]');
  await page.waitForSelector('.settings-modal', { state: 'hidden', timeout: 5000 });
  const saved = await page.evaluate(() => window.qoder.settings.get());
  assert.equal(saved.hasApiKey, true);
  assert.equal(saved.model, 'mock-model');
  assert.equal(saved.theme, 'forest-light');
  assert.equal(saved.permissions.write, true);
  assert.equal(saved.permissions.commands, true);
  assert.deepEqual(saved.secretNames, ['E2E_SECRET']);
  assert.equal(saved.secrets, undefined, 'secret values never reach the renderer');
  await shot('e2e-home');
  pass(entry);

  entry = step('model picker');
  await page.click('#home-composer [data-act="model"]');
  await page.waitForSelector('.model-picker-popover', { timeout: 5000 });
  const pickerText = await page.locator('.model-picker-popover').innerText();
  assert.equal(await page.locator('#mp-search').count(), 1);
  assert.match(pickerText, /reasoning/i);
  await page.waitForSelector('.mp-group-label:has-text("OpenCode")', { timeout: 10000 });
  await page.fill('#mp-search', 'mock');
  await page.waitForTimeout(150);
  assert.ok(await page.locator('.mp-row').count() >= 1);
  await page.click('#mp-reasoning [data-reasoning="high"]');
  const reasoning = await page.evaluate(async () => (await window.qoder.settings.get()).reasoningEffort);
  assert.equal(reasoning, 'high');
  await page.keyboard.press('Escape');
  pass(entry);

  entry = step('home chat streaming and completion');
  await page.fill('#home-composer .composer-input', 'Explain this project');
  await page.press('#home-composer .composer-input', 'Enter');
  await page.waitForSelector('.message.assistant', { timeout: 8000 });
  await page.waitForSelector('.message.assistant.streaming', { timeout: 4000 }).catch(() => {});
  await page.waitForFunction(() => {
    const node = document.querySelector('.task-view:not(.is-hidden) .message.assistant');
    return node && !node.classList.contains('streaming') && /tiny demo/i.test(node.innerText);
  }, null, { timeout: 12000 });
  assert.equal(await page.locator('#task-view:not(.is-hidden)').count(), 1);
  assert.equal(await page.locator('#task-list .task-item').count() > 0, true);
  const composerStats = await page.locator('#task-composer [data-composer-stats]').innerText();
  assert.match(composerStats, /tok\/s/);
  assert.match(composerStats, /tokens/);
  const turnPill = await page.locator('.message.assistant .usage-pill').last().innerText();
  assert.match(turnPill, /tok\/s/);
  await page.click('#task-composer [data-stat="usage"]');
  await page.waitForSelector('.popover .usage-detail-row', { timeout: 4000 });
  assert.match(await page.locator('.popover').innerText(), /Total/);
  await page.keyboard.press('Escape');
  pass(entry);

  entry = step('reasoning and context rail');
  await page.fill('#task-composer .composer-input', 'reason please');
  await page.press('#task-composer .composer-input', 'Enter');
  // While streaming, reasoning and tool activity live in the thinking panel.
  await page.waitForSelector('.thinking-step.reasoning', { timeout: 8000 });
  await shot('e2e-thinking');
  await page.waitForSelector('.reasoning-block', { timeout: 8000 });
  // The finished block is collapsed, so read its summary and body separately.
  const reasoningBlock = page.locator('.reasoning-block').last();
  assert.match(await reasoningBlock.locator('summary').innerText(), /Thinking/);
  assert.match(await reasoningBlock.locator('.reasoning-inner').textContent(), /Considering/);
  await page.waitForFunction(() => !document.querySelector('#task-composer .send-btn')?.classList.contains('stop'), null, { timeout: 15000 });
  const railHeight = await page.evaluate(() => document.querySelector('#context-rail-fill')?.style.height);
  assert.ok(railHeight && railHeight !== '0%', 'context rail shows usage: ' + railHeight);
  await page.click('#context-rail');
  await page.waitForSelector('.popover [data-compress]', { timeout: 5000 });
  assert.match(await page.locator('.popover').innerText(), /context window/i);
  await page.keyboard.press('Escape');
  pass(entry);

  entry = step('project chat grouping');
  await page.click('.dock [data-view="tasks"]');
  await page.waitForSelector('#tasks-panel:not(.is-hidden)', { timeout: 5000 });
  await page.waitForSelector('#task-list .project-group', { timeout: 5000 });
  assert.ok(await page.locator('#task-list .project-group').count() >= 1);
  const projectName = await page.locator('#task-list .project-group .project-name').first().innerText();
  assert.ok(projectName.trim().length > 0);
  await page.click('#task-list .project-group .project-toggle');
  assert.equal(await page.locator('#task-list .project-group.collapsed').count() >= 1, true);
  await page.click('#task-list .project-group .project-toggle');
  await page.click('#task-list .project-group .project-toggle', { button: 'right' });
  await page.waitForSelector('.popover .pm-row', { timeout: 5000 });
  await page.keyboard.press('Escape');
  await page.hover('#task-list .project-group .project-head');
  await page.click('#task-list .project-group .project-new');
  await page.waitForSelector('#home:not(.is-hidden)', { timeout: 5000 });
  await page.waitForTimeout(150);
  await page.click('#task-list .project-group .project-chats .task-item .task-open');
  await page.waitForSelector('#task-view:not(.is-hidden)', { timeout: 5000 });
  // Pin from the message header, then unpin again.
  await page.click('#task-pin');
  await page.waitForFunction(() => document.querySelectorAll('#pinned-list .task-item').length === 1, null, { timeout: 5000 });
  await page.click('#task-pin');
  await page.waitForFunction(() => document.querySelectorAll('#pinned-list .task-item').length === 0, null, { timeout: 5000 });
  // Pin from the task menu: the menu must close and the task move to Pinned.
  await page.click('#task-list .task-item .task-more');
  await page.waitForSelector('.popover [data-menu-id="pin"]', { timeout: 5000 });
  await page.click('.popover [data-menu-id="pin"]');
  await page.waitForTimeout(400);
  assert.equal(await page.locator('.popover').count(), 0, 'task menu closes after pinning');
  await page.waitForFunction(() => document.querySelectorAll('#pinned-list .task-item').length === 1, null, { timeout: 5000 });
  await page.click('#pinned-list .task-item .task-more');
  await page.waitForSelector('.popover [data-menu-id="pin"]', { timeout: 5000 });
  await page.click('.popover [data-menu-id="pin"]');
  await page.waitForTimeout(400);
  await page.waitForFunction(() => document.querySelectorAll('#pinned-list .task-item').length === 0, null, { timeout: 5000 });
  pass(entry);

  entry = step('stop generation and continue');
  await page.emulateMedia({ reducedMotion: 'no-preference' });
  await page.fill('#task-composer .composer-input', 'slow stream please');
  await page.press('#task-composer .composer-input', 'Enter');
  await page.waitForSelector('.message.assistant.streaming .working-line', { timeout: 8000 });
  // One thinking indicator only: the panel header, no separate waiting line.
  assert.equal(await page.locator('.assistant-waiting').count(), 0);
  await page.waitForSelector('[data-thinking-panel] .thinking-head', { timeout: 8000 });
  assert.match(await page.locator('[data-thinking-panel] [data-working-text]').innerText(), /\d/);
  await page.waitForSelector('#task-composer .send-btn.stop', { timeout: 8000 });
  await page.waitForFunction(() => /tok\/s/.test(document.querySelector('#task-composer [data-composer-stats]')?.textContent || ''), null, { timeout: 8000 });
  await page.waitForTimeout(500);
  await page.click('#task-composer .send-btn.stop');
  await page.waitForSelector('.continue-btn', { timeout: 10000 });
  assert.match(await page.locator('.message.assistant').last().innerText(), /Generation stopped/);
  await page.click('.continue-btn');
  await page.waitForFunction(() => (document.querySelector('.thread')?.innerText || '').includes('Continue from where you left off.'), null, { timeout: 8000 });
  const continueRequest = server.state.requests.at(-1);
  assert.match(continueRequest.body.messages.at(-1).content, /Continue from where you left off/);
  await page.waitForFunction(() => !document.querySelector('#task-composer .send-btn')?.classList.contains('stop'), null, { timeout: 15000 });
  pass(entry);

  entry = step('parallel tasks and queued messages');
  // Task A starts a slow turn, then gets a queued follow-up.
  await page.click('#new-task');
  await page.waitForSelector('#home:not(.is-hidden)', { timeout: 5000 });
  await page.fill('#home-composer .composer-input', 'slow stream please');
  await page.press('#home-composer .composer-input', 'Enter');
  await page.waitForSelector('#task-composer .send-btn.stop', { timeout: 8000 });
  await page.fill('#task-composer .composer-input', 'queued follow up');
  await page.press('#task-composer .composer-input', 'Enter');
  // Task B runs to completion while task A is still streaming.
  await page.click('#new-task');
  await page.waitForSelector('#home:not(.is-hidden)', { timeout: 5000 });
  await page.fill('#home-composer .composer-input', 'Explain this project');
  await page.press('#home-composer .composer-input', 'Enter');
  await page.waitForFunction(() => {
    const node = document.querySelector('.task-view:not(.is-hidden) .message.assistant');
    return node && !node.classList.contains('streaming') && /tiny demo/i.test(node.innerText);
  }, null, { timeout: 15000 });
  // Back in task A the queued message was sent after the slow turn finished.
  const slowId = await page.evaluate(async () => {
    const { sessions } = await window.qoder.sessions.list();
    return sessions.find((session) => session.title.includes('slow stream'))?.id || null;
  });
  assert.ok(slowId, 'the slow task exists');
  let slowState = null;
  for (let attempt = 0; attempt < 50; attempt += 1) {
    slowState = await page.evaluate(async (id) => {
      const session = await window.qoder.sessions.get(id);
      const users = session.messages.filter((message) => message.role === 'user');
      const assistants = session.messages.filter((message) => message.role === 'assistant' && String(message.content || '').trim());
      return { users: users.length, assistants: assistants.length };
    }, slowId);
    if (slowState.users >= 2 && slowState.assistants >= 2) break;
    await page.waitForTimeout(500);
  }
  assert.ok(slowState.users >= 2, 'the queued message was sent: ' + JSON.stringify(slowState));
  assert.ok(slowState.assistants >= 2, 'the queued message got an answer: ' + JSON.stringify(slowState));
  pass(entry);

  entry = step('open file, edit and save');
  await page.click('.dock [data-view="files"]');
  await page.waitForSelector('.tree-row[data-dir="src"]', { timeout: 6000 });
  await page.click('.tree-row[data-dir="src"]');
  await page.waitForSelector('.tree-row[data-file="src/math.js"]', { timeout: 6000 });
  await page.click('.tree-row[data-file="src/math.js"]');
  await page.waitForSelector('#context:not(.is-hidden) .editor-input', { timeout: 6000 });
  const editorText = await page.inputValue('#context .editor-input');
  assert.match(editorText, /divide/);
  await page.fill('#context .editor-input', mathOriginal.replace('export function divide', '// e2e note\nexport function divide'));
  await page.press('#context .editor-input', 'Control+s');
  await page.waitForFunction(() => document.querySelector('#toasts .toast')?.textContent.includes('Saved'), null, { timeout: 5000 });
  assert.match(readFileSync(mathPath, 'utf8'), /e2e note/);
  await shot('e2e-editor');
  writeFileSync(mathPath, mathOriginal);
  pass(entry);

  entry = step('editor follows external file changes');
  await page.evaluate(() => window.qoder.workspace.write('src/math.js', 'export const externalWrite = true;\n'));
  await page.waitForFunction(() => document.querySelector('#context .editor-input')?.value.includes('externalWrite'), null, { timeout: 5000 });
  await page.evaluate(() => window.qoder.workspace.write('src/math.js', 'export function divide(a, b) { return a / b; }\n'));
  pass(entry);

  entry = step('paste images with Ctrl+V and send as context');
  const pasteImages = async () => page.evaluate(() => {
    const input = document.querySelector('#task-composer .composer-input');
    input.focus();
    const bytes = Uint8Array.from(atob('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8AAAwAB/AF+Kb0AAAAASUVORK5CYII='), (char) => char.charCodeAt(0));
    const transfer = new DataTransfer();
    transfer.items.add(new File([bytes], 'clip.png', { type: 'image/png' }));
    input.dispatchEvent(new ClipboardEvent('paste', { clipboardData: transfer, bubbles: true, cancelable: true }));
  });
  await pasteImages();
  await pasteImages();
  await page.waitForFunction(() => document.querySelectorAll('#task-composer .attachment img').length >= 2, null, { timeout: 5000 });
  assert.equal(await page.locator('#task-composer .attachment').count(), 2);
  const pastedNames = await page.locator('#task-composer .attachment span[title]').evaluateAll((nodes) => nodes.map((node) => node.title));
  assert.notEqual(pastedNames[0], pastedNames[1]);
  assert.equal(await page.inputValue('#task-composer .composer-input'), '');
  await page.fill('#task-composer .composer-input', 'describe these screenshots');
  await page.press('#task-composer .composer-input', 'Enter');
  await page.waitForFunction(() => !document.querySelector('#task-composer .send-btn')?.classList.contains('stop'), null, { timeout: 15000 });
  const pasteRequest = server.state.requests.at(-1);
  const imageMessage = pasteRequest.body.messages.find((message) => Array.isArray(message.content) && message.content.some((part) => part.type === 'image_url'));
  assert.ok(imageMessage, 'request should contain a multimodal user message');
  assert.ok(imageMessage.content.filter((part) => part.type === 'image_url').length >= 2);
  // Attachments are also written to the session's attachments directory so
  // engines that read files from disk get a real path.
  const savedAttachment = await page.evaluate(async () => {
    const { sessions } = await window.qoder.sessions.list();
    for (const summary of sessions) {
      const session = await window.qoder.sessions.get(summary.id);
      for (const message of session.messages) {
        for (const attachment of message.attachments || []) {
          if (attachment.dataUrl) return { path: attachment.path, name: attachment.name };
        }
      }
    }
    return null;
  });
  assert.ok(savedAttachment?.path, 'pasted image is written to disk with a path');
  assert.equal(existsSync(savedAttachment.path), true);
  pass(entry);

  entry = step('large text paste becomes an attachment unless pasted as text');
  const bigText = 'line of log text\n'.repeat(3000);
  // A plain paste of the same text is prevented and stored as pasted-text.txt.
  const prevented = await page.evaluate((text) => {
    const input = document.querySelector('#task-composer .composer-input');
    input.focus();
    const transfer = new DataTransfer();
    transfer.setData('text/plain', text);
    return !input.dispatchEvent(new ClipboardEvent('paste', { clipboardData: transfer, bubbles: true, cancelable: true }));
  }, bigText);
  assert.equal(prevented, true, 'the large paste is intercepted');
  await page.waitForFunction(() => document.querySelectorAll('#task-composer .attachment').length === 1, null, { timeout: 5000 });
  assert.match(await page.locator('#task-composer .attachment').innerText(), /pasted-text\.txt/);
  assert.equal(await page.inputValue('#task-composer .composer-input'), '');
  await page.click('#task-composer .attachment [data-remove]');
  // Ctrl+Shift+V (paste as text) is left to the browser and adds no attachment.
  const preventedAsText = await page.evaluate((text) => {
    const input = document.querySelector('#task-composer .composer-input');
    input.focus();
    input.dispatchEvent(new KeyboardEvent('keydown', { key: 'v', ctrlKey: true, shiftKey: true, bubbles: true, cancelable: true }));
    const transfer = new DataTransfer();
    transfer.setData('text/plain', text);
    return !input.dispatchEvent(new ClipboardEvent('paste', { clipboardData: transfer, bubbles: true, cancelable: true }));
  }, bigText);
  assert.equal(preventedAsText, false, 'paste-as-text is not intercepted');
  assert.equal(await page.locator('#task-composer .attachment').count(), 0);
  pass(entry);

  entry = step('agent tool call, changes popover and diff');
  await page.click('#new-task');
  await page.waitForSelector('#home:not(.is-hidden)', { timeout: 5000 });
  await page.fill('#home-composer .composer-input', 'create file with the tool');
  await page.press('#home-composer .composer-input', 'Enter');
  // The thinking panel shows the running tool with its expandable body.
  const toolStep = page.locator('[data-thinking-panel] .tt-head').first();
  await toolStep.waitFor({ timeout: 8000 });
  await toolStep.click();
  await shot('e2e-tool-step');
  await page.waitForSelector('.tool-card.done', { timeout: 10000 });
  assert.ok(await page.locator('.tool-diff .diff-line.add').count() > 0, 'write tool shows an inline diff');
  assert.match(await page.locator('.tool-group-head').innerText(), /Ran 1 tool/);
  await page.click('.tool-group-head');
  assert.equal(await page.evaluate(() => document.querySelector('.tool-group').open), false);
  await page.click('.tool-group-head');
  assert.equal(await page.evaluate(() => document.querySelector('.tool-group').open), true);
  await page.waitForFunction(() => /Created src\/tool-created\.js/.test(document.querySelector('.task-view:not(.is-hidden) .message.assistant')?.innerText || ''), null, { timeout: 12000 });
  // An active goal continues in another round after the first answer; settle
  // the turn before poking at the finished transcript.
  await page.waitForFunction(() => !document.querySelector('#task-composer .send-btn')?.classList.contains('stop'), null, { timeout: 20000 });
  const blockOrder = await page.evaluate(() => {
    const messages = [...document.querySelectorAll('.task-view:not(.is-hidden) .message.assistant')];
    const content = messages.at(-1)?.querySelector('.msg-content');
    return [...(content?.children || [])].map((node) => node.dataset.blockType || node.className.split(' ')[0]);
  });
  assert.ok(blockOrder.indexOf('text') > blockOrder.indexOf('tools'), 'final text renders after the tool group: ' + blockOrder.join(','));
  assert.equal(existsSync(createdPath), true);
  await page.waitForFunction(() => /1 change/.test(document.querySelector('#status-changes')?.innerText || ''), null, { timeout: 12000 });
  assert.match(await page.locator('#status-changes').innerText(), /1 change/);
  await page.waitForSelector('.changes-card [data-review]', { timeout: 5000 });
  assert.match(await page.locator('.changes-card').innerText(), /Edited 1 file/);
  await page.click('.changes-card [data-review]');
  await page.waitForSelector('#context:not(.is-hidden) .diff-table', { timeout: 5000 });
  await page.click('#context-close');
  await page.click('#status-changes');
  await page.waitForSelector('.popover-change', { timeout: 5000 });
  await page.click('.popover-change');
  await page.waitForSelector('#context .diff-table tr.add', { timeout: 5000 });
  assert.match(await page.locator('#context .diff-file-head').innerText(), /tool-created/);
  assert.match(await page.locator('#context .diff-table').innerText(), /createdByTool/);
  await shot('e2e-diff');
  await page.click('#context-close');
  await page.click('.changes-card [data-undo]');
  await page.waitForFunction(() => /0 changes/.test(document.querySelector('#status-changes')?.innerText || ''), null, { timeout: 8000 });
  assert.equal(existsSync(createdPath), false);
  assert.match(await page.locator('.changes-card').innerText(), /reverted/);
  pass(entry);

  entry = step('background terminal above the composer');
  await page.click('#new-task');
  await page.waitForSelector('#home:not(.is-hidden)', { timeout: 5000 });
  await page.fill('#home-composer .composer-input', 'start a server for me');
  await page.press('#home-composer .composer-input', 'Enter');
  // While the turn is streaming, background shells stay hidden above the composer
  // until the LLM finishes its turn.
  await page.waitForSelector('[data-thinking-panel] .tt', { timeout: 8000 });
  assert.equal(await page.locator('#background-bar:not(.is-hidden)').count(), 0, 'background bar stays hidden until the LLM turn finishes');
  await page.waitForSelector('.tool-card.done', { timeout: 10000 });
  await page.waitForSelector('#background-bar:not(.is-hidden) .bg-item', { timeout: 10000 });
  assert.match(await page.locator('#background-bar .bg-label').innerText(), /moved to the background/);
  assert.match(await page.locator('#background-bar .bg-kind').innerText(), /background/i);
  // A reported pid turns the chip into a stop action; an unknown process is
  // reported as already exited and the chip clears.
  await page.waitForSelector('#background-bar [data-bg-kill]', { timeout: 5000 });
  await page.click('#background-bar [data-bg-kill]');
  await page.waitForSelector('#background-bar', { state: 'hidden', timeout: 5000 });
  await Promise.race([
    sleeperExited,
    new Promise((_, reject) => setTimeout(() => reject(new Error('the background process was not terminated')), 5000))
  ]);
  pass(entry);

  entry = step('a task prompt does not set the goal by itself');
  await page.click('#new-task');
  await page.waitForSelector('#home:not(.is-hidden)', { timeout: 5000 });
  await page.fill('#home-composer .composer-input', 'start goal task');
  await page.press('#home-composer .composer-input', 'Enter');
  await page.waitForSelector('#task-view:not(.is-hidden)', { timeout: 8000 });
  await page.waitForFunction(() => !document.querySelector('#task-composer .send-btn')?.classList.contains('stop'), null, { timeout: 20000 });
  // The goal comes from the agent, not from copying the prompt into the bar.
  assert.equal(await page.locator('#goal-bar:not(.is-hidden)').count(), 0, 'the prompt is not the goal');
  pass(entry);

  entry = step('agent creates its own goal');
  await page.click('#new-task');
  await page.waitForSelector('#home:not(.is-hidden)', { timeout: 5000 });
  await page.fill('#home-composer .composer-input', 'Explain this project');
  await page.press('#home-composer .composer-input', 'Enter');
  await page.waitForSelector('#task-view:not(.is-hidden)', { timeout: 8000 });
  await page.waitForFunction(() => !document.querySelector('#task-view .message.assistant.streaming'), null, { timeout: 15000 });
  assert.equal(await page.locator('#goal-bar:not(.is-hidden)').count(), 0, 'a plain question does not create a goal');
  await page.fill('#task-composer .composer-input', 'how do I make a goal');
  await page.press('#task-composer .composer-input', 'Enter');
  await page.waitForSelector('#goal-bar:not(.is-hidden)', { timeout: 10000 });
  assert.match(await page.locator('#goal-objective').innerText(), /Agent-set objective/);
  await page.waitForFunction(() => !document.querySelector('#task-composer .send-btn')?.classList.contains('stop'), null, { timeout: 20000 });
  const agentGoal = await page.evaluate(async () => {
    const { sessions } = await window.qoder.sessions.list();
    const session = await window.qoder.sessions.get(sessions[0].id);
    return { objective: session.goal?.objective || null, phase: session.goal?.phase || null, rounds: session.goal?.roundsStarted ?? null };
  });
  assert.equal(agentGoal.objective, 'Agent-set objective');
  // The continuation round lets the agent complete the goal it created.
  assert.equal(agentGoal.phase, 'complete');
  assert.equal(agentGoal.rounds, 1);
  await page.waitForFunction(() => document.querySelector('#goal-bar')?.classList.contains('is-hidden'), null, { timeout: 5000 });
  pass(entry);

  entry = step('environment panel');
  await page.click('#context-toggle');
  await page.waitForSelector('.env-panel', { timeout: 5000 });
  const envText = await page.locator('.env-panel').innerText();
  assert.match(envText, /environment/i);
  assert.match(envText, /No changes/);
  assert.match(envText, /Commit or push/);
  assert.match(envText, /artifact/i);
  // Docker view: project-scoped list with actions.
  await page.click('#task-docker');
  await page.waitForSelector('.docker-panel', { timeout: 10000 });
  const dockerText = await page.locator('.docker-panel').innerText();
  assert.match(dockerText, /containers/i);
  assert.match(dockerText, /volumes/i);
  assert.match(dockerText, /No containers for this project/);
  await page.click('#context-close');
  await page.waitForSelector('#context', { state: 'hidden', timeout: 5000 });
  pass(entry);

  entry = step('project menu');
  await page.click('#project-chip');
  await page.waitForSelector('.popover .pm-row', { timeout: 5000 });
  const pmText = await page.locator('.popover').innerText();
  assert.match(pmText, /Add project script/);
  assert.match(pmText, /Initialize Git/);
  await page.click('.popover [data-pm="script"]');
  await page.waitForSelector('#script-name', { timeout: 5000 });
  await page.fill('#script-name', 'E2E script');
  await page.fill('#script-command', 'echo project-script-ok');
  await page.click('[data-script-save]');
  await page.waitForTimeout(400);
  await page.click('#project-chip');
  await page.waitForSelector('.popover [data-pm="run-script"]', { timeout: 5000 });
  assert.match(await page.locator('.popover').innerText(), /E2E script/);
  await page.click('.popover [data-pm="run-script"]');
  await page.waitForSelector('#terminal-panel:not(.is-hidden)', { timeout: 8000 });
  await page.waitForFunction(() => document.querySelector('#terminal-output')?.textContent.includes('project-script-ok'), null, { timeout: 10000 });
  await page.click('#terminal-close');
  pass(entry);

  entry = step('app menus toggle closed');
  await page.click('.menu-btn[data-menu="file"]');
  await page.waitForSelector('.popover', { timeout: 5000 });
  await page.click('.menu-btn[data-menu="file"]');
  await page.waitForSelector('.popover', { state: 'hidden', timeout: 5000 });
  // Another menu still opens normally afterwards.
  await page.click('.menu-btn[data-menu="help"]');
  await page.waitForSelector('.popover', { timeout: 5000 });
  await page.keyboard.press('Escape');
  pass(entry);

  entry = step('usage dashboard');
  await page.click('#status-meter');
  await page.waitForSelector('#usage-overlay:not(.is-hidden)', { timeout: 5000 });
  await page.waitForSelector('.usage-figure', { timeout: 30000 });
  assert.match(await page.locator('.usage-crumbs').innerText(), /Usage/i);
  assert.equal(await page.locator('#usage-range button').count(), 4);
  assert.equal(await page.locator('#usage-metric button').count(), 2);
  await page.click('#usage-metric [data-usage-metric="cost"]');
  assert.match(await page.locator('.usage-figure').innerText(), /^\$/);
  await page.click('#usage-metric [data-usage-metric="tokens"]');
  await page.click('#usage-range [data-usage-range="7"]');
  await page.waitForSelector('.usage-figure', { timeout: 30000 });
  await page.click('#usage-close');
  await page.waitForSelector('#usage-overlay', { state: 'hidden', timeout: 5000 });
  pass(entry);

  entry = step('terminal');
  await page.click('.menu-btn[data-menu="view"]');
  await page.click('.popover [data-menu-id="terminal"]');
  await page.waitForSelector('#terminal-panel:not(.is-hidden)', { timeout: 5000 });
  await page.waitForFunction(() => document.querySelector('#terminal-output')?.textContent.length > 0, null, { timeout: 6000 });
  await page.fill('#terminal-input', 'echo e2e-ok');
  await page.press('#terminal-input', 'Enter');
  await page.waitForFunction(() => document.querySelector('#terminal-output')?.textContent.includes('e2e-ok'), null, { timeout: 6000 });
  await page.click('#terminal-close');
  pass(entry);

  entry = step('command palette and quick open');
  await page.keyboard.press('Control+k');
  await page.waitForSelector('#palette:not(.is-hidden)', { timeout: 5000 });
  await page.fill('#palette-input', 'settings');
  await page.waitForFunction(() => document.querySelectorAll('#palette-results .palette-item').length > 0, null, { timeout: 5000 });
  await page.keyboard.press('Escape');
  await page.waitForSelector('#palette.is-hidden', { state: 'attached', timeout: 4000 });
  await page.keyboard.press('Control+p');
  await page.waitForSelector('.quick-open-modal', { timeout: 5000 });
  await page.fill('#quick-open-input', 'math');
  await page.waitForFunction(() => document.querySelectorAll('.quick-open-results [data-file]').length > 0, null, { timeout: 5000 });
  await page.keyboard.press('Escape');
  pass(entry);

  entry = step('automations create');
  await page.click('.dock [data-view="automations"]');
  await page.waitForSelector('#automations-panel:not(.is-hidden)', { timeout: 5000 });
  await page.click('#automation-new');
  await page.waitForSelector('#auto-name', { timeout: 5000 });
  await page.fill('#auto-name', 'E2E review');
  await page.fill('#auto-prompt', 'Review the current changes');
  await page.click('[data-auto-save]');
  await page.waitForSelector('.automation-item', { timeout: 8000 });
  assert.match(await page.locator('.automation-item').first().innerText(), /E2E review/);
  pass(entry);

  entry = step('notifications and task menu');
  await page.click('#btn-notifications');
  await page.waitForSelector('.popover-notifications, .popover', { timeout: 5000 });
  assert.ok((await page.locator('.popover').first().innerText()).length > 0);
  await page.keyboard.press('Escape');
  await page.click('.dock [data-view="tasks"]');
  await page.waitForSelector('#tasks-panel:not(.is-hidden)', { timeout: 5000 });
  // Right-click a project header opens the project menu.
  await page.click('#task-list .project-toggle', { button: 'right' });
  await page.waitForSelector('.popover .pm-row', { timeout: 5000 });
  await page.keyboard.press('Escape');
  // Pinning from the task menu moves the chat to Pinned; unpinning moves it back.
  await page.hover('#task-list .project-group .task-item');
  await page.click('#task-list .project-group .task-item .task-more');
  await page.waitForSelector('.popover [data-menu-id="pin"]', { timeout: 5000 });
  assert.match(await page.locator('.popover [data-menu-id="pin"]').innerText(), /Pin task/i);
  await page.click('.popover [data-menu-id="pin"]');
  await page.waitForFunction(() => document.querySelectorAll('#pinned-list .task-item').length === 1, null, { timeout: 5000 });
  assert.equal(await page.locator('.popover').count(), 0);
  await page.hover('#pinned-list .task-item');
  await page.click('#pinned-list .task-item .task-more');
  await page.waitForSelector('.popover [data-menu-id="pin"]', { timeout: 5000 });
  assert.match(await page.locator('.popover [data-menu-id="pin"]').innerText(), /Unpin task/i);
  await page.click('.popover [data-menu-id="pin"]');
  await page.waitForFunction(() => document.querySelectorAll('#pinned-list .task-item').length === 0, null, { timeout: 5000 });
  pass(entry);

  entry = step('theme toggle');
  const themeBefore = await page.evaluate(() => document.documentElement.dataset.theme);
  await page.click('.menu-btn[data-menu="view"]');
  await page.click('.popover [data-menu-id="theme"]');
  await page.waitForTimeout(400);
  const themeAfter = await page.evaluate(() => document.documentElement.dataset.theme);
  assert.notEqual(themeAfter, themeBefore);
  await page.click('.menu-btn[data-menu="view"]');
  await page.click('.popover [data-menu-id="theme"]');
  pass(entry);

  entry = step('project binding, per-project chat and zoom');
  secondProject = mkdtempSync(join(tmpdir(), 'qoder-second-'));
  writeFileSync(join(secondProject, 'marker.txt'), 'second project\n');
  const secondSession = await page.evaluate((root) => window.qoder.sessions.create({ title: 'second project chat', workspace: root }), secondProject);
  await page.waitForFunction(() => [...document.querySelectorAll('#task-list .task-item')].some((node) => node.textContent.includes('second project chat')), null, { timeout: 5000 });
  await page.click('[data-task-open="' + secondSession.id + '"]');
  await page.waitForFunction((name) => document.querySelector('#ws-name')?.textContent === name, basename(secondProject), { timeout: 5000 });
  assert.equal(await page.evaluate(() => window.qoder.workspace.info().then((info) => info.root)), secondProject);
  await page.fill('#task-composer .composer-input', 'where am i');
  await page.press('#task-composer .composer-input', 'Enter');
  await page.waitForFunction(() => !document.querySelector('#task-composer .send-btn')?.classList.contains('stop'), null, { timeout: 15000 });
  const toolOutput = await page.evaluate(async (id) => {
    const session = await window.qoder.sessions.get(id);
    const message = [...session.messages].reverse().find((entry) => entry.role === 'assistant');
    return (message?.toolCalls || []).map((tool) => String(tool.output || '')).join('\n');
  }, secondSession.id);
  assert.ok(toolOutput.includes('second project'), 'agent tools run in the chat project: ' + toolOutput.slice(0, 200));
  const zoomOf = () => app.evaluate(({ BrowserWindow }) => BrowserWindow.getAllWindows()[0].webContents.getZoomFactor());
  const zoomBefore = await zoomOf();
  await page.keyboard.press('Control+=');
  await page.waitForTimeout(300);
  assert.ok(await zoomOf() > zoomBefore, 'Ctrl+= zooms in');
  await page.keyboard.press('Control+-');
  await page.waitForTimeout(300);
  assert.equal(Math.round(await zoomOf() * 1000), Math.round(zoomBefore * 1000));
  await page.keyboard.press('Control+0');
  await page.waitForTimeout(200);
  pass(entry);

  entry = step('slash commands and compact');
  await page.click('#new-task');
  await page.waitForSelector('#home:not(.is-hidden)', { timeout: 5000 });
  await page.fill('#home-composer .composer-input', 'compact me first');
  await page.press('#home-composer .composer-input', 'Enter');
  await page.waitForSelector('#task-view:not(.is-hidden)', { timeout: 8000 });
  await page.waitForFunction(() => !document.querySelector('#task-composer .send-btn')?.classList.contains('stop'), null, { timeout: 15000 });
  for (const text of ['compact me second', 'compact me third']) {
    await page.fill('#task-composer .composer-input', text);
    await page.press('#task-composer .composer-input', 'Enter');
    await page.waitForFunction(() => !document.querySelector('#task-composer .send-btn')?.classList.contains('stop'), null, { timeout: 15000 });
  }
  await page.fill('#task-composer .composer-input', '/');
  await page.waitForSelector('#task-composer .slash-menu:not(.is-hidden)', { timeout: 5000 });
  assert.ok(await page.locator('#task-composer .slash-item').count() >= 10);
  await page.fill('#task-composer .composer-input', '/comp');
  await page.waitForFunction(() => [...document.querySelectorAll('#task-composer .slash-item')].some((node) => node.textContent.includes('/compact')), null, { timeout: 5000 });
  await page.press('#task-composer .composer-input', 'Enter');
  // Compaction now renders as a card in the thread with the summary it stored.
  await page.waitForFunction(() => {
    const card = document.querySelector('.thread .compaction-card');
    return Boolean(card && /Context compacted/.test(card.innerText) && document.querySelector('.thread .compaction-text')?.innerText.trim());
  }, null, { timeout: 15000 });
  const compactedCount = await page.evaluate(async () => {
    const list = await window.qoder.sessions.list();
    return list.sessions.find((session) => session.title.includes('compact me'))?.messageCount;
  });
  // The note plus the last exchange.
  assert.equal(compactedCount, 3);
  pass(entry);

  entry = step('resumes an interrupted goal after restart');
  await app.close().catch(() => {});
  const seeded = {
    sessions: [{
      id: 'resume-session',
      title: 'Resumed goal task',
      workspace: fixture,
      mode: 'agent',
      model: 'mock-model',
      createdAt: Date.now() - 60000,
      updatedAt: Date.now() - 60000,
      messages: [{ id: 'seed-user', role: 'user', content: 'finish the seeded task', createdAt: Date.now() - 60000 }],
      goal: {
        id: 'seed-goal', objective: 'Seeded objective', phase: 'active',
        maxRounds: 2, roundsStarted: 0, createdAt: Date.now() - 60000, updatedAt: Date.now() - 60000
      }
    }]
  };
  writeFileSync(join(userData, 'conversations.json'), JSON.stringify(seeded));
  app = await electron.launch({
    args: ['.', '--no-sandbox', '--user-data-dir=' + userData, '--workspace=' + fixture],
    cwd: root,
    env: { ...process.env, LAZYCODER_USER_DATA: userData, DISPLAY: process.env.DISPLAY || ':1' }
  });
  const resumedPage = await app.firstWindow();
  await resumedPage.waitForSelector('#shell.ready', { timeout: 15000 });
  let resumedState = null;
  for (let i = 0; i < 40; i += 1) {
    resumedState = await resumedPage.evaluate(async () => {
      const session = await window.qoder.sessions.get('resume-session');
      return {
        phase: session.goal?.phase || null,
        rounds: session.goal?.roundsStarted ?? null,
        goalRound: session.messages.some((message) => message.goalRound)
      };
    });
    if (resumedState.phase === 'complete') break;
    await resumedPage.waitForTimeout(500);
  }
  assert.equal(resumedState.phase, 'complete');
  assert.equal(resumedState.rounds, 1);
  assert.equal(resumedState.goalRound, true);
  pass(entry);

  entry = step('update popup');
  await app.close().catch(() => {});
  const http = await import('node:http');
  const manifestServer = (manifest) => {
    const server = http.createServer((_req, res) => {
      res.writeHead(200, { 'content-type': 'application/json' });
      res.end(JSON.stringify(manifest));
    });
    return new Promise((resolve) => server.listen(0, '127.0.0.1', () => resolve(server)));
  };
  const baseManifest = {
    version: '9.9.9', severity: 'normal', minSupportedVersion: '0.0.1',
    notes: '## What is new\n- A test note',
    // No Linux file: the popup is shown without downloading anything.
    platforms: { windows: [{ format: 'exe', variant: 'win11', url: 'https://example.invalid/lazy.exe' }] }
  };
  const launchWithUpdates = async (manifest) => {
    const server = await manifestServer(manifest);
    app = await electron.launch({
      args: ['.', '--no-sandbox', '--user-data-dir=' + userData, '--workspace=' + fixture],
      cwd: root,
      env: {
        ...process.env, LAZYCODER_USER_DATA: userData, DISPLAY: process.env.DISPLAY || ':1',
        LAZYCODER_UPDATE_URL: 'http://127.0.0.1:' + server.address().port + '/updates/manifest.json'
      }
    });
    const updatePage = await app.firstWindow();
    await updatePage.waitForSelector('#shell.ready', { timeout: 15000 });
    return { page: updatePage, server };
  };
  const normal = await launchWithUpdates(baseManifest);
  await normal.page.waitForSelector('#update-overlay:not(.is-hidden)', { timeout: 15000 });
  assert.match(await normal.page.locator('#update-notes').innerText(), /A test note/);
  assert.match(await normal.page.locator('#update-sub').innerText(), /9\.9\.9/);
  assert.equal(await normal.page.locator('#update-later').isVisible(), true);
  assert.match(await normal.page.locator('#update-severity').innerText(), /normal/i);
  // A normal update can be postponed.
  await normal.page.click('#update-later');
  await normal.page.waitForSelector('#update-overlay', { state: 'hidden', timeout: 5000 });
  normal.server.close();
  pass(entry);

  entry = step('critical update is forced');
  await app.close().catch(() => {});
  const critical = await launchWithUpdates({ ...baseManifest, severity: 'critical', notes: 'Security fix' });
  await critical.page.waitForSelector('#update-overlay:not(.is-hidden)', { timeout: 15000 });
  assert.equal(await critical.page.locator('#update-title').innerText(), 'Update required');
  assert.equal(await critical.page.locator('#update-later').isVisible(), false);
  assert.match(await critical.page.locator('#update-severity').innerText(), /critical/i);
  assert.ok(await critical.page.evaluate(() => document.querySelector('#update-overlay')?.classList.contains('forced')));
  assert.match(await critical.page.locator('#update-hint').innerText(), /critical update/i);
  critical.server.close();
  pass(entry);

  await shot('e2e-final');
} catch (error) {
  errors.push('[fatal] ' + (error.stack || error.message));
  try {
    const page = await app.firstWindow();
    const png = await app.evaluate(async ({ BrowserWindow }) => (await BrowserWindow.getAllWindows()[0].webContents.capturePage()).toPNG().toString('base64'));
    writeFileSync(join(outDir, 'e2e-failure.png'), Buffer.from(png, 'base64'));
  } catch {}
  throw error;
} finally {
  try { writeFileSync(mathPath, mathOriginal); } catch {}
  try { if (existsSync(createdPath)) rmSync(createdPath); } catch {}
  try { sleeper.kill('SIGKILL'); } catch {}
  if (app) await app.close().catch(() => {});
  await server.close();
  rmSync(userData, { recursive: true, force: true });
  rmSync(fixture, { recursive: true, force: true });
  if (secondProject) rmSync(secondProject, { recursive: true, force: true });
  console.log(JSON.stringify({ results, errors }, null, 2));
}