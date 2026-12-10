// Process-tree helpers for the background terminals shown above the composer.
// An engine reports the PID it sees; when it runs inside a bubblewrap PID
// namespace that is not a host PID, so it is resolved against the descendants
// of the CLI process before it may be stopped. /proc is injectable for tests.
import fs from 'node:fs';
import path from 'node:path';

/** Direct children of a pid, read from /proc. */
export function childPids(pid, procRoot = '/proc') {
  const children = [];
  let entries = [];
  try { entries = fs.readdirSync(procRoot); } catch { return children; }
  for (const name of entries) {
    if (!/^\d+$/.test(name)) continue;
    try {
      const stat = fs.readFileSync(procRoot + '/' + name + '/stat', 'utf8');
      // Fields after the parenthesized comm: state ppid ...
      const rest = stat.slice(stat.lastIndexOf(')') + 2).split(' ');
      if (Number(rest[1]) === pid) children.push(Number(name));
    } catch { /* process vanished */ }
  }
  return children;
}

/** A pid and all of its descendants. */
export function processTree(pid, procRoot = '/proc') {
  const seen = new Set();
  const queue = [Number(pid)];
  while (queue.length) {
    const current = queue.shift();
    if (!Number.isInteger(current) || current <= 0 || seen.has(current)) continue;
    seen.add(current);
    queue.push(...childPids(current, procRoot));
  }
  return seen;
}

/**
 * Host pid of a process an engine sees as `nsPid`, limited to the tree of
 * `rootPid` (the engine process the app spawned). Returns null when the
 * process is gone or not part of that tree.
 */
export function resolveNamespacePid(nsPid, rootPid, procRoot = '/proc') {
  const target = Number(nsPid);
  if (!Number.isInteger(target) || target <= 0) return null;
  for (const pid of processTree(rootPid, procRoot)) {
    if (pid === Number(rootPid)) continue;
    let status;
    try { status = fs.readFileSync(procRoot + '/' + pid + '/status', 'utf8'); } catch { continue; }
    const line = /^NSpid:\s*(.+)$/m.exec(status);
    if (!line) {
      // No namespace view: the pid the engine sees is the host pid.
      if (pid === target) return pid;
      continue;
    }
    const ids = line[1].trim().split(/\s+/).map(Number);
    if (ids[ids.length - 1] === target) return pid;
  }
  return null;
}

/**
 * Terminate a process and its descendants (SIGTERM, then SIGKILL). Only ids
 * that were resolved from an engine's own process tree are ever passed here.
 * Returns the pids that were signalled; an empty list means it already exited.
 */
export function stopProcessTree(pid, { procRoot = '/proc', kill = process.kill, schedule = setTimeout } = {}) {
  const target = Number(pid);
  if (!Number.isInteger(target) || target <= 1) throw new Error('Invalid process id');
  if (target === process.pid || target === process.ppid) throw new Error('Refusing to stop this process');
  const pids = [...processTree(target, procRoot)];
  if (!pids.length) return [];
  const signalled = [];
  // Children first so a dying parent cannot orphan a still-running server.
  for (const id of pids.reverse()) {
    try { kill(id, 'SIGTERM'); signalled.push(id); } catch { /* already gone */ }
  }
  if (!signalled.length) return [];
  schedule(() => {
    for (const id of signalled) { try { kill(id, 'SIGKILL'); } catch { /* exited */ } }
  }, 1200)?.unref?.();
  return signalled;
}

function within(root, target) {
  const base = path.resolve(root);
  const value = path.resolve(target);
  return value === base || value.startsWith(base + path.sep);
}

function readCmdline(pid, procRoot) {
  try { return fs.readFileSync(procRoot + '/' + pid + '/cmdline', 'utf8').split('\0').filter(Boolean).join(' '); }
  catch { return ''; }
}

function readCwd(pid, procRoot) {
  try { return fs.readlinkSync(procRoot + '/' + pid + '/cwd'); } catch { return ''; }
}

function innermostNsPid(pid, procRoot) {
  try {
    const line = /^NSpid:\s*(.+)$/m.exec(fs.readFileSync(procRoot + '/' + pid + '/status', 'utf8'));
    if (!line) return Number(pid);
    const ids = line[1].trim().split(/\s+/).map(Number);
    return ids[ids.length - 1];
  } catch { return null; }
}

