// Background app control sessions (Part 5). Launches processes with an
// isolated throwaway profile and offscreen Qt platform, captures logs, kills
// the process tree on close, and tracks browser-backed (web) sessions whose
// UI operations are delegated to the existing preview browser tools.
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QVector>

namespace lazycoder {

struct AppSessionInfo {
  QString id;
  QString name;
  QString backend; // "web" | "process"
  QString command;
  QStringList args;
  QString url;
  QString tabId;
  QString profileDir;
  qint64 pid = 0;
  bool running = false;
};

class AppController : public QObject {
public:
  explicit AppController(QObject *parent = nullptr);
  ~AppController() override;

  // Launches command with an isolated profile under the user data dir and
  // QT_QPA_PLATFORM=offscreen. Returns session id or empty on failure.
  QString launchProcess(const QString &command, const QStringList &args,
                        const QString &workspace, const QString &name, QString *error);
  // Registers a browser tab (already opened via preview_open) as an app session.
  QString registerWebSession(const QString &url, const QString &tabId, const QString &name);
  void unregisterWebSession(const QString &id);

  QJsonArray list() const;
  bool hasSession(const QString &id) const;
  QJsonObject session(const QString &id) const;
  QString backendFor(const QString &id) const;
  QString tabIdFor(const QString &id) const;
  QString urlFor(const QString &id) const;
  QString idForTab(const QString &tabId) const;

  bool logs(const QString &id, int tailLines, QString *out, bool *alive);
  bool wait(const QString &id, int timeoutMs, QString *out);
  bool close(const QString &id, QString *out);
  QJsonObject processTree(const QString &id) const;

private:
  struct Entry {
    AppSessionInfo info;
    QProcess *process = nullptr;
    QString logs;
    bool exited = false;
    int exitCode = 0;
  };

  Entry *find(const QString &id);
  const Entry *find(const QString &id) const;
  static void killProcessTree(qint64 pid, QProcess *process);
  static QJsonArray childrenOf(qint64 pid);

  QVector<Entry> entries_;
  int counter_ = 0;
};

} // namespace lazycoder
