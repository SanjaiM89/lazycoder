import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { sandboxPlan, bwrapArgs, sandboxCommand } from '../../src/main/services/sandbox.js';

function tempTree() {
  const base = fs.mkdtempSync(path.join(os.tmpdir(), 'sandbox-test-'));
  const projectA = path.join(base, 'project-a');
  const projectB = path.join(base, 'project-b');
  const nested = path.join(projectA, 'nested');
  for (const dir of [projectA, projectB, nested]) fs.mkdirSync(dir, { recursive: true });
  return { base, projectA, projectB, nested };
}

test('hides other project roots but keeps the workspace writable', () => {
  const { projectA, projectB } = tempTree();
  const plan = sandboxPlan({ root: projectA, otherRoots: [projectB, projectA] });
  assert.equal(plan.root, projectA);
  assert.deepEqual(plan.hide, [projectB]);
  assert.equal(plan.writable[0], projectA);
});

test('never masks a project that contains the workspace', () => {
  const { projectA, nested } = tempTree();
  const plan = sandboxPlan({ root: nested, otherRoots: [projectA] });
  assert.deepEqual(plan.hide, []);
});

test('nested project roots collapse to the top-most mask', () => {
  const { projectA, nested, projectB } = tempTree();
  const plan = sandboxPlan({ root: projectB, otherRoots: [nested, projectA] });
  assert.deepEqual(plan.hide, [projectA]);
});

test('bwrap args bind writable roots and mask hidden ones before chdir', () => {
  const plan = { root: '/ws', hide: ['/other'], writable: ['/ws', '/state'] };
  const args = bwrapArgs(plan, { privateTmp: true });
  assert.deepEqual(args.slice(0, 3), ['--ro-bind', '/', '/']);
  const text = args.join(' ');
  assert.match(text, /--bind \/ws \/ws/);
  assert.match(text, /--bind \/state \/state/);
  assert.match(text, /--tmpfs \/other/);
  assert.match(text, /--tmpfs \/tmp/);
  assert.equal(args.at(-3), '--chdir');
  assert.equal(args.at(-2), '/ws');
  assert.equal(args.at(-1), '--');
});

test('sandboxCommand is a no-op when disabled and pins temp vars to /tmp with privateTmp', () => {
  const result = sandboxCommand('opencode', ['run', 'hi'], { root: '/ws', hide: [], writable: ['/ws'] }, { enabled: false, privateTmp: true });
  assert.equal(result.command, 'opencode');
  assert.deepEqual(result.args, ['run', 'hi']);
  assert.equal(result.sandboxed, false);
  assert.deepEqual(result.env, {});

  const wrapped = sandboxCommand('opencode', ['run', 'hi'], { root: '/ws', hide: [], writable: ['/ws'] }, { enabled: true, privateTmp: true });
  if (wrapped.sandboxed) {
    assert.deepEqual(wrapped.env, { TMPDIR: '/tmp', TMP: '/tmp', TEMP: '/tmp' });
  }
});

test('sandboxPlan canonicalizes symlinks so aliased workspace and otherRoots resolve cleanly', () => {
  const { base, projectA, projectB } = tempTree();
  const linkA = path.join(base, 'alias-a');
  const linkB = path.join(base, 'alias-b');
  fs.symlinkSync(projectA, linkA);
  fs.symlinkSync(projectB, linkB);
  const plan = sandboxPlan({ root: linkA, otherRoots: [projectA, linkB] });
  assert.equal(plan.root, fs.realpathSync.native(projectA));
  assert.deepEqual(plan.hide, [fs.realpathSync.native(projectB)]);
});
