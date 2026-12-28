// Client for lazycoderd over the per-profile QLocalSocket. Requests are
// JSON lines matched by id; events are pushed by the service.
#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>

#include <functional>

class QLocalSocket;

namespace lazycoder::service {

class ServiceClient : public QObject {
  Q_OBJECT
public:
  explicit ServiceClient(QObject *parent = nullptr);
  ~ServiceClient() override;

  // Connects to the running daemon. Returns false when it is not up.
  bool connectToService(int timeoutMs = 400);
  void connectAsync();
  void disconnectFromService();
  bool isConnected() const;
  static QString socketName();

  using Callback = std::function<void(bool ok, const QJsonObject &result)>;
  void request(const QString &op, const QJsonObject &args, Callback callback = {});
  // Blocking helper for CLI commands and tests. Returns {} on failure.
  QJsonObject requestSync(const QString &op, const QJsonObject &args, int timeoutMs = 4000,
                          bool *ok = nullptr);

signals:
  void connectedChanged(bool connected);
  void eventReceived(const QString &name, const QJsonObject &payload);

private:
  void onReadyRead();
  void sendRaw(const QJsonObject &message);

  QLocalSocket *socket_ = nullptr;
  QByteArray buffer_;
  int nextId_ = 1;
  QHash<int, Callback> pending_;
};

} // namespace lazycoder::service
