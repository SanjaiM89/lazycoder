import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { AttachmentStore } from '../../src/main/services/attachments.js';

const dir = () => fs.mkdtempSync(path.join(os.tmpdir(), 'qoder-attach-'));

test('saves text and image attachments as real files with unique names', async () => {
  const store = new AttachmentStore(dir());
  const textPath = await store.save('session-1', { name: 'pasted-text.txt', type: 'text/plain', text: 'hello world' });
  assert.equal(fs.readFileSync(textPath, 'utf8'), 'hello world');
  const dataUrl = 'data:image/png;base64,' + Buffer.from('pixels').toString('base64');
  const imagePath = await store.save('session-1', { name: 'shot.png', type: 'image/png', dataUrl });
  assert.equal(fs.readFileSync(imagePath, 'utf8'), 'pixels');
  const second = await store.save('session-1', { name: 'shot.png', type: 'image/png', dataUrl });
  assert.notEqual(second, imagePath);
  assert.equal(await store.save('session-1', { name: 'empty.txt', type: 'text/plain' }), null);
});

test('keeps sessions apart and prunes old directories', async () => {
  const root = dir();
  const store = new AttachmentStore(root);
  const oldPath = await store.save('old-session', { name: 'a.txt', text: 'a' });
  await store.save('fresh-session', { name: 'b.txt', text: 'b' });
  assert.ok(oldPath.includes(path.join(root, 'old-session')));
  const past = new Date(Date.now() - 8 * 24 * 60 * 60 * 1000);
  fs.utimesSync(path.join(root, 'old-session'), past, past);
  assert.equal(await store.prune(), 1);
  assert.equal(fs.existsSync(path.join(root, 'old-session')), false);
  assert.equal(fs.existsSync(path.join(root, 'fresh-session')), true);
  await store.remove('fresh-session');
  assert.equal(fs.existsSync(path.join(root, 'fresh-session')), false);
});
