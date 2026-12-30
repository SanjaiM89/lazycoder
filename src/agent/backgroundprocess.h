// Bounded background-process registry (Kilo background_process / DSH jobs,
// session-lifetime scoped): long-running shell processes (dev servers,
// watchers) the agent starts, inspects and stops. Hard bounds: at most
// kMaxPerSession entries per session and a 256 KiB tail-retained output
// ring per process, so a verbose server cannot grow memory without bound.
// All QProcess work happens on this object's thread; public methods may be
// called from tool worker threads and marshal internally.
#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QVector>

#include <cstdint>

class QProcess;

namespace lazycoder {

struct BackgroundProcessInfo {
  QString id;
  QString sessionId;
  QString command;
  bool running = false;
  int exitCode = -1;
  bool hasExitCode = false;
  qint64 startedAt = 0;
  QString tail; // retained output (tail-capped)
  bool adopted = false; // an ACP agent terminal kept running after its turn
};

class BackgroundProcessManager : public QObject {
  Q_OBJECT
public:
  explicit BackgroundProcessManager(QObject *parent = nullptr);
  ~BackgroundProcessManager() override;

  static constexpr int kMaxPerSession = 10;
  static constexpr int kMaxOutputChars = 256 * 1024;

  // Empty id + non-empty *error when the cap is reached or start fails.
  QString start(const QString &sessionId, const QString &command, const QString &workingDir,
                QString *error);
  // Takes ownership of a still-running QProcess (an ACP agent terminal whose
  // model reply ended) so it survives the turn and stays visible in the UI.
  QString adopt(const QString &sessionId, const QString &command, QProcess *process,
                const QString &initialOutput);
  bool info(const QString &sessionId, const QString &id, BackgroundProcessInfo *out) const;
  QVector<BackgroundProcessInfo> list(const QString &sessionId) const;
  bool stop(const QString &id);
  void stopSession(const QString &sessionId);

signals:
  void processChanged(const QString &sessionId);

private:
  struct Entry {
    QString id;
    QString sessionId;
    QString command;
    QProcess *process = nullptr;
    QString output;
    bool exited = false;
    int exitCode = -1;
    bool hasExitCode = false;
    qint64 startedAt = 0;
    bool adopted = false;
    bool stopRequested = false;
  };

  QString startImpl(const QString &sessionId, const QString &command, const QString &workingDir,
                    QString *error);
  bool infoImpl(const QString &sessionId, const QString &id, BackgroundProcessInfo *out) const;
  QVector<BackgroundProcessInfo> listImpl(const QString &sessionId) const;
  bool stopImpl(const QString &id);
  void stopSessionImpl(const QString &sessionId);
  void killGroup(Entry &entry, bool hard);
  void appendOutput(Entry &entry, const QString &chunk);
  void wireProcess(const QString &id, QProcess *process);
  BackgroundProcessInfo toInfo(const Entry &entry) const;

  QHash<QString, Entry> entries_; // process id -> entry
};

} // namespace lazycoder
