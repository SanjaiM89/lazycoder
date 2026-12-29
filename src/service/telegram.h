// Telegram connector for lazycoderd: outgoing long polling only (no inbound
// port), one-time pairing code shown on the desktop, paired chat ids only.
#pragma once

#include "service/servicestore.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class QNetworkAccessManager;
class QTimer;

namespace lazycoder::service {

class TelegramConnector : public QObject {
  Q_OBJECT
public:
  explicit TelegramConnector(ServiceStore *store, QObject *parent = nullptr);

  void setAccountId(const QString &accountId);
  QString accountId() const { return accountId_; }
  void setDisplayName(const QString &name) { displayName_ = name; }
  QString displayName() const { return displayName_; }
  QString token() const;
  void setToken(const QString &token);
  bool configured() const { return !token().isEmpty(); }

  QVector<QJsonObject> chats() const;
  void clearConfig();
  QString generatePairingCode();
  void clearPairing();
  bool pairWithCode(const QString &code, const QString &chatId, const QString &label);
  bool chatAllowed(const QString &chatId) const;
  bool removeChat(const QString &chatId);
  QJsonObject status() const;

  void sendMessage(const QString &chatId, const QString &text, const QJsonArray &keyboard = {});
  void broadcast(const QString &text, const QJsonArray &keyboard = {});
  bool sendTestMessage(QString *error);
  void start();
  void stop();
  void processUpdate(const QJsonObject &update);
  // Visible for tests: handle one message from an already-allowed chat.
  QString handleMessage(const QString &chatId, const QString &text);

  std::function<QJsonObject(const QString &prompt, const QString &project, const QString &origin)> onRunTask;
  std::function<QString()> onStatusText;
  std::function<QString()> onProjectsText;
  std::function<QString()> onStopAll;
  std::function<bool(const QString &approvalId, bool approve, const QString &by)> onApproval;

signals:
  void statusChanged();

private:
  void poll();
  void onPollFinished(const QByteArray &data);
  void handleCallback(const QJsonObject &callback);
  QString scopedMeta(const QString &base) const;
  bool addChat(const QString &chatId, const QString &label);

  ServiceStore *store_ = nullptr;
  QNetworkAccessManager *network_ = nullptr;
  QTimer *pollTimer_ = nullptr;
  QString accountId_;
  QString displayName_;
  bool polling_ = false;
  qint64 offset_ = 0;
};

} // namespace lazycoder::service
