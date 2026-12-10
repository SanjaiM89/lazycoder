import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { childPids, processTree, resolveNamespacePid, stopProcessTree, findBackgroundTargets, stopBackgroundCommand, commandTokens } from '../../src/main/services/process-tree.js';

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

// /proc with working directories and command lines, for the stop resolution.
function fakeLiveProc(workspace) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'proc-live-'));
  const stat = (pid, ppid) => {
    fs.mkdirSync(path.join(root, String(pid)), { recursive: true });
    fs.writeFileSync(path.join(root, String(pid), 'stat'), pid + ' (p) S ' + ppid + ' ' + pid + ' ' + pid + ' 0 -1');
  };
  stat(100, 1); stat(200, 100); stat(400, 200); stat(300, 1); stat(500, 300);
  fs.symlinkSync(workspace, path.join(root, '200', 'cwd'));
  fs.symlinkSync(workspace, path.join(root, '400', 'cwd'));
  fs.symlinkSync(workspace, path.join(root, '500', 'cwd'));
  fs.symlinkSync('/tmp/other-project', path.join(root, '300', 'cwd'));
  fs.writeFileSync(path.join(root, '200', 'cmdline'), Buffer.from('npm\0run\0dev\0'));
  fs.writeFileSync(path.join(root, '400', 'cmdline'), Buffer.from('node\0/vite/bin/vite.js\0'));
  fs.writeFileSync(path.join(root, '500', 'cmdline'), Buffer.from('.venv/bin/uvicorn\0main:app\0'));
  fs.writeFileSync(path.join(root, '300', 'cmdline'), Buffer.from('npm\0run\0dev\0'));
  fs.writeFileSync(path.join(root, '400', 'status'), 'NSpid:\t400 7\n');
  return root;
}

test('finds background processes by reported pid, namespace pid or command', () => {
  const workspace = fs.mkdtempSync(path.join(os.tmpdir(), 'ws-'));
  const proc = fakeLiveProc(workspace);
  // Direct host pid.
  assert.deepEqual(findBackgroundTargets({ pid: 200, command: 'npm run dev', workspaceRoot: workspace }, proc), [200]);
  // Namespace pid (vite sees 7, the host pid is 400).
  assert.deepEqual(findBackgroundTargets({ pid: 7, command: 'whatever', workspaceRoot: workspace }, proc), [400]);
  // Token fallback: the uvicorn process matches two command words.
  assert.deepEqual(findBackgroundTargets({ pid: 999999, command: '.venv/bin/uvicorn main:app --host 0.0.0.0', workspaceRoot: workspace }, proc), [500]);
  // A process outside the workspace is never a target, whatever its command.
  assert.deepEqual(findBackgroundTargets({ pid: 300, command: 'npm run dev', workspaceRoot: workspace }, proc), []);
  assert.deepEqual(findBackgroundTargets({ pid: 200, command: 'npm run dev', workspaceRoot: '' }, proc), []);
  assert.deepEqual(commandTokens('.venv/bin/uvicorn main:app --host 0.0.0.0'), ['uvicorn', 'main:app']);
});

test('stopBackgroundCommand terminates the resolved trees', () => {
  const workspace = fs.mkdtempSync(path.join(os.tmpdir(), 'ws-'));
  const proc = fakeLiveProc(workspace);
  const killed = [];
  let escalate = null;
  const signalled = stopBackgroundCommand({ pid: 400, command: 'vite', workspaceRoot: workspace }, {
    procRoot: proc,
    kill: (pid, sig) => { killed.push(pid + ':' + sig); },
    schedule: (fn) => { escalate = fn; return { unref() {} }; }
  });
  assert.deepEqual(signalled.sort((a, b) => a - b), [400]);
  // The IPC target names the folder `workspace`; both spellings resolve.
  assert.deepEqual(stopBackgroundCommand({ pid: 400, command: 'vite', workspace }, { procRoot: proc, kill: () => {}, schedule: () => ({ unref() {} }) }), [400]);
  escalate();
  assert.deepEqual(killed, ['400:SIGTERM', '400:SIGKILL']);
  // Nothing matches: nothing is killed.
  assert.deepEqual(stopBackgroundCommand({ pid: 123456, command: 'unknown', workspaceRoot: workspace }, { procRoot: proc, kill: () => { throw new Error('ESRCH'); } }), []);
});

test('commandTokens strips cd prefix, redirections, workspace name, and never matches harness binaries by token', () => {
  const ws = fs.mkdtempSync(path.join(os.tmpdir(), 'telegram_stream-'));
  const base = path.basename(ws);
  const proc = fakeLiveProc(ws);
  fs.mkdirSync(path.join(proc, '700'), { recursive: true });
  fs.writeFileSync(path.join(proc, '700', 'stat'), '700 (opencode) S 1 700 700 0 -1');
  fs.symlinkSync(ws, path.join(proc, '700', 'cwd'));
  fs.writeFileSync(path.join(proc, '700', 'cmdline'), Buffer.from('opencode\0acp\0--dir\0' + ws + '\0uvicorn\0main:app\0'));

  assert.deepEqual(
    commandTokens(`cd ${ws} && grep -n "describe" test/stream.test.mjs 2>&1 | tail -40`, ws),
    ['describe', 'stream.test.mjs']
  );
  assert.deepEqual(
    findBackgroundTargets({ pid: null, command: `cd ${ws} && uvicorn main:app`, workspaceRoot: ws }, proc),
    [500]
  );
  assert.deepEqual(
    findBackgroundTargets({ pid: null, command: `cd ${ws} && ${base} test`, workspaceRoot: ws }, proc),
    []
  );
});
