// Runs one queued task at a time on the shared AgentLoop: creates/reuses the
// task's conversation session, pauses for approvals, runs the project check
// command (up to 3 repair attempts) and records the outcome in ServiceStore.
#pragma once

#include "agent/agentloop.h"
#include "agent/mcpmanager.h"
#include "core/conversationstore.h"
#include "core/settings.h"
#include "service/servicestore.h"

#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QProcess>
#include <QTimer>

namespace lazycoder::service {

class ServiceTaskRunner : public QObject {
  Q_OBJECT
public:
  explicit ServiceTaskRunner(ServiceStore *store, QObject *parent = nullptr);
  ~ServiceTaskRunner() override;

  bool startTask(const QJsonObject &task);
  bool busy() const { return busy_; }
  QString currentTaskId() const { return taskId_; }
  void cancelCurrent();
  // Forwards a decision that ServiceCore already recorded (first answer wins).
  void answerApproval(const QString &approvalId, bool approve);

  ConversationStore *conversations() const { return conversations_.get(); }
  AgentLoop *agentLoop() const { return agent_.get(); }
  AppSettings *settings() { return &settings_; }

signals:
  void taskUpdated(const QJsonObject &task);
  void approvalRequested(const QJsonObject &approval);
  void approvalResolved(const QJsonObject &approval);
  void logAdded(const QString &taskId, const QString &level, const QString &message);
  void taskFinished(const QJsonObject &task);

private:
  void startTurn(const QString &content);
  void onTurnFinished(const QString &sessionId, const QString &requestId);
  void onTurnFailed(const QString &sessionId, const QString &requestId,
                    const QString &message, bool aborted);
  void runCheck(const QString &summary);
  void onCheckFinished(int exitCode, const QString &output);
  void finishTask(const QString &status, const QString &result, const QString &error,
                  bool verified);
  void log(const QString &level, const QString &message);
  void updateTask(const QJsonObject &fields);
  QString sessionSummary() const;
  QStringList projectFacts() const;
  ModelConfig modelConfig() const;
  void applyAgent(const QJsonObject &agent);
  double sessionCost() const;

  ServiceStore *store_ = nullptr;
  AppSettings settings_;
  std::unique_ptr<ConversationStore> conversations_;
  std::unique_ptr<McpManager> mcp_;
  std::unique_ptr<AgentLoop> agent_;

  bool busy_ = false;
  QString taskId_;
  QString sessionId_;
  QString requestId_;
  QString project_;
  QString checkCommand_;
  QString pendingResult_;
  int attempts_ = 0;
  bool cancelled_ = false;
  QJsonObject agentDef_;
  QTimer* limitTimer_ = nullptr;
  QProcess* checkProcess_ = nullptr;
  QTimer* checkTimer_ = nullptr;
  qint64 startedMs_ = 0;
};

} // namespace lazycoder::service
