#include "service/serviceclient.h"

#include "service/servicecore.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QTimer>

namespace lazycoder::service {

ServiceClient::ServiceClient(QObject *parent) : QObject(parent), socket_(new QLocalSocket(this))
{
  connect(socket_, &QLocalSocket::connected, this, [this] { emit connectedChanged(true); });
  connect(socket_, &QLocalSocket::disconnected, this, [this] {
    // Fail every in-flight request so callers never hang on a dead service.
    const auto callbacks = pending_;
    pending_.clear();
    for (auto it = callbacks.constBegin(); it != callbacks.constEnd(); ++it)
      if (it.value()) it.value()(false, QJsonObject{{QStringLiteral("error"), QStringLiteral("Service disconnected")}});
    emit connectedChanged(false);
  });
  connect(socket_, &QLocalSocket::readyRead, this, &ServiceClient::onReadyRead);
  connect(socket_, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError) {
    if (socket_->state() == QLocalSocket::UnconnectedState) emit connectedChanged(false);
  });
}

ServiceClient::~ServiceClient()
{
  disconnectFromService();
}

QString ServiceClient::socketName()
{
  return serviceSocketName();
}

bool ServiceClient::connectToService(int timeoutMs)
{
  if (socket_->state() == QLocalSocket::ConnectedState) return true;
  socket_->abort();
  socket_->connectToServer(socketName());
  return socket_->waitForConnected(timeoutMs);
}

void ServiceClient::connectAsync()
{
  if (socket_->state() == QLocalSocket::ConnectedState ||
      socket_->state() == QLocalSocket::ConnectingState)
    return;
  socket_->connectToServer(socketName());
}

void ServiceClient::disconnectFromService()
{
  if (socket_->state() != QLocalSocket::UnconnectedState) socket_->disconnectFromServer();
}

bool ServiceClient::isConnected() const
{
  return socket_->state() == QLocalSocket::ConnectedState;
}

void ServiceClient::sendRaw(const QJsonObject &message)
{
  if (!isConnected()) return;
  socket_->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
  socket_->flush();
}

void ServiceClient::request(const QString &op, const QJsonObject &args, Callback callback)
{
  if (!isConnected()) {
    if (callback) callback(false, QJsonObject{{QStringLiteral("error"), QStringLiteral("Service offline")}});
    return;
  }
  const int id = nextId_++;
  if (callback) pending_.insert(id, callback);
  sendRaw(QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("op"), op},
                      {QStringLiteral("args"), args}});
}

QJsonObject ServiceClient::requestSync(const QString &op, const QJsonObject &args, int timeoutMs,
                                       bool *ok)
{
  if (ok) *ok = false;
  if (!isConnected() && !connectToService(300)) return {};
  QEventLoop loop;
  QTimer timer;
  timer.setSingleShot(true);
  QJsonObject result;
  bool success = false;
  bool done = false;
  request(op, args, [&](bool okReply, const QJsonObject &reply) {
    success = okReply;
    result = reply;
    done = true;
    loop.quit();
  });
  connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  if (!done) {
    timer.start(timeoutMs);
    loop.exec();
  }
  if (ok) *ok = success;
  return result;
}

void ServiceClient::onReadyRead()
{
  buffer_ += socket_->readAll();
  int newline;
  while ((newline = buffer_.indexOf('\n')) >= 0) {
    const QByteArray line = buffer_.left(newline).trimmed();
    buffer_.remove(0, newline + 1);
    if (line.isEmpty()) continue;
    const QJsonObject message = QJsonDocument::fromJson(line).object();
    if (message.contains(QStringLiteral("event"))) {
      const QString name = message.value(QStringLiteral("event")).toString();
      QJsonObject payload = message;
      payload.remove(QStringLiteral("event"));
      emit eventReceived(name, payload);
      continue;
    }
    const int id = message.value(QStringLiteral("id")).toInt(-1);
    auto it = pending_.find(id);
    if (it == pending_.end()) continue;
    const Callback callback = it.value();
    pending_.erase(it);
    if (callback) callback(message.value(QStringLiteral("ok")).toBool(), message);
  }
}

} // namespace lazycoder::service
