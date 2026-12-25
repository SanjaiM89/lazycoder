#include "agent/appcontrol.h"

#include "core/paths.h"

#include <QDir>
#include <functional>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QStandardPaths>

#if defined(Q_OS_UNIX)
#include <csignal>
#include <unistd.h>
#endif

namespace lazycoder {

AppController::AppController(QObject *parent) : QObject(parent) {}

AppController::~AppController()
{
  for (Entry &entry : entries_) {
    if (entry.process) {
      killProcessTree(entry.info.pid, entry.process);
      entry.process->waitForFinished(800);
      delete entry.process;
      entry.process = nullptr;
    }
    if (!entry.info.profileDir.isEmpty())
      QDir(entry.info.profileDir).removeRecursively();
  }
}

AppController::Entry *AppController::find(const QString &id)
{
  for (Entry &entry : entries_)
    if (entry.info.id == id) return &entry;
  return nullptr;
}

const AppController::Entry *AppController::find(const QString &id) const
{
  for (const Entry &entry : entries_)
    if (entry.info.id == id) return &entry;
  return nullptr;
}

void AppController::killProcessTree(qint64 pid, QProcess *process)
{
  if (pid <= 0) return;
#if defined(Q_OS_WIN)
  QProcess::execute(QStringLiteral("taskkill"),
                    {QStringLiteral("/PID"), QString::number(pid), QStringLiteral("/T"),
                     QStringLiteral("/F")});
  if (process) process->kill();
#else
  // Each child is started in its own process group (setChildProcessModifier),
  // so signalling -pid reaches the whole tree without touching our own group.
  ::kill(-pid_t(pid), SIGTERM);
  if (process) {
    process->terminate();
    if (!process->waitForFinished(500)) {
      ::kill(-pid_t(pid), SIGKILL);
      process->kill();
    }
  }
#endif
}

QJsonArray AppController::childrenOf(qint64 pid)
{
  QJsonArray out;
#if defined(Q_OS_UNIX)
  QProcess ps;
  ps.start(QStringLiteral("ps"), {QStringLiteral("-eo"), QStringLiteral("pid=,ppid=,comm=")});
  if (!ps.waitForFinished(1500)) return out;
  const QString text = QString::fromUtf8(ps.readAllStandardOutput());
  struct Row { qint64 pid; qint64 ppid; QString comm; };
  QVector<Row> rows;
  for (const QString &line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const QStringList parts = line.trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (parts.size() < 3) continue;
    rows.append(Row{parts.at(0).toLongLong(), parts.at(1).toLongLong(),
                    parts.mid(2).join(QLatin1Char(' '))});
  }
  std::function<QJsonArray(qint64, int)> build = [&](qint64 parent, int depth) -> QJsonArray {
    QJsonArray list;
    if (depth > 8) return list;
    for (const Row &row : rows) {
      if (row.ppid != parent || row.pid == parent) continue;
      QJsonObject obj;
      obj[QStringLiteral("pid")] = double(row.pid);
      obj[QStringLiteral("name")] = row.comm;
      const QJsonArray kids = build(row.pid, depth + 1);
      if (!kids.isEmpty()) obj[QStringLiteral("children")] = kids;
      list.append(obj);
    }
    return list;
  };
  out = build(pid, 0);
#else
  Q_UNUSED(pid);
#endif
  return out;
}

QString AppController::launchProcess(const QString &command, const QStringList &args,
                                     const QString &workspace, const QString &name,
                                     QString *error)
{
  if (command.trimmed().isEmpty()) {
    if (error) *error = QStringLiteral("app_launch requires a command.");
    return {};
  }
  QString program = command;
  QStringList arguments = args;
  // Allow a single command line string with spaces to be resolved to an
  // executable while keeping explicit args intact when provided.
  const QString resolved = QStandardPaths::findExecutable(command);
  if (arguments.isEmpty() && command.contains(QLatin1Char(' ')) && resolved.isEmpty()) {
    const QStringList parts = QProcess::splitCommand(command);
    if (!parts.isEmpty()) {
      program = parts.first();
      arguments = parts.mid(1);
    }
  } else if (!resolved.isEmpty()) {
    program = resolved;
  }
  const QString base = QFileInfo(program).completeBaseName().toLower();
  const bool browserLike = base.contains(QStringLiteral("chrome"))
      || base.contains(QStringLiteral("chromium")) || base.contains(QStringLiteral("msedge"))
      || base.contains(QStringLiteral("brave")) || base.contains(QStringLiteral("electron"));
  if (browserLike && !arguments.contains(QStringLiteral("--headless=new"))
      && !arguments.contains(QStringLiteral("--headless"))) {
    arguments << QStringLiteral("--headless=new") << QStringLiteral("--disable-gpu")
              << QStringLiteral("--no-first-run") << QStringLiteral("--no-default-browser-check");
  }

  Entry entry;
  entry.info.id = QStringLiteral("app-%1").arg(++counter_);
  entry.info.name = name.isEmpty() ? QFileInfo(program).fileName() : name;
  entry.info.backend = QStringLiteral("process");
  entry.info.command = program;
  entry.info.args = arguments;
  const QString root = QDir(paths::userDataDir())
                           .filePath(QStringLiteral("app-sessions/") + entry.info.id);
  entry.info.profileDir = root;
  for (const QString &sub : {QStringLiteral("config"), QStringLiteral("cache"),
                             QStringLiteral("data"), QStringLiteral("browser")}) {
    QDir().mkpath(QDir(root).filePath(sub));
  }
  if (browserLike) {
    arguments << QStringLiteral("--user-data-dir=") + QDir(root).filePath(QStringLiteral("browser"));
    entry.info.args = arguments;
  }

  auto *process = new QProcess(this);
  entry.process = process;
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  // Offscreen Qt + throwaway profile locations: never touch the user's real
  // desktop profile or show windows on the visible desktop.
  env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
  env.insert(QStringLiteral("LAZYCODER_USER_DATA"), QDir(root).filePath(QStringLiteral("data")));
  env.insert(QStringLiteral("XDG_CONFIG_HOME"), QDir(root).filePath(QStringLiteral("config")));
  env.insert(QStringLiteral("XDG_CACHE_HOME"), QDir(root).filePath(QStringLiteral("cache")));
  env.insert(QStringLiteral("XDG_DATA_HOME"), QDir(root).filePath(QStringLiteral("data")));
#if defined(Q_OS_WIN)
  env.insert(QStringLiteral("APPDATA"), QDir(root).filePath(QStringLiteral("config")));
  env.insert(QStringLiteral("LOCALAPPDATA"), QDir(root).filePath(QStringLiteral("data")));
#endif
  process->setProcessEnvironment(env);
  process->setProcessChannelMode(QProcess::MergedChannels);
  if (!workspace.isEmpty() && QDir(workspace).exists())
    process->setWorkingDirectory(workspace);
#if defined(Q_OS_UNIX)
  process->setChildProcessModifier([] { ::setpgid(0, 0); });
#endif

  QObject::connect(process, &QProcess::readyReadStandardOutput, this, [this, id = entry.info.id] {
    Entry *e = find(id);
    if (!e || !e->process) return;
    const QByteArray data = e->process->readAllStandardOutput();
    e->logs += QString::fromUtf8(data);
    constexpr qsizetype kMax = 256 * 1024;
    if (e->logs.size() > kMax) e->logs = e->logs.right(kMax);
  });
  QObject::connect(process, &QProcess::finished, this,
                   [this, id = entry.info.id](int code, QProcess::ExitStatus) {
                     Entry *e = find(id);
                     if (!e) return;
                     e->exited = true;
                     e->exitCode = code;
                     e->info.running = false;
                   });
  QObject::connect(process, &QProcess::errorOccurred, this,
                   [this, id = entry.info.id](QProcess::ProcessError procError) {
                     Entry *e = find(id);
                     if (!e) return;
                     e->logs += QStringLiteral("\n[process error %1] %2\n")
                                    .arg(int(procError))
                                    .arg(e->process ? e->process->errorString() : QString());
                     e->info.running = false;
                   });

  process->start(program, arguments);
  if (!process->waitForStarted(5000)) {
    if (error) *error = QStringLiteral("Could not start app: %1").arg(process->errorString());
    delete process;
    QDir(root).removeRecursively();
    return {};
  }
  entry.info.pid = process->processId();
  entry.info.running = !entry.exited && process->state() != QProcess::NotRunning;
  entries_.append(entry);
  return entry.info.id;
}

QString AppController::registerWebSession(const QString &url, const QString &tabId,
                                          const QString &name)
{
  Entry entry;
  entry.info.id = QStringLiteral("app-%1").arg(++counter_);
  entry.info.name = name.isEmpty() ? url : name;
  entry.info.backend = QStringLiteral("web");
  entry.info.url = url;
  entry.info.tabId = tabId;
  entry.info.running = true;
  entries_.append(entry);
  return entry.info.id;
}

void AppController::unregisterWebSession(const QString &id)
{
  for (int i = entries_.size() - 1; i >= 0; --i) {
    if (entries_[i].info.id == id && entries_[i].info.backend == QStringLiteral("web"))
      entries_.removeAt(i);
  }
}

QJsonArray AppController::list() const
{
  QJsonArray out;
  for (const Entry &entry : entries_) {
    QJsonObject obj;
    obj[QStringLiteral("id")] = entry.info.id;
    obj[QStringLiteral("name")] = entry.info.name;
    obj[QStringLiteral("backend")] = entry.info.backend;
    obj[QStringLiteral("running")] = entry.info.running;
    if (!entry.info.url.isEmpty()) obj[QStringLiteral("url")] = entry.info.url;
    if (!entry.info.tabId.isEmpty()) obj[QStringLiteral("tabId")] = entry.info.tabId;
    if (entry.info.pid > 0) obj[QStringLiteral("pid")] = double(entry.info.pid);
    if (!entry.info.command.isEmpty()) obj[QStringLiteral("command")] = entry.info.command;
    if (entry.exited) obj[QStringLiteral("exitCode")] = entry.exitCode;
    out.append(obj);
  }
  return out;
}

bool AppController::hasSession(const QString &id) const
{
  return find(id) != nullptr;
}

QJsonObject AppController::session(const QString &id) const
{
  const Entry *entry = find(id);
  if (!entry) return {};
  QJsonObject obj;
  obj[QStringLiteral("id")] = entry->info.id;
  obj[QStringLiteral("name")] = entry->info.name;
  obj[QStringLiteral("backend")] = entry->info.backend;
  obj[QStringLiteral("running")] = entry->info.running;
  if (!entry->info.url.isEmpty()) obj[QStringLiteral("url")] = entry->info.url;
  if (!entry->info.tabId.isEmpty()) obj[QStringLiteral("tabId")] = entry->info.tabId;
  if (entry->info.pid > 0) obj[QStringLiteral("pid")] = double(entry->info.pid);
  return obj;
}

QString AppController::backendFor(const QString &id) const
{
  const Entry *entry = find(id);
  return entry ? entry->info.backend : QString();
}

QString AppController::tabIdFor(const QString &id) const
{
  const Entry *entry = find(id);
  return entry ? entry->info.tabId : QString();
}

QString AppController::urlFor(const QString &id) const
{
  const Entry *entry = find(id);
  return entry ? entry->info.url : QString();
}

QString AppController::idForTab(const QString &tabId) const
{
  for (const Entry &entry : entries_)
    if (!entry.info.tabId.isEmpty() && entry.info.tabId == tabId) return entry.info.id;
  return {};
}

bool AppController::logs(const QString &id, int tailLines, QString *out, bool *alive)
{
  Entry *entry = find(id);
  if (!entry) return false;
  if (entry->process && entry->process->state() != QProcess::NotRunning) {
    entry->logs += QString::fromUtf8(entry->process->readAllStandardOutput());
    constexpr qsizetype kMax = 256 * 1024;
    if (entry->logs.size() > kMax) entry->logs = entry->logs.right(kMax);
  }
  QString text = entry->logs;
  while (text.endsWith(QLatin1Char('\n')) || text.endsWith(QLatin1Char('\r'))) text.chop(1);
  const int lines = qBound(1, tailLines, 500);
  const QStringList all = text.split(QLatin1Char('\n'));
  if (all.size() > lines) text = all.mid(all.size() - lines).join(QLatin1Char('\n'));
  if (out) *out = text;
  if (alive) *alive = entry->info.running;
  return true;
}

bool AppController::wait(const QString &id, int timeoutMs, QString *out)
{
  Entry *entry = find(id);
  if (!entry) return false;
  const int ms = qBound(0, timeoutMs, 60000);
  if (entry->info.backend == QStringLiteral("web")) {
    if (out) *out = QStringLiteral("Web app session is managed by the preview browser.");
    return true;
  }
  if (entry->process && entry->process->state() != QProcess::NotRunning) {
    if (ms > 0) {
      entry->process->waitForFinished(ms);
      if (entry->process->state() == QProcess::NotRunning) {
        entry->exited = true;
        entry->exitCode = entry->process->exitCode();
        entry->info.running = false;
      }
    }
  }
  if (out)
    *out = entry->info.running ? QStringLiteral("App is still running.")
                               : QStringLiteral("App exited with code %1.").arg(entry->exitCode);
  return true;
}

bool AppController::close(const QString &id, QString *out)
{
  Entry *entry = find(id);
  if (!entry) return false;
  if (entry->info.backend == QStringLiteral("web")) {
    entry->info.running = false;
    if (out) *out = QStringLiteral("Closed web app session.");
    unregisterWebSession(id);
    return true;
  }
  if (entry->process) {
    killProcessTree(entry->info.pid, entry->process);
    entry->info.running = false;
    entry->exited = true;
    if (out) *out = QStringLiteral("Closed %1 and its process tree.").arg(entry->info.name);
    entry->process->deleteLater();
    entry->process = nullptr;
  } else {
    if (out) *out = QStringLiteral("Session is not running.");
  }
  if (!entry->info.profileDir.isEmpty()) {
    QDir(entry->info.profileDir).removeRecursively();
    entry->info.profileDir.clear();
  }
  return true;
}

QJsonObject AppController::processTree(const QString &id) const
{
  const Entry *entry = find(id);
  if (!entry) return {};
  QJsonObject root;
  root[QStringLiteral("id")] = entry->info.id;
  root[QStringLiteral("name")] = entry->info.name;
  root[QStringLiteral("pid")] = double(entry->info.pid);
  root[QStringLiteral("running")] = entry->info.running;
  if (entry->info.backend == QStringLiteral("process") && entry->info.pid > 0)
    root[QStringLiteral("children")] = childrenOf(entry->info.pid);
  return root;
}

} // namespace lazycoder
