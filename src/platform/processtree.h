// Process-tree helpers for the background bar above the composer, ported
// from the Electron services/process-tree.js: an engine reports the PID it
// sees, which inside a bubblewrap PID namespace is not a host PID, so it is
// resolved against the descendants of the CLI process before being stopped.
#pragma once

#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

namespace lazycoder::processtree {

// Direct children of a pid, read from /proc.
QVector<int> childPids(int pid);

// A pid and all of its descendants, root first (breadth-first order).
QVector<int> processTree(int pid);

// Host pid of a process an engine sees as nsPid, limited to the tree of
// rootPid. Returns -1 when gone or not part of that tree.
int resolveNamespacePid(int nsPid, int rootPid);

// Meaningful words of a shell command, for matching a live process.
QStringList commandTokens(const QString &command, const QString &workspaceRoot);

// Live host processes that belong to a background shell. Every candidate
// must have its working directory inside the workspace root.
QVector<int> findBackgroundTargets(int pid, const QString &command, const QString &workspaceRoot);

// Terminate a process and its descendants (SIGTERM, then SIGKILL after
// 1200ms). Returns the pids that were signalled; empty means already gone.
QVector<int> stopProcessTree(int pid);

// Stop the processes behind one background chip: resolve the targets, then
// terminate their trees. Returns the signalled pids (empty when gone).
QVector<int> stopBackgroundCommand(int pid, const QString &command, const QString &workspaceRoot);

} // namespace lazycoder::processtree
