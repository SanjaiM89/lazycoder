import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { childPids, processTree, resolveNamespacePid, stopProcessTree } from '../../src/main/services/process-tree.js';

// A fake /proc with the tree 100 -> {200 -> 400, 300}.
function fakeProc() {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'proc-'));
  const stat = (pid, ppid, comm = 'proc') => {
    fs.mkdirSync(path.join(root, String(pid)), { recursive: true });
    fs.writeFileSync(path.join(root, String(pid), 'stat'), pid + ' (' + comm + ') S ' + ppid + ' ' + pid + ' ' + pid + ' 0 -1');
  };
  stat(100, 1, 'bwrap');
  stat(200, 100, 'opencode');
  stat(400, 200, 'vite');
  stat(300, 100, 'other');
  fs.writeFileSync(path.join(root, '400', 'status'), 'Name:\tvite\nNSpid:\t400 7\n');
  fs.writeFileSync(path.join(root, '200', 'status'), 'Name:\topencode\nNSpid:\t200 1\n');
  return root;
}

test('processTree walks every descendant', () => {
  const proc = fakeProc();
  assert.deepEqual(childPids(100, proc).sort(), [200, 300]);
  assert.deepEqual([...processTree(100, proc)].sort((a, b) => a - b), [100, 200, 300, 400]);
  assert.deepEqual([...processTree(999, proc)], [999]);
});

test('resolveNamespacePid maps the engine PID to the host PID within its tree', () => {
  const proc = fakeProc();
  // vite sees itself as PID 7 inside the sandbox; the host pid is 400.
  assert.equal(resolveNamespacePid(7, 100, proc), 400);
  assert.equal(resolveNamespacePid(1, 100, proc), 200);
  // Unknown namespace pid or a tree that does not contain it.
  assert.equal(resolveNamespacePid(42, 100, proc), null);
  assert.equal(resolveNamespacePid(7, 300, proc), null);
  assert.equal(resolveNamespacePid('nope', 100, proc), null);
});

test('resolveNamespacePid falls back to the host pid without a namespace view', () => {
  const proc = fakeProc();
  fs.writeFileSync(path.join(proc, '300', 'status'), 'Name:\tother\n');
  assert.equal(resolveNamespacePid(300, 100, proc), 300);
});

test('stopProcessTree signals the tree children first and escalates', () => {
  const proc = fakeProc();
  const killed = [];
  let escalate = null;
  const signalled = stopProcessTree(100, {
    procRoot: proc,
    kill: (pid, sig) => { killed.push(pid + ':' + sig); },
    schedule: (fn) => { escalate = fn; return { unref() {} }; }
  });
  assert.deepEqual(signalled.sort((a, b) => a - b), [100, 200, 300, 400]);
  // Deepest process is signalled before its parent.
  assert.ok(killed.indexOf('400:SIGTERM') < killed.indexOf('200:SIGTERM'));
  assert.ok(killed.indexOf('200:SIGTERM') < killed.indexOf('100:SIGTERM'));
  escalate();
  assert.equal(killed.filter((entry) => entry.endsWith(':SIGKILL')).length, 4);
});

test('stopProcessTree refuses unsafe targets and reports dead ones', () => {
  const proc = fakeProc();
  assert.throws(() => stopProcessTree(1, { procRoot: proc }), /Invalid/);
  assert.throws(() => stopProcessTree(process.pid, { procRoot: proc }), /Refusing/);
  const none = stopProcessTree(999, { procRoot: proc, kill: () => { throw new Error('ESRCH'); } });
  assert.deepEqual(none, []);
});
