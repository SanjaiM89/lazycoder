// lazycoderd core: local IPC server (QLocalServer, JSON lines), task queue,
// approval queue, schedule ticker, named agents, project facts, skill
// suggestions and the Telegram connector.
#pragma once

#include "service/servicetaskrunner.h"
#include "service/servicestore.h"
#include "service/botconnectors.h"
#include "service/telegram.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <QObject>
#include <QPointer>
#include <QString>

class QLocalServer;
class QNetworkAccessManager;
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
  SlackConnector *slack() const { return slack_.get(); }
  DiscordConnector *discord() const { return discord_.get(); }
  ArattaiConnector *arattai() const { return arattai_.get(); }
  QJsonObject integrationStatus() const;

  // When enabled (the real lazycoderd daemon), completion/approval notices are
  // sent through the OS notification service whenever no desktop/CLI client is
  // connected. Tests leave this off to avoid spawning OS notifiers.
  void setDetachedNotifications(bool enabled) { detachedNotifications_ = enabled; }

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
  void notifyDetached(const QString &title, const QString &body, const QString &kind);
  QString summaryForTask(const QJsonObject &task) const;

  struct ManagedBot {
    QString id;
    QString platform;
    QString name;
    QString starterMessage;
    bool enabled = true;
    bool verified = false;
    TelegramConnector *telegram = nullptr;
    SlackConnector *slack = nullptr;
    DiscordConnector *discord = nullptr;
    ArattaiConnector *arattai = nullptr;
  };

  struct VerifyJob {
    QString id;
    QString platform;
    QString botId;
    QString name;
    QString token;
    QString clientId;
    QString clientSecret;
    QString accessToken;
    QString username;
    QStringList channels;
    QString starterMessage;
    bool existing = false;
    QString state = QStringLiteral("running");
    QString step;
    QString error;
    QString pairingCode;
    QString stage;
    int index = 0;
    qint64 startedAt = 0;
  };

  BotHooks makeBotHooks();
  void attachBotHooks(const BotHooks &hooks);
  void loadManagedBots();
  void persistManagedBots();
  QJsonObject managedBotJson(const ManagedBot &bot) const;
  QJsonArray managedBotsJson() const;
  ManagedBot *findManagedBot(const QString &id);
  const ManagedBot *findManagedBot(const QString &id) const;
  QString saveManagedBotConfig(const QString &platform, const QString &id, const QString &name,
                               const QString &token, const QStringList &channels,
                               const QString &clientId, const QString &clientSecret,
                               const QString &starterMessage, bool enabled, bool verified);
  void removeManagedBot(const QString &id);
  void startManagedBot(ManagedBot &bot);
  void stopManagedBot(ManagedBot &bot);
  QJsonObject verifyJobJson(const VerifyJob &job) const;
  QString startVerifyJob(VerifyJob job);
  void advanceVerifyJob(const QString &jobId);
  void finishVerifyJob(const QString &jobId, bool ok, const QString &error = QString());
  void sendVerifyStarter(const QString &jobId);
  void pollVerifyJobs();
  void cleanupVerifyJobs();

  std::unique_ptr<ServiceStore> store_;
  std::unique_ptr<ServiceTaskRunner> runner_;
  std::unique_ptr<TelegramConnector> telegram_;
  std::unique_ptr<SlackConnector> slack_;
  std::unique_ptr<DiscordConnector> discord_;
  std::unique_ptr<ArattaiConnector> arattai_;
  QLocalServer *server_ = nullptr;
  QTimer *queueTimer_ = nullptr;
  QTimer *approvalTimer_ = nullptr;
  QTimer *scheduleTimer_ = nullptr;
  QHash<QString, ManagedBot> managedBots_;
  QHash<QString, VerifyJob> verifyJobs_;
  QNetworkAccessManager *verifyNetwork_ = nullptr;
  QTimer *verifyTimer_ = nullptr;
  QString socketName_;
  bool detachedNotifications_ = false;
  QHash<QLocalSocket *, QByteArray> buffers_;
};

} // namespace lazycoder::service
