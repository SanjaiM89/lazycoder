import { _electron as electron } from 'playwright-core';
const root = '/home/sanjaim/Desktop/Projects/quoder_rev/qoder-rebuild';
const env = { ...process.env, DISPLAY: ':1' };
delete env.ELECTRON_RUN_AS_NODE;
const app = await electron.launch({
  executablePath: root + '/node_modules/electron/dist/electron',
  args: ['.', '--no-sandbox', '--workspace=/tmp/qoder-fixture'],
  cwd: root,
  env: { ...env, LAZYCODER_USER_DATA: '/tmp/qoder-probe-userdata' }
});
const page = await app.firstWindow();
const errors = [];
page.on('pageerror', (e) => errors.push('pageerror: ' + e.message));
page.on('console', (m) => { if (m.type() === 'error') errors.push('console: ' + m.text()); });
await page.waitForTimeout(3000);
console.log('title:', await page.title());
console.log('workspace:', await page.textContent('#workspace-name'));
console.log('sessions:', await page.locator('#chat-list .session').count());
console.log('tree nodes:', await page.locator('#tree .tree-node').count());
console.log('errors:', JSON.stringify(errors));
await page.screenshot({ path: '/tmp/qoder-shot1.png' });
await app.close();
