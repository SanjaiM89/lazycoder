#include "dockersandbox.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QUuid>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace lcweb {

namespace {

QString safeUser(const QString &userId)
{
  QString id = userId.trimmed();
  if (id.isEmpty()) id = QStringLiteral("local");
  QString out;
  for (const QChar ch : id) {
    if (ch.isLetterOrNumber() || ch == QLatin1Char('-') || ch == QLatin1Char('_')
        || ch == QLatin1Char('.'))
      out += ch;
    else
      out += QLatin1Char('_');
  }
  out = out.left(80);
  // "." and ".." (or any leading dot) must never become path components:
  // workspaceForUser() appends this to the sandbox root, so ".." would
  // mount the root's parent as /workspace instead of a per-user folder.
  if (out.startsWith(QLatin1Char('.'))) out = QStringLiteral("u") + out;
  return out.isEmpty() ? QStringLiteral("local") : out;
}

int hostUid()
{
#ifdef Q_OS_UNIX
  return int(getuid());
#else
  return 1000;
#endif
}

int hostGid()
{
#ifdef Q_OS_UNIX
  return int(getgid());
#else
  return 1000;
#endif
}

QString dockerProgram()
{
  const QString configured = qEnvironmentVariable("LAZYCODER_SANDBOX_DOCKER").trimmed();
  if (!configured.isEmpty()) return configured;
  const QString found = QStandardPaths::findExecutable(QStringLiteral("docker"));
  return found.isEmpty() ? QStringLiteral("docker") : found;
}

QString uniqueName()
{
  return QStringLiteral("lc-sandbox-")
      + QUuid::createUuid().toString(QUuid::WithoutBraces).left(12);
}

QStringList sandboxDockerArgs(const QString &workspaceDir, const QString &containerName,
                              bool interactive = false)
{
  QStringList args;
  args << QStringLiteral("run") << QStringLiteral("--rm");
  if (interactive) args << QStringLiteral("-i");
  args << QStringLiteral("--name") << containerName
       << QStringLiteral("--network") << QStringLiteral("none")
       << QStringLiteral("--memory") << QStringLiteral("512m")
       << QStringLiteral("--memory-swap") << QStringLiteral("512m")
       << QStringLiteral("--cpus") << QStringLiteral("1")
       << QStringLiteral("--pids-limit") << QStringLiteral("128")
       << QStringLiteral("--read-only")
       << QStringLiteral("--tmpfs") << QStringLiteral("/tmp:rw,nosuid,size=64m")
       << QStringLiteral("--cap-drop") << QStringLiteral("ALL")
       << QStringLiteral("--security-opt") << QStringLiteral("no-new-privileges")
       << QStringLiteral("--user") << QStringLiteral("%1:%2").arg(hostUid()).arg(hostGid())
       << QStringLiteral("-e") << QStringLiteral("HOME=/tmp")
       << QStringLiteral("-e") << QStringLiteral("PYTHONDONTWRITEBYTECODE=1")
       << QStringLiteral("-e") << QStringLiteral("MPLCONFIGDIR=/tmp/matplotlib")
       << QStringLiteral("-v") << (workspaceDir + QStringLiteral(":/workspace"))
       << QStringLiteral("-w") << QStringLiteral("/workspace")
       << DockerSandbox::imageName();
  return args;
}

// Kills a container if it is still running (timeout path).
void forceRemove(const QString &containerName)
{
  QProcess kill;
  kill.start(dockerProgram(), {QStringLiteral("rm"), QStringLiteral("-f"), containerName});
  kill.waitForFinished(5000);
}

} // namespace

QString DockerSandbox::imageName()
{
  const QString configured = qEnvironmentVariable("LAZYCODER_SANDBOX_IMAGE").trimmed();
  return configured.isEmpty() ? QStringLiteral("lazycoder-sandbox:latest") : configured;
}

bool DockerSandbox::dockerAvailable(QString *error)
{
  if (QStandardPaths::findExecutable(dockerProgram()).isEmpty()) {
    if (error) *error = QStringLiteral("docker CLI is not installed");
    return false;
  }
  QProcess probe;
  probe.start(dockerProgram(), {QStringLiteral("info"), QStringLiteral("--format"), QStringLiteral("{{.ServerVersion}}")});
  if (!probe.waitForFinished(8000) || probe.exitCode() != 0) {
    if (error) *error = QStringLiteral("Docker daemon is not reachable");
    return false;
  }
  return true;
}

bool DockerSandbox::imagePresent(QString *error)
{
  QProcess inspect;
  inspect.start(dockerProgram(), {QStringLiteral("image"), QStringLiteral("inspect"), imageName()});
  if (!inspect.waitForFinished(8000) || inspect.exitCode() != 0) {
    if (error)
      *error = QStringLiteral("sandbox image %1 is missing; build it once with: docker build -t %1 web/sandbox")
                   .arg(imageName());
    return false;
  }
  return true;
}

QString DockerSandbox::workspaceForUser(const QString &userId)
{
  QString root = qEnvironmentVariable("LAZYCODER_WEB_SANDBOX_ROOT").trimmed();
  if (root.isEmpty()) {
    QString workspace = qEnvironmentVariable("LAZYCODER_WEB_WORKSPACE").trimmed();
    if (workspace.isEmpty()) workspace = QDir::currentPath() + QStringLiteral("/lazycoder-workspace");
    root = workspace + QStringLiteral("/sandbox");
  }
  const QString rootAbs = QDir(root).absolutePath();
  QString dir = rootAbs + QLatin1Char('/') + safeUser(userId);
  // Defence in depth: the per-user folder must stay under the sandbox root.
  if (!QDir(dir).absolutePath().startsWith(rootAbs + QLatin1Char('/')))
    dir = rootAbs + QStringLiteral("/local");
  QDir().mkpath(dir);
  return dir;
}

