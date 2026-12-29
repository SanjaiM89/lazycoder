// Outgoing-only messaging bot connectors for lazycoderd: Slack (Web API
// polling), Discord (REST polling) and Arattai (official REST v4 channel API).
// All use outbound HTTPS only — no inbound port is opened.
#pragma once

#include "service/servicestore.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QPair>
#include <QQueue>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

namespace lazycoder::service {

struct BotHooks {
  std::function<QJsonObject(const QString &prompt, const QString &project, const QString &origin)> onRunTask;
  std::function<QString()> onStatusText;
  std::function<QString()> onProjectsText;
  std::function<QString()> onStopAll;
  std::function<bool(const QString &approvalId, bool approve, const QString &by)> onApproval;
};

// Shared slash-command handling for Slack/Discord (Telegram keeps its own
// pairing-aware handler). Returns the reply text for the chat.
QString handleBotCommand(const QString &platform, const QString &chatId, const QString &text,
                         ServiceStore *store, const BotHooks &hooks);
QStringList parseChannelIds(const QJsonValue &value);
QStringList storedChannelIds(ServiceStore *store, const QString &metaKey);

class SlackConnector : public QObject {
  Q_OBJECT
public:
  explicit SlackConnector(ServiceStore *store, QObject *parent = nullptr);

  void setAccountId(const QString &accountId);
  QString accountId() const { return accountId_; }
  void setDisplayName(const QString &name) { displayName_ = name; }
  QString displayName() const { return displayName_; }
  QString token() const;
  void setToken(const QString &token);
  QStringList channels() const;
  void setChannels(const QStringList &channels);
  void clearConfig();
  bool configured() const;
  QJsonObject status() const;

  void sendMessage(const QString &channel, const QString &text);
  void broadcast(const QString &text);
  bool sendTestMessage(QString *error);
  void start();
  void stop();
  QString handleMessage(const QString &channel, const QString &text);

  BotHooks hooks;

signals:
  void statusChanged();

private:
  void schedulePoll(int ms);
  void poll();
  void pollChannel(const QString &channel);
  void processHistory(const QString &channel, const QJsonObject &root);
  void postMessage(const QString &channel, const QString &text);

  ServiceStore *store_ = nullptr;
  QNetworkAccessManager *network_ = nullptr;
  QTimer *pollTimer_ = nullptr;
  QString accountId_;
  QString displayName_;
  bool running_ = false;
  bool polling_ = false;
  int pendingPolls_ = 0;
  QString lastError_;
  bool lastSendOk_ = false;
  qint64 lastActivityAt_ = 0;
};

class DiscordConnector : public QObject {
  Q_OBJECT
public:
  explicit DiscordConnector(ServiceStore *store, QObject *parent = nullptr);

  void setAccountId(const QString &accountId);
  QString accountId() const { return accountId_; }
  void setDisplayName(const QString &name) { displayName_ = name; }
  QString displayName() const { return displayName_; }
  QString token() const;
  void setToken(const QString &token);
  QStringList channels() const;
  void setChannels(const QStringList &channels);
  void clearConfig();
  bool configured() const;
  QJsonObject status() const;

  void sendMessage(const QString &channel, const QString &text);
  void broadcast(const QString &text);
  bool sendTestMessage(QString *error);
  void start();
  void stop();
  QString handleMessage(const QString &channel, const QString &text);

  BotHooks hooks;

signals:
  void statusChanged();

private:
  void schedulePoll(int ms);
  void poll();
  void pollChannel(const QString &channel);
  void processMessages(const QString &channel, const QJsonArray &messages);
  void postMessage(const QString &channel, const QString &text);

  ServiceStore *store_ = nullptr;
  QNetworkAccessManager *network_ = nullptr;
  QTimer *pollTimer_ = nullptr;
  QString accountId_;
  QString displayName_;
  bool running_ = false;
  bool polling_ = false;
  int pendingPolls_ = 0;
  QString lastError_;
  bool lastSendOk_ = false;
  qint64 lastActivityAt_ = 0;
};

class ArattaiConnector : public QObject {
  Q_OBJECT
public:
  explicit ArattaiConnector(ServiceStore *store, QObject *parent = nullptr);

  void setAccountId(const QString &accountId);
  QString accountId() const { return accountId_; }
  void setDisplayName(const QString &name) { displayName_ = name; }
  QString displayName() const { return displayName_; }
  QString accessToken() const;
  QString clientId() const;
  QString clientSecret() const;
  void setAccessToken(const QString &token);
  void setClientCredentials(const QString &clientId, const QString &clientSecret);
  QStringList channels() const;
  void setChannels(const QStringList &channels);
  void clearConfig();
  bool configured() const;
  QJsonObject status() const;

  void sendMessage(const QString &channel, const QString &text);
  void broadcast(const QString &text);
  bool sendTestMessage(QString *error);
  void start();
  void stop();

  BotHooks hooks;

signals:
  void statusChanged();

private:
  void ensureToken(std::function<void(bool)> done);
  void requestToken(std::function<void(bool)> done);
  void postMessage(const QString &channel, const QString &text);
  void flushQueue();
  void setError(const QString &error, bool sendOk);

  ServiceStore *store_ = nullptr;
  QNetworkAccessManager *network_ = nullptr;
  QString accountId_;
  QString displayName_;
  bool running_ = false;
  bool refreshing_ = false;
  bool lastSendOk_ = false;
  QString lastError_;
  qint64 lastActivityAt_ = 0;
  QQueue<QPair<QString, QString>> pending_;
  QVector<std::function<void(bool)>> tokenWaiters_;
};

} // namespace lazycoder::service
