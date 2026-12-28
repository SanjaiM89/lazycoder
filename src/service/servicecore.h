// lazycoderd core: local IPC server (QLocalServer, JSON lines), task queue,
// approval queue, schedule ticker, named agents, project facts, skill
// suggestions and the Telegram connector.
#pragma once

#include "service/servicetaskrunner.h"
#include "service/servicestore.h"
#include "service/telegram.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>

class QLocalServer;
class QLocalSocket;
class QTimer;

namespace lazycoder::service {

// Per-profile socket name: the same OS user (and profile) only.
QString serviceSocketName();

class ServiceCore : public QObject {
  Q_OBJECT
public:
  explicit ServiceCore(const QString &dbPath = QString(), QObject *parent = nullptr);
  ~ServiceCore() override;

  bool start(QString *error = nullptr);
  void stop();
  bool isListening() const;
  QString socketName() const { return socketName_; }

  ServiceStore *store() const { return store_.get(); }
  ServiceTaskRunner *runner() const { return runner_.get(); }
  TelegramConnector *telegram() const { return telegram_.get(); }

  // Protocol entry point (also used by tests directly).
  QJsonObject handleOp(const QString &op, const QJsonObject &args);
  QJsonObject runTask(const QJsonObject &args);
  bool answerApproval(const QString &id, bool approve, const QString &by);
  bool cancelTask(const QString &id);
  int stopAll();

  void pumpQueue();
  void tickSchedules(qint64 nowMs);
  void expireApprovals(qint64 nowMs);

  int inboxCount() const;

signals:
  void event(const QString &name, const QJsonObject &payload);

private:
  void onNewConnection();
  void onReadyRead(QLocalSocket *socket);
  void send(QLocalSocket *socket, const QJsonObject &message);
  void broadcastEvent(const QString &name, const QJsonObject &payload);
  void notifyTask(const QJsonObject &task);
  void notifyInbox();
  void scheduleAfterRun(const QJsonObject &task);
  void maybeSuggestSkill(const QJsonObject &task);
  void notifyTelegramResult(const QJsonObject &task);
  QString summaryForTask(const QJsonObject &task) const;

  std::unique_ptr<ServiceStore> store_;
  std::unique_ptr<ServiceTaskRunner> runner_;
  std::unique_ptr<TelegramConnector> telegram_;
  QLocalServer *server_ = nullptr;
  QTimer *queueTimer_ = nullptr;
  QTimer *approvalTimer_ = nullptr;
  QTimer *scheduleTimer_ = nullptr;
  QString socketName_;
  QHash<QLocalSocket *, QByteArray> buffers_;
};

} // namespace lazycoder::service