QString DockerSandbox::shimPath(const QString &workspaceDir)
{
  const QString binDir = workspaceDir + QStringLiteral("/.sandbox-bin");
  QDir().mkpath(binDir);
  const QString image = imageName();
  const QString script = QStringLiteral(
      "#!/bin/sh\n"
      "# Run Python inside the LazyCoder Docker sandbox (created per run, removed after).\n"
      "exec %4 run --rm --network none --memory 512m --memory-swap 512m --cpus 1 \\\n"
      "  --pids-limit 128 --read-only --tmpfs /tmp:rw,nosuid,size=64m \\\n"
      "  --cap-drop ALL --security-opt no-new-privileges \\\n"
      "  --user %1:%2 -e HOME=/tmp -e PYTHONDONTWRITEBYTECODE=1 -e MPLCONFIGDIR=/tmp/matplotlib \\\n"
      "  -v \"$(pwd):/workspace\" -w /workspace %3 python3 \"$@\"\n")
      .arg(hostUid())
      .arg(hostGid())
      .arg(QStringLiteral("'") + image + QStringLiteral("'"))
      .arg(QStringLiteral("'") + dockerProgram() + QStringLiteral("'"));
  for (const QString &name : {QStringLiteral("python3"), QStringLiteral("python")}) {
    const QString path = binDir + QLatin1Char('/') + name;
    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      file.write(script.toUtf8());
      file.close();
      file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner
                          | QFileDevice::ExeOwner | QFileDevice::ReadGroup
                          | QFileDevice::ExeGroup | QFileDevice::ReadOther | QFileDevice::ExeOther);
    }
  }
  return binDir;
}

QStringList DockerSandbox::listWorkspaceFiles(const QString &workspaceDir)
{
  QStringList files;
  QDir root(workspaceDir);
  const QFileInfoList entries = root.entryInfoList(
      QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  for (const QFileInfo &info : entries) {
    if (info.fileName().startsWith(QLatin1Char('.'))) continue;
    if (info.isFile()) {
      files << info.fileName();
    } else if (info.isDir()) {
      QDir sub(info.absoluteFilePath());
      for (const QFileInfo &child : sub.entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name)) {
        if (child.fileName().startsWith(QLatin1Char('.'))) continue;
        files << info.fileName() + QLatin1Char('/') + child.fileName();
      }
    }
  }
  files.sort();
  return files;
}

SandboxResult DockerSandbox::runCommand(const QString &userId, const QStringList &command,
                                        int timeoutSec)
{
  SandboxResult result;
  QString error;
  if (!dockerAvailable(&error) || !imagePresent(&error)) {
    result.error = error;
    result.output = error;
    return result;
  }
  if (command.isEmpty()) {
    result.error = QStringLiteral("no command given");
    result.output = result.error;
    return result;
  }
  const QString workspace = workspaceForUser(userId);
  const QString name = uniqueName();
  timeoutSec = qBound(1, timeoutSec, 120);

  QStringList args = sandboxDockerArgs(workspace, name);
  args << command;
  QProcess process;
  process.setProcessChannelMode(QProcess::MergedChannels);
  process.start(dockerProgram(), args);
  if (!process.waitForStarted(10000)) {
    result.error = QStringLiteral("could not start docker: %1").arg(process.errorString());
    result.output = result.error;
    return result;
  }
  if (!process.waitForFinished(timeoutSec * 1000)) {
    forceRemove(name);
    process.kill();
    process.waitForFinished(3000);
    result.error = QStringLiteral("sandbox timed out after %1 seconds").arg(timeoutSec);
  }
  result.exitCode = process.exitCode();
  result.output = QString::fromUtf8(process.readAll()).trimmed();
  if (result.output.size() > 30000) result.output = result.output.left(30000) + QStringLiteral("\n… (truncated)");
  result.ok = result.error.isEmpty() && process.exitStatus() == QProcess::NormalExit && result.exitCode == 0;
  result.files = listWorkspaceFiles(workspace);
  return result;
}

SandboxResult DockerSandbox::runPython(const QString &userId, const QString &code, int timeoutSec)
{
  SandboxResult result;
  const QString workspace = workspaceForUser(userId);
  const QString scriptName = QStringLiteral(".lazycoder-run-") +
      QUuid::createUuid().toString(QUuid::WithoutBraces).left(8) + QStringLiteral(".py");
  const QString scriptPath = workspace + QLatin1Char('/') + scriptName;
  QFile script(scriptPath);
  if (!script.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    result.error = QStringLiteral("could not write the sandbox script");
    result.output = result.error;
    return result;
  }
  script.write(code.toUtf8());
  script.close();
  result = runCommand(userId, {QStringLiteral("python3"), QStringLiteral("/workspace/") + scriptName}, timeoutSec);
  QFile::remove(scriptPath);
  // Hide the temporary script name from the file list.
  result.files.erase(std::remove_if(result.files.begin(), result.files.end(),
                                    [&](const QString &f) { return f == scriptName; }),
                     result.files.end());
  return result;
}

} // namespace lcweb