const IGNORED_COMMAND_TOKENS = new Set(['2>&1', '1>&2', '/dev/null', 'true', 'false', 'echo', 'printf', 'grep', 'head', 'tail', 'sort', 'kill', 'pkill']);
const HARNESS_BINARY_RE = /(?:^|[\s/])(?:opencode|antigravity|agy|lazycoder|electron|bwrap)(?:\s|$)/i;

/** Meaningful words of a shell command, for matching a live process. */
export function commandTokens(command, workspaceRoot = '') {
  // Strip leading `cd <dir> &&` / `cd <dir>;` clauses so directory path names do not pose as command tokens.
  const stripped = String(command || '').replace(/^(?:cd\s+(?:'[^']*'|"[^"]*"|\S+)\s*(?:&&|;)\s*)+/i, '');
  const wsBase = workspaceRoot ? path.basename(path.resolve(workspaceRoot)).toLowerCase() : '';
  const tokens = stripped
    .split(/\s+/)
    .map((token) => token.replace(/^[('"\[]+|[)'"\];,]+$/g, ''))
    .filter((token) => !/^\d*>[>&]?\d*$/.test(token) && token !== '&&' && token !== '||')
    .map((token) => token.split('/').filter(Boolean).at(-1) || '')
    .filter((token) => {
      const lower = token.toLowerCase();
      return token.length >= 4 && !token.startsWith('-') && !/^[0-9.:]+$/.test(token)
        && !IGNORED_COMMAND_TOKENS.has(lower)
        && (!wsBase || lower !== wsBase);
    });
  return [...new Set(tokens)].slice(0, 8);
}

/**
 * Live host processes that belong to a background shell. Every candidate must
 * have its working directory inside the session's workspace, so a stop can
 * never reach another project. The engine's reported pid is matched first
 * directly and then through its namespace view; a command-token match is the
 * fallback for shells whose pid was reported from inside a sandbox.
 */
export function findBackgroundTargets({ pid, command, workspaceRoot }, procRoot = '/proc') {
  if (!workspaceRoot) return [];
  const reported = Number(pid) || null;
  const tokens = commandTokens(command, workspaceRoot).map((token) => token.toLowerCase());
  const targets = [];
  let entries = [];
  try { entries = fs.readdirSync(procRoot); } catch { return targets; }
  for (const name of entries) {
    if (!/^\d+$/.test(name)) continue;
    const hostPid = Number(name);
    if (hostPid <= 1 || hostPid === process.pid || hostPid === process.ppid) continue;
    const cwd = readCwd(hostPid, procRoot);
    if (!cwd || !within(workspaceRoot, cwd)) continue;
    const cmdline = readCmdline(hostPid, procRoot).toLowerCase();
    if (!cmdline) continue;
    const direct = reported !== null && hostPid === reported;
    const inNamespace = reported !== null && innermostNsPid(hostPid, procRoot) === reported;
    const isHarness = HARNESS_BINARY_RE.test(cmdline);
    const matchedTokens = !isHarness && tokens.length >= 2
      ? tokens.filter((token) => cmdline.includes(token)).length
      : 0;
    if (direct || inNamespace || matchedTokens >= 2) targets.push(hostPid);
  }
  return targets;
}

/**
 * Stop the processes behind one background terminal chip: resolve the targets,
 * then terminate their trees. Returns the signalled pids (empty when gone).
 */
export function stopBackgroundCommand(target, { procRoot = '/proc', kill = process.kill, schedule = setTimeout } = {}) {
  const pids = new Set();
  const resolved = findBackgroundTargets({
    pid: target?.pid,
    command: target?.command,
    workspaceRoot: target?.workspaceRoot || target?.workspace
  }, procRoot);
  for (const targetPid of resolved) {
    for (const id of processTree(targetPid, procRoot)) pids.add(id);
  }
  pids.delete(process.pid);
  pids.delete(process.ppid);
  pids.delete(1);
  if (!pids.size) return [];
  const ordered = [...pids].sort((a, b) => b - a);
  const signalled = [];
  for (const id of ordered) {
    try { kill(id, 'SIGTERM'); signalled.push(id); } catch { /* already gone */ }
  }
  if (!signalled.length) return [];
  schedule(() => {
    for (const id of signalled) { try { kill(id, 'SIGKILL'); } catch { /* exited */ } }
  }, 1200)?.unref?.();
  return signalled;
}
