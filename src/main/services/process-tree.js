// Process-tree helpers for the background terminals shown above the composer.
// An engine reports the PID it sees; when it runs inside a bubblewrap PID
// namespace that is not a host PID, so it is resolved against the descendants
// of the CLI process before it may be stopped. /proc is injectable for tests.
import fs from 'node:fs';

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
