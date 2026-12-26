// Agent Client Protocol (ACP) host for the locally installed `opencode acp`
// and `agy acp` CLIs. Port of acp-agent.js: this app acts as the ACP client,
// so file reads/writes, shell commands and permission decisions are requested
// from the agent and executed here (workspace guards, sandbox, change
// tracker) instead of trusting the CLI's own loop.
#pragma once

#include "agent/externalagent.h" // ThinkTagSplitter, shared normalizers
#include "platform/sandbox.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <QString>
#include <QVector>

#include <functional>
#include <optional>

namespace lazycoder {

// acp-agent.js choosePermissionOption: pick the allow/reject option matching
// the Access permissions for the tool kind.
QJsonObject choosePermissionOption(bool read, bool write, bool commands,
                                   const QJsonObject &toolCall, const QJsonArray &options);

class AcpAgent : public QObject {
  Q_OBJECT
public:
  explicit AcpAgent(QObject *parent = nullptr);
  ~AcpAgent() override;

  struct Config {
    QString label; // "OpenCode" / "Antigravity" for messages
    QString executable;
    QString model;
    QString sessionId; // existing ACP session to load (empty = new)
    QString workspace;
    QString prompt;
    QJsonArray promptImages; // ACP image content blocks appended after the text block
    QJsonArray mcpServers;
    QHash<QString, QString> environment;
    bool openCode = false;
    bool sandboxEnabled = false;
    SandboxOptions sandbox;
    // Fail instead of creating a fresh session when session/load fails.
    bool requireExistingSession = false;
  };

  // Agent -> app request handlers. Throw std::runtime_error to answer with a
  // JSON-RPC error. Terminals are hosted internally.
  using Handler = std::function<QJsonObject(const QJsonObject &)>;
  Handler readTextFileHandler;
  Handler writeTextFileHandler;
  Handler permissionHandler;
  Handler questionHandler;

  bool running() const { return process_ != nullptr; }
  void start(const Config &config);
  void abort();

  // A terminal that was still running when the turn ended. The caller adopts
  // the QProcess so it keeps running (and stays visible) after the agent turn.
  struct DetachedTerminal {
    QString command;
    QProcess *process = nullptr;
    QString output;
  };
  QVector<DetachedTerminal> detachLiveTerminals();

  // Live view of terminals currently hosted by this ACP turn (for the UI
  // Background Tasks sidebar while the turn is still running).
  struct LiveTerminal {
    QString id;
    QString command;
    QString output;
    bool running = false;
    bool hasExitCode = false;
    int exitCode = 0;
  };
  QVector<LiveTerminal> liveTerminals() const;
  bool stopTerminal(const QString &terminalId);

signals:
  void textDelta(const QString &delta);
  void reasoningDelta(const QString &delta);
  void sessionId(const QString &id);
  void toolStarted(const QString &id, const QString &name, const QJsonObject &input);
  void toolUpdated(const QString &id, const QJsonObject &input, const QString &outputDelta);
  void toolFinished(const QString &id, const QString &output, bool failed, const QJsonObject &extra);
  void retrying(int attempt, const QString &message, qint64 delayMs);
  // OpenCode emits session_info_update with _meta["opencode/compaction"]
  // (started/completed) while the ACP server compacts its own session.
  void compactionUpdated(const QJsonObject &compaction);
  void planUpdated(const QJsonArray &todos);
  void terminalsChanged();
  void unavailable(const QString &message);
  void failed(const QString &message, bool aborted);
  void finished();

private:
  enum class Phase { Starting, Initializing, SessionNew, SessionLoad, Prompting, Done };
  struct Pending {
    std::function<void(const QJsonObject &result, const QString &error)> done;
    QTimer *timer = nullptr;
  };
  struct Terminal {
    QProcess *process = nullptr;
    QString command;
    QString output;
    int limit = 200000;
    bool exited = false;
    bool hasExitCode = true;
    int exitCode = 0;
    QString signal;
    QList<std::function<void(const QJsonObject &)>> waiters;
    QTimer *killTimer = nullptr;
  };

  void spawnProcess();
  QJsonArray promptContent() const;
  void sendLine(const QJsonObject &message);
  void sendRequest(const QString &method, const QJsonObject &params, int timeoutMs,
                   const std::function<void(const QJsonObject &, const QString &)> &done);
  void notify(const QString &method, const QJsonObject &params);
  void respond(qint64 id, const QJsonObject &result);
  void respondError(qint64 id, int code, const QString &message);
  void receiveLine(const QString &line);
  void settlePending(qint64 id, const QJsonObject &message);
  void failAllPending(const QString &message);
  void closeConnection();
  void handleNotification(const QString &method, const QJsonObject &params);
  void handleRequest(qint64 id, const QString &method, const QJsonObject &params);
  void normalizeUpdate(const QJsonObject &update);
  void emitTextEvent(const QString &delta);
  void flushThink();
  void failUnavailable(const QString &message);
  void failTurn(const QString &message, bool aborted);

  // Terminal hosting (acpCreateTerminal & friends).
  QJsonObject createTerminal(const QJsonObject &params);
  QJsonObject terminalOutput(const QJsonObject &params);
  std::optional<QJsonObject> waitForExit(qint64 requestId, const QJsonObject &params);
  void killTerminalRecord(Terminal &terminal);
  QJsonObject exitStatusOf(const Terminal &terminal) const;
  void releaseTerminal(const QString &terminalId);

  Config config_;
  QString stderrTail_;
  QProcess *process_ = nullptr;
  Phase phase_ = Phase::Starting;
  QByteArray buffer_;
  QHash<qint64, Pending> pending_;
  QList<qint64> order_;
  qint64 nextId_ = 1;
  bool closed_ = false;
  bool aborted_ = false;
  bool settled_ = false;
  bool accepting_ = true;
  QString acpSessionId_;
  QTimer *abortKillTimer_ = nullptr;

  ThinkTagSplitter think_;
  QHash<QString, QString> textState_; // cumulative message/thought stores
  struct KnownTool { QString name; QJsonObject input; };
  QHash<QString, KnownTool> tools_;
  // Diffs carried by session/request_permission toolCalls. OpenCode's write
  // tool finishes with text only, so the permission request is the only
  // place its before/after content is visible to the host.
  QHash<QString, QJsonObject> permissionDiffs_;

  QHash<QString, Terminal> terminals_;
  QHash<QString, QTimer *> waiterTimers_; // request key -> timeout timer
  qint64 lastTerminalNotifyMs_ = 0;
};

} // namespace lazycoder
