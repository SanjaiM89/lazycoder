#include "agent/backgroundprocess.h"

#include "core/logger.h"

#include <QDateTime>
#include <QMetaObject>
#include <QProcess>
#include <QThread>
#include <QTimer>
#include <QUuid>

#include <algorithm>

#include <csignal>
#ifdef Q_OS_UNIX
#include <sys/types.h>
#include <unistd.h>
#endif

namespace lazycoder {

namespace {
bool onManagerThread(const BackgroundProcessManager *manager)
{
  return QThread::currentThread() == manager->thread();
}
} // namespace

BackgroundProcessManager::BackgroundProcessManager(QObject *parent) : QObject(parent) {}

BackgroundProcessManager::~BackgroundProcessManager()
{
  for (Entry &entry : entries_) {
    if (entry.process && entry.process->state() != QProcess::NotRunning) {
#ifdef Q_OS_UNIX
      if (const qint64 pid = entry.process->processId(); pid > 1) {
        ::kill(-static_cast<pid_t>(pid), SIGKILL);
      }
#endif
      entry.process->kill();
      entry.process->waitForFinished(500);
    }
  }
}

QString BackgroundProcessManager::start(const QString &sessionId, const QString &command,
                                        const QString &workingDir, QString *error)
{
  if (onManagerThread(this)) return startImpl(sessionId, command, workingDir, error);
  QString result;
  QString localError;
  QMetaObject::invokeMethod(
      this, [this, &sessionId, &command, &workingDir, &result, &localError] {
        result = startImpl(sessionId, command, workingDir, &localError);
      },
      Qt::BlockingQueuedConnection);
  if (error) *error = localError;
  return result;
}

bool BackgroundProcessManager::info(const QString &sessionId, const QString &id,
                                    BackgroundProcessInfo *out) const
{
  auto *self = const_cast<BackgroundProcessManager *>(this);
  if (onManagerThread(this)) return self->infoImpl(sessionId, id, out);
  bool result = false;
  QMetaObject::invokeMethod(self, [&] { result = self->infoImpl(sessionId, id, out); },
                            Qt::BlockingQueuedConnection);
  return result;
}

QVector<BackgroundProcessInfo> BackgroundProcessManager::list(const QString &sessionId) const
{
  auto *self = const_cast<BackgroundProcessManager *>(this);
  if (onManagerThread(this)) return self->listImpl(sessionId);
  QVector<BackgroundProcessInfo> result;
  QMetaObject::invokeMethod(self, [&] { result = self->listImpl(sessionId); },
                            Qt::BlockingQueuedConnection);
  return result;
}

bool BackgroundProcessManager::stop(const QString &id)
{
  if (onManagerThread(this)) return stopImpl(id);
  bool result = false;
  QMetaObject::invokeMethod(this, [this, &id, &result] { result = stopImpl(id); },
                            Qt::BlockingQueuedConnection);
  return result;
}

void BackgroundProcessManager::stopSession(const QString &sessionId)
{
  if (onManagerThread(this)) {
    stopSessionImpl(sessionId);
    return;
  }
  QMetaObject::invokeMethod(this, [this, sessionId] { stopSessionImpl(sessionId); },
                            Qt::BlockingQueuedConnection);
}

void BackgroundProcessManager::killGroup(Entry &entry, bool hard)
{
  if (!entry.process) return;
  const qint64 pid = entry.process->processId();
#ifdef Q_OS_UNIX
  if (pid > 1) ::kill(-static_cast<pid_t>(pid), hard ? SIGKILL : SIGTERM);
#endif
  if (!hard) entry.process->terminate();
  else entry.process->kill();
}

void BackgroundProcessManager::appendOutput(Entry &entry, const QString &chunk)
{
  entry.output += chunk;
  if (entry.output.size() > kMaxOutputChars) {
    entry.output = entry.output.right(kMaxOutputChars);
  }
}

BackgroundProcessInfo BackgroundProcessManager::toInfo(const Entry &entry) const
{
  BackgroundProcessInfo info;
  info.id = entry.id;
  info.sessionId = entry.sessionId;
  info.command = entry.command;
  info.running = entry.process && entry.process->state() != QProcess::NotRunning && !entry.exited;
  info.exitCode = entry.exitCode;
  info.hasExitCode = entry.hasExitCode;
  info.startedAt = entry.startedAt;
  info.tail = entry.output;
  info.adopted = entry.adopted;
  return info;
}

QString BackgroundProcessManager::startImpl(const QString &sessionId, const QString &command,
                                            const QString &workingDir, QString *error)
{
  int mine = 0;
  int running = 0;
  QString oldestExited;
  qint64 oldestExitedAt = std::numeric_limits<qint64>::max();
  for (auto it = entries_.constBegin(); it != entries_.constEnd(); ++it) {
    if (it.value().sessionId != sessionId) continue;
    ++mine;
    if (!it.value().exited) {
      ++running;
    } else if (it.value().startedAt < oldestExitedAt) {
      oldestExitedAt = it.value().startedAt;
      oldestExited = it.key();
    }
  }
  if (running >= kMaxPerSession) {
    if (error) {
      *error = QStringLiteral("Background process limit reached (%1 for this task). "
                              "Stop one with background_process stop before starting another.")
                   .arg(kMaxPerSession);
    }
    return {};
  }
  // Dead entries must not wedge the cap forever: recycle the oldest one
  // (its process object is already freed; this drops the retained tail).
  // A crashed entry can still hold its QProcess until `finished` arrives;
  // free it here so recycling cannot orphan process objects.
  if (mine >= kMaxPerSession && !oldestExited.isEmpty()) {
    auto it = entries_.find(oldestExited);
    if (it != entries_.end() && it.value().process) it.value().process->deleteLater();
    entries_.remove(oldestExited);
  }

  const QString id = QStringLiteral("bg_") + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
  auto *process = new QProcess(this);
  process->setProgram(QStringLiteral("/bin/sh"));
  process->setArguments({QStringLiteral("-c"), command});
  process->setWorkingDirectory(workingDir);
  process->setProcessChannelMode(QProcess::SeparateChannels);
  // Own session/process group so stop() can kill the whole tree without
  // touching the app's own group.
#ifdef Q_OS_UNIX
  process->setChildProcessModifier([] { ::setsid(); });
#endif

  Entry entry;
  entry.id = id;
  entry.sessionId = sessionId;
  entry.command = command;
  entry.process = process;
  entry.startedAt = QDateTime::currentMSecsSinceEpoch();
  entries_.insert(id, entry);
  wireProcess(id, process);

  process->start();
  if (!process->waitForStarted(5000)) {
    const QString message = process->errorString();
    entries_.remove(id);
    delete process;
    logWarn(QStringLiteral("background_process %1 failed to start: %2").arg(id, message));
    if (error) *error = QStringLiteral("Could not start background process: ") + message;
    return {};
  }
  logInfo(QStringLiteral("background_process %1 started (session %2): %3")
              .arg(id, sessionId.left(8), command.left(120)));
  return id;
}

void BackgroundProcessManager::wireProcess(const QString &id, QProcess *process)
{
  const auto append = [this, id](const QByteArray &bytes) {
    auto it = entries_.find(id);
    if (it == entries_.end()) return;
    appendOutput(it.value(), QString::fromUtf8(bytes));
  };
  connect(process, &QProcess::readyReadStandardOutput, this, [process, append] {
    append(process->readAllStandardOutput());
  });
  connect(process, &QProcess::readyReadStandardError, this, [process, append] {
    append(process->readAllStandardError());
  });
  connect(process, &QProcess::finished, this, [this, id](int code, QProcess::ExitStatus status) {
    auto it = entries_.find(id);
    if (it == entries_.end()) return;
    if (!it.value().exited) {
      it.value().exited = true;
      if (status == QProcess::NormalExit) {
        it.value().exitCode = code;
        it.value().hasExitCode = true;
      }
    }
    // Always drain and free the finished QProcess even if errorOccurred(Crashed)
    // already flipped `exited = true` before `finished` fired.
    if (QProcess *p = it.value().process) {
      appendOutput(it.value(), QString::fromUtf8(p->readAllStandardOutput()));
      appendOutput(it.value(), QString::fromUtf8(p->readAllStandardError()));
      it.value().process = nullptr;
      p->deleteLater();
    }
    if (it.value().adopted && it.value().stopRequested) {
      const QString sessionId = it.value().sessionId;
      entries_.erase(it);
      emit processChanged(sessionId);
      return;
    }
    if (it.value().adopted) emit processChanged(it.value().sessionId);
  });
  connect(process, &QProcess::errorOccurred, this, [this, id](QProcess::ProcessError error) {
    if (error != QProcess::FailedToStart && error != QProcess::Crashed) return;
    auto it = entries_.find(id);
    if (it == entries_.end() || it.value().exited) return;
    it.value().exited = true;
    appendOutput(it.value(), QStringLiteral("\n[process error: ")
                                 + (it.value().process ? it.value().process->errorString() : QString())
                                 + QStringLiteral("]\n"));
    if (it.value().adopted) emit processChanged(it.value().sessionId);
  });
}

QString BackgroundProcessManager::adopt(const QString &sessionId, const QString &command,
                                        QProcess *process, const QString &initialOutput)
{
  if (!process || !onManagerThread(this)) return {};
  if (process->state() == QProcess::NotRunning) {
    process->deleteLater();
    return {};
  }
  // 接管 ACP 会话遗留的终端进程：输出环、停止与生命周期归后台管理器所有。
  const QString id = QStringLiteral("bg_") + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
  process->setParent(this);
  Entry entry;
  entry.id = id;
  entry.sessionId = sessionId;
  entry.command = command;
  entry.process = process;
  entry.startedAt = QDateTime::currentMSecsSinceEpoch();
  entry.adopted = true;
  entry.output = initialOutput;
  if (entry.output.size() > kMaxOutputChars) entry.output = entry.output.right(kMaxOutputChars);
  entries_.insert(id, entry);
  wireProcess(id, process);
  // Drain bytes already buffered in the pipe while the ACP agent owned it.
  auto it = entries_.find(id);
  if (it != entries_.end()) {
    appendOutput(it.value(), QString::fromUtf8(process->readAllStandardOutput()));
    appendOutput(it.value(), QString::fromUtf8(process->readAllStandardError()));
  }
  logInfo(QStringLiteral("background_process %1 adopted (session %2): %3")
              .arg(id, sessionId.left(8), command.left(120)));
  emit processChanged(sessionId);
  return id;
}

bool BackgroundProcessManager::infoImpl(const QString &sessionId, const QString &id,
                                        BackgroundProcessInfo *out) const
{
  const auto it = entries_.constFind(id);
  if (it == entries_.constEnd() || it.value().sessionId != sessionId) return false;
  if (out) *out = toInfo(it.value());
  return true;
}

QVector<BackgroundProcessInfo> BackgroundProcessManager::listImpl(const QString &sessionId) const
{
  QVector<BackgroundProcessInfo> result;
  for (auto it = entries_.constBegin(); it != entries_.constEnd(); ++it) {
    if (it.value().sessionId == sessionId) result.append(toInfo(it.value()));
  }
  std::sort(result.begin(), result.end(),
            [](const BackgroundProcessInfo &a, const BackgroundProcessInfo &b) {
              return a.startedAt < b.startedAt;
            });
  return result;
}

bool BackgroundProcessManager::stopImpl(const QString &id)
{
  auto it = entries_.find(id);
  if (it == entries_.end()) return false;
  Entry &entry = it.value();
  const QString sessionId = entry.sessionId;
  const bool adopted = entry.adopted;
  if (entry.exited || !entry.process || entry.process->state() == QProcess::NotRunning) {
    if (entry.process) entry.process->deleteLater();
    entries_.erase(it);
    if (adopted) emit processChanged(sessionId);
    return true;
  }
  entry.stopRequested = true;
  killGroup(entry, false);
  // Escalate to SIGKILL if the tree ignores TERM for 3 s (receiver-bound:
  // cancelled if the manager is destroyed first).
  QTimer::singleShot(3000, this, [this, id] {
    auto pending = entries_.find(id);
    if (pending != entries_.end() && !pending.value().exited) {
      killGroup(pending.value(), true);
    }
  });
  if (adopted) emit processChanged(sessionId);
  return true;
}

void BackgroundProcessManager::stopSessionImpl(const QString &sessionId)
{
  QStringList ids;
  for (auto it = entries_.constBegin(); it != entries_.constEnd(); ++it) {
    if (it.value().sessionId == sessionId) ids.append(it.key());
  }
  for (const QString &id : ids) stopImpl(id);
}

} // namespace lazycoder
