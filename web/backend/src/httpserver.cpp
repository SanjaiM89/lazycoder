#include "httpserver.h"

#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>
#include <QUrlQuery>

namespace lcweb {

QString Request::query(const QString &key) const
{
  return QUrlQuery(QUrl(path).query()).queryItemValue(key, QUrl::FullyDecoded);
}

void Response::begin(int status, const QByteArray &contentType,
                     const QHash<QString, QString> &extraHeaders)
{
  if (started_) return;
  started_ = true;
  if (!socket_) return;
  const char *reason = status == 200 ? "OK" : status == 201 ? "Created"
      : status == 204 ? "No Content"
      : status == 400 ? "Bad Request" : status == 401 ? "Unauthorized"
      : status == 403 ? "Forbidden" : status == 404 ? "Not Found"
      : status == 405 ? "Method Not Allowed" : status == 409 ? "Conflict"
      : status == 413 ? "Payload Too Large"
      : status == 500 ? "Internal Server Error" : status == 502 ? "Bad Gateway"
      : "Error";
  QByteArray head = "HTTP/1.1 " + QByteArray::number(status) + ' ' + reason + "\r\n";
  head += "Content-Type: " + contentType + "\r\n";
  head += "Access-Control-Allow-Origin: *\r\n";
  head += "Access-Control-Allow-Headers: content-type, authorization, x-lazycoder-base-url, x-lazycoder-api-key, x-lazycoder-engine, x-lazycoder-model, x-lazycoder-session-id, x-lazycoder-user-token\r\n";
  head += "Access-Control-Allow-Methods: GET, POST, PATCH, DELETE, OPTIONS\r\n";
  head += "Access-Control-Expose-Headers: Content-Disposition\r\n";
  for (auto it = extraHeaders.constBegin(); it != extraHeaders.constEnd(); ++it) {
    head += it.key().toUtf8() + ": " + it.value().toUtf8() + "\r\n";
  }
  if (contentType.startsWith("text/event-stream")
      || extraHeaders.value(QStringLiteral("Transfer-Encoding")) == QStringLiteral("chunked")) {
    chunked_ = true;
    head += "Transfer-Encoding: chunked\r\n";
  }
  head += "Connection: close\r\n\r\n";
  socket_->write(head);
}

void Response::write(const QByteArray &bytes)
{
  if (!started_ || ended_ || bytes.isEmpty() || !socket_) return;
  if (chunked_) {
    socket_->write(QByteArray::number(bytes.size(), 16) + "\r\n");
    socket_->write(bytes);
    socket_->write("\r\n");
  } else {
    socket_->write(bytes);
  }
}

void Response::end()
{
  if (!started_ || ended_) return;
  ended_ = true;
  if (!socket_) return;
  if (chunked_) socket_->write("0\r\n\r\n");
  socket_->disconnectFromHost();
}

HttpServer::HttpServer(QObject *parent) : QObject(parent)
{
  server_ = new QTcpServer(this);
  connect(server_, &QTcpServer::newConnection, this, &HttpServer::onConnection);
}

bool HttpServer::listen(quint16 port)
{
  return server_->listen(QHostAddress::Any, port);
}

quint16 HttpServer::port() const
{
  return server_->serverPort();
}

void HttpServer::route(const QString &method, const QString &path, Handler handler)
{
  routes_.insert(method + QLatin1Char(' ') + path, std::move(handler));
}

void HttpServer::routePrefix(const QString &prefix, Handler handler)
{
  prefixRoutes_.append({prefix, std::move(handler)});
}

void HttpServer::onConnection()
{
  while (QTcpSocket *socket = server_->nextPendingConnection()) {
    auto buffer = std::make_shared<QByteArray>();
    connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer] {
      buffer->append(socket->readAll());
      const int headerEnd = buffer->indexOf("\r\n\r\n");
      if (headerEnd < 0) return;
      int contentLength = 0;
      for (const QByteArray &line : buffer->left(headerEnd).split('\n')) {
        const QByteArray trimmed = line.trimmed();
        if (trimmed.toLower().startsWith("content-length:"))
          contentLength = trimmed.mid(15).trimmed().toInt();
      }
      if (buffer->size() < headerEnd + 4 + contentLength) return; // wait for body
      handle(socket, *buffer);
    });
    connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
  }
}

void HttpServer::handle(QTcpSocket *socket, const QByteArray &raw)
{
  const int headerEnd = raw.indexOf("\r\n\r\n");
  const QList<QByteArray> lines = raw.left(headerEnd).split('\r');
  const QList<QByteArray> firstLine = lines.value(0).split(' ');
  Request request;
  request.method = QString::fromUtf8(firstLine.value(0));
  request.path = QString::fromUtf8(firstLine.value(1));
  for (int i = 1; i < lines.size(); ++i) {
    const QByteArray &line = lines.at(i);
    if (line.trimmed().isEmpty()) continue;
    const int colon = line.indexOf(':');
    if (colon <= 0) continue;
    request.headers.insert(QString::fromUtf8(line.left(colon)).trimmed().toLower(),
                           QString::fromUtf8(line.mid(colon + 1)).trimmed());
  }
  request.body = raw.mid(headerEnd + 4);
  Response response(socket);
  if (request.method == QLatin1String("OPTIONS")) {
    response.begin(204, "text/plain");
    response.end();
    return;
  }
  const QString barePath = request.path.section(QLatin1Char('?'), 0, 0);
  if (auto it = routes_.constFind(request.method + QLatin1Char(' ') + barePath); it != routes_.constEnd()) {
    it.value()(request, response);
  } else if (auto pit = std::find_if(prefixRoutes_.begin(), prefixRoutes_.end(),
                                    [&](const auto &entry) { return barePath.startsWith(entry.first); });
             pit != prefixRoutes_.end()) {
    pit->second(request, response);
  } else {
    response.begin(404, "application/json");
    response.write(R"({"error":"not found"})");
    response.end();
    return;
  }
}

} // namespace lcweb
