// On-demand Docker sandbox for per-user code execution.
//
// Each run creates a fresh container (`docker run --rm`) with no network,
// CPU/memory/pid limits, a read-only root filesystem and only the user's
// own workspace folder mounted at /workspace. The container is removed when
// the command ends, so no sandbox exists while it is not used.
#pragma once

#include <QHash>
#include <QString>
#include <QStringList>

namespace lcweb {

struct SandboxResult {
  bool ok = false;
  int exitCode = -1;
  QString output;     // combined stdout + stderr
  QString error;      // setup error (docker missing, image missing, timeout…)
  QStringList files;  // relative paths now in the user's sandbox workspace
};

class DockerSandbox {
public:
  static QString imageName();
  static bool dockerAvailable(QString *error = nullptr);
  static bool imagePresent(QString *error = nullptr);
  // Per-user workspace folder on the host, mounted at /workspace.
  static QString workspaceForUser(const QString &userId);
  // Writes python/python3 wrapper scripts that route into the sandbox and
  // returns the PATH value to give to the OpenCode CLI.
  static QString shimPath(const QString &workspaceDir);
  // Runs Python code inside a fresh, ephemeral sandbox container.
  static SandboxResult runPython(const QString &userId, const QString &code, int timeoutSec);
  // Runs an arbitrary command inside the sandbox (e.g. shell tools).
  static SandboxResult runCommand(const QString &userId, const QStringList &command, int timeoutSec);
  static QStringList listWorkspaceFiles(const QString &workspaceDir);
};

} // namespace lcweb
