#include "core/crashguard.h"

#include "core/logger.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <exception>

#ifdef Q_OS_UNIX
#include <csignal>
#include <fcntl.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace lazycoder {

namespace {

QString g_dataDir;
QString g_logPath;
bool g_recovered = false;
bool g_ownsLock = false;

#ifdef Q_OS_UNIX
int g_crashFd = -1;

void writeAll(int fd, const char *data, size_t size)
{
  if (fd < 0) return;
  size_t written = 0;
  while (written < size) {
    const ssize_t n = ::write(fd, data + written, size - written);
    if (n <= 0) break;
    written += size_t(n);
  }
}

void crashSignalHandler(int sig)
{
  const char *message = "crash: fatal signal\n";
  switch (sig) {
  case SIGSEGV: message = "crash: SIGSEGV\n"; break;
  case SIGABRT: message = "crash: SIGABRT\n"; break;
  case SIGBUS: message = "crash: SIGBUS\n"; break;
  case SIGFPE: message = "crash: SIGFPE\n"; break;
  case SIGILL: message = "crash: SIGILL\n"; break;
  default: break;
  }
  writeAll(g_crashFd, message, std::strlen(message));
  ::signal(sig, SIG_DFL);
  ::raise(sig);
}

void terminateHandler()
{
  const char *message = "crash: std::terminate\n";
  writeAll(g_crashFd, message, std::strlen(message));
  std::abort();
}

bool processAlive(qint64 pid)
{
  if (pid <= 0) return false;
  if (pid == qint64(::getpid())) return true;
  errno = 0;
  if (::kill(pid_t(pid), 0) == 0) return true;
  return errno == EPERM;
}
#else
void terminateHandler() { std::abort(); }
bool processAlive(qint64) { return false; }
#endif

void appendCrashLine(const QString &line)
{
  if (g_dataDir.isEmpty()) return;
  QDir().mkpath(g_dataDir + QStringLiteral("/crash"));
  const QString path = CrashGuard::crashLogPath(g_dataDir);
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) return;
  file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
  file.write(QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toUtf8());
  file.write(" ");
  file.write(line.toUtf8());
  if (!line.endsWith(QLatin1Char('\n'))) file.write("\n");
}

} // namespace

QString CrashGuard::crashLogPath(const QString &dataDir)
{
  return dataDir + QStringLiteral("/crash/crash.log");
}

QString CrashGuard::lockFilePath(const QString &dataDir)
{
  return dataDir + QStringLiteral("/crash/running.lock");
}

void CrashGuard::install(const QString &dataDir)
{
  g_dataDir = dataDir;
  g_logPath = crashLogPath(dataDir);
  QDir().mkpath(dataDir + QStringLiteral("/crash"));
#ifdef Q_OS_UNIX
  if (g_crashFd >= 0) ::close(g_crashFd);
  g_crashFd = ::open(g_logPath.toLocal8Bit().constData(),
                     O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
  struct sigaction action {};
  action.sa_handler = &crashSignalHandler;
  sigemptyset(&action.sa_mask);
  action.sa_flags = SA_RESETHAND | SA_NODEFER;
  for (int sig : {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL}) ::sigaction(sig, &action, nullptr);
#endif
  std::set_terminate(&terminateHandler);
}

bool CrashGuard::beginSession(const QString &dataDir)
{
  g_dataDir = dataDir;
  g_logPath = crashLogPath(dataDir);
  g_recovered = false;
  g_ownsLock = false;
  QDir().mkpath(dataDir + QStringLiteral("/crash"));
  const QString lockPath = lockFilePath(dataDir);
  bool previousUnclean = false;
  if (QFileInfo::exists(lockPath)) {
    QFile lock(lockPath);
    QString contents;
    if (lock.open(QIODevice::ReadOnly)) contents = QString::fromUtf8(lock.readAll()).trimmed();
    bool ok = false;
    const qint64 oldPid = contents.section(QLatin1Char(' '), 0, 0).toLongLong(&ok);
    const qint64 self = qint64(QCoreApplication::applicationPid());
    const bool alive = ok && oldPid > 0 && processAlive(oldPid);
    if (alive && oldPid != self) {
      // Another live instance owns the lock; do not steal it.
      return false;
    }
    previousUnclean = true;
  }
  QSaveFile lockFile(lockPath);
  if (lockFile.open(QIODevice::WriteOnly)) {
    lockFile.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    const QByteArray payload = QByteArray::number(QCoreApplication::applicationPid())
        + ' ' + QByteArray::number(QDateTime::currentMSecsSinceEpoch()) + '\n';
    if (lockFile.write(payload) == payload.size() && lockFile.commit()) g_ownsLock = true;
  }
  if (previousUnclean) {
    g_recovered = true;
    logWarn(QStringLiteral("previous session ended unexpectedly; recovery enabled"));
  }
  return previousUnclean;
}

void CrashGuard::endSession()
{
  if (g_ownsLock && !g_dataDir.isEmpty()) {
    QFile::remove(lockFilePath(g_dataDir));
    g_ownsLock = false;
  }
  g_recovered = false;
}

bool CrashGuard::recoveredFromCrash() { return g_recovered; }

void CrashGuard::recordCrash(const QString &reason)
{
  appendCrashLine(QStringLiteral("crash: ") + reason);
  logWarn(QStringLiteral("crash recorded: ") + reason);
}

void CrashGuard::recordException(const QString &what)
{
  recordCrash(QStringLiteral("unhandled exception: ") + what);
}

QString CrashGuard::lastCrashReport()
{
  if (g_logPath.isEmpty()) return {};
  QFile file(g_logPath);
  if (!file.open(QIODevice::ReadOnly)) return {};
  const QByteArray all = file.readAll();
  constexpr qsizetype kTail = 8192;
  const QByteArray tail = all.size() > kTail ? all.right(kTail) : all;
  return QString::fromUtf8(tail);
}

} // namespace lazycoder
