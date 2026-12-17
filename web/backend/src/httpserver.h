// Minimal HTTP/1.1 server on QTcpServer: routes requests to handlers and
// lets a handler stream a response (SSE) back through the socket.
#pragma once

#include <QHash>
#include <QObject>
#include <QString>

#include <functional>

class QTcpServer;
class QTcpSocket;

namespace lcweb {

struct Request {
  QString method;
  QString path;
  QHash<QString, QString> headers; // lower-case keys
  QByteArray body;
  QString query(const QString &key) const;
};

// A response can be written incrementally (streaming) or all at once.
class Response {
public:
  explicit Response(QTcpSocket *socket) : socket_(socket) {}
  // Writes the status line + headers once; subsequent calls stream body
  // bytes (chunked for streaming responses).
  void begin(int status, const QByteArray &contentType,
             const QHash<QString, QString> &extraHeaders = {});
  void write(const QByteArray &bytes);
  void end();
  bool started() const { return started_; }

private:
  QTcpSocket *socket_;
  bool started_ = false;
  bool chunked_ = false;
  bool ended_ = false;
};

class HttpServer : public QObject {
  Q_OBJECT
public:
  using Handler = std::function<void(const Request &, Response &)>;
  explicit HttpServer(QObject *parent = nullptr);
  bool listen(quint16 port);
  void route(const QString &method, const QString &path, Handler handler);
  // Longest-prefix fallback for a path prefix (any method).
  void routePrefix(const QString &prefix, Handler handler);
  quint16 port() const;

private:
  void onConnection();
  void handle(QTcpSocket *socket, const QByteArray &raw);
  QTcpServer *server_;
  QHash<QString, Handler> routes_; // "METHOD /path"
  QVector<QPair<QString, Handler>> prefixRoutes_;
};

} // namespace lcweb
