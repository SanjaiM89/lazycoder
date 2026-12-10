// Project sandbox, modelled on DeepSeek Harness's bubblewrap runner: the agent
// process sees the host read-only, gets its own workspace writable, and every
// other known project root is masked with an empty tmpfs. A confused or
// resumed agent therefore cannot read or modify another project.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

function isDir(target) {
  try { return fs.statSync(target).isDirectory(); } catch { return false; }
}

function canonicalPath(target) {
  const resolved = path.resolve(String(target));
  try { return fs.realpathSync.native(resolved); } catch { return resolved; }
}

export function findBwrap() {
  const explicit = process.env.BWRAP_PATH;
  if (explicit && fs.existsSync(explicit)) return explicit;
  for (const dir of String(process.env.PATH || '').split(path.delimiter)) {
    if (!dir) continue;
    const candidate = path.join(dir, 'bwrap');
    try { fs.accessSync(candidate, fs.constants.X_OK); return candidate; } catch { /* keep looking */ }
  }
  return null;
}

/**
 * Decide what the sandbox mounts: the workspace is writable, extra state
 * directories (engine config/cache) are writable too, and every other known
 * project root is hidden - except roots that contain or sit inside the
 * workspace, which cannot be masked without masking the workspace itself.
 * Exported for unit tests.
 */
export function sandboxPlan({ root, otherRoots = [], writableRoots = [] }) {
  const current = canonicalPath(root);
  const candidates = [...new Set(otherRoots.map((entry) => canonicalPath(entry)))]
    .filter((entry) => entry !== current && isDir(entry))
    .sort((a, b) => a.length - b.length);
  const hide = [];
  for (const candidate of candidates) {
    if (current.startsWith(candidate + path.sep)) continue;
    if (candidate.startsWith(current + path.sep)) continue;
    // Masking a parent already covers its children; a nested mask would fail
    // because the path no longer exists in the sandbox.
    if (hide.some((kept) => candidate === kept || candidate.startsWith(kept + path.sep))) continue;
    hide.push(candidate);
  }
  const writable = [...new Set([current, ...writableRoots.map((entry) => canonicalPath(entry))])]
    .filter((entry) => entry === current || isDir(entry));
  return { root: current, hide, writable };
}

/** Bubblewrap argv prefix (everything before the sandboxed command). */
export function bwrapArgs(plan, { privateTmp = false } = {}) {
  const args = ['--ro-bind', '/', '/', '--dev', '/dev', '--unshare-pid', '--proc', '/proc', '--die-with-parent'];
  if (privateTmp) args.push('--tmpfs', '/tmp');
  for (const dir of plan.writable) args.push('--bind', dir, dir);
  for (const dir of plan.hide) args.push('--tmpfs', dir);
  args.push('--chdir', plan.root, '--');
  return args;
}

/**
 * Wrap a command in the project sandbox. Returns the original command when
 * bubblewrap is unavailable or sandboxing is disabled, so callers can always
 * spawn the result.
 */
export function sandboxCommand(command, args, plan, { enabled = true, privateTmp = false } = {}) {
  const bwrap = enabled ? findBwrap() : null;
  if (!bwrap || !plan) return { command, args, sandboxed: false, env: {} };
  return {
    command: bwrap,
    args: [...bwrapArgs(plan, { privateTmp }), command, ...args],
    sandboxed: true,
    env: privateTmp ? { TMPDIR: '/tmp', TMP: '/tmp', TEMP: '/tmp' } : {}
  };
}

/** Home-relative state directories an engine needs to keep writing. */
export function engineWritableRoots(engine) {
  const home = os.homedir();
  if (engine === 'antigravity') return [path.join(home, '.gemini'), path.join(home, '.cache')];
  return [
    path.join(home, '.local', 'share', 'opencode'),
    path.join(home, '.cache', 'opencode'),
    path.join(home, '.config', 'opencode')
  ];
}
