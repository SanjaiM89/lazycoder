#pragma once

#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <memory>

#include <functional>

// Minimal deterministic OpenAI-compatible HTTP server for compaction tests.
// Only the network boundary is faked; the real ChatClient/AgentLoop code runs.
class FakeSummaryServer : public QObject {
public:
  struct Reply {
    int status = 200;
    QString content;
    QByteArray rawBody; // optional non-SSE raw body
    int delayMs = 0;
    bool silent = false; // accept request but never respond (timeout test)
  };

  explicit FakeSummaryServer(QObject *parent = nullptr) : QObject(parent)
  {
    connect(&server_, &QTcpServer::newConnection, this, [this] {
      while (QTcpSocket *socket = server_.nextPendingConnection()) {
        auto buffer = std::make_shared<QByteArray>();
        connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer] {
          *buffer += socket->readAll();
          const int headerEnd = int(buffer->indexOf("\r\n\r\n"));
          if (headerEnd < 0) return;
          const QByteArray headers = buffer->left(headerEnd);
          int bodyLength = 0;
          for (const QByteArray &line : headers.split('\n')) {
            if (line.toLower().startsWith("content-length:"))
              bodyLength = line.mid(int(qstrlen("content-length:"))).trimmed().toInt();
          }
          const int total = headerEnd + 4 + bodyLength;
          if (buffer->size() < total) return;
          const QByteArray body = buffer->mid(headerEnd + 4, bodyLength);
          requests_.append(body);
          Reply reply = handler_ ? handler_(body) : defaultReply(body);
          if (reply.silent) return;
          auto sendIt = [socket, reply]() {
            if (!socket || socket->state() != QAbstractSocket::ConnectedState) return;
            QByteArray response;
            if (reply.status == 200 && reply.rawBody.isEmpty()) {
              const QByteArray chunk =
                  QJsonDocument(QJsonObject{
                      {QStringLiteral("choices"),
                       QJsonArray{QJsonObject{{QStringLiteral("delta"),
                                               QJsonObject{{QStringLiteral("content"), reply.content}}},
                                              {QStringLiteral("finish_reason"), QJsonValue::Null}}}}})
                      .toJson(QJsonDocument::Compact);
              const QByteArray end =
                  QByteArrayLiteral("data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
                                    "data: [DONE]\n\n");
              response = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n"
                  + QByteArrayLiteral("data: ") + chunk + QByteArrayLiteral("\n\n") + end;
            } else {
              const QByteArray content = reply.rawBody.isEmpty()
                  ? QByteArrayLiteral("{\"error\":{\"message\":\"request failed\"}}")
                  : reply.rawBody;
              const QByteArray statusText = reply.status == 200 ? QByteArrayLiteral("OK")
                  : reply.status == 400 ? QByteArrayLiteral("Bad Request")
                  : reply.status == 429 ? QByteArrayLiteral("Too Many Requests")
                  : QByteArrayLiteral("Internal Server Error");
              response = "HTTP/1.1 " + QByteArray::number(reply.status) + " " + statusText
                  + "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                  + QByteArray::number(content.size()) + "\r\n\r\n" + content;
            }
            socket->write(response);
            socket->flush();
            socket->disconnectFromHost();
          };
          if (reply.delayMs > 0) {
            QTimer::singleShot(reply.delayMs, socket, sendIt);
          } else {
            sendIt();
          }
        });
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
      }
    });
  }

  bool start() { return server_.listen(QHostAddress::LocalHost, 0); }
  quint16 port() const { return server_.serverPort(); }
  QString baseUrl() const { return QStringLiteral("http://127.0.0.1:%1/v1").arg(port()); }

  void setHandler(std::function<Reply(const QByteArray &)> handler) { handler_ = std::move(handler); }
  void clearRequests() { requests_.clear(); }
  const QList<QByteArray> &requests() const { return requests_; }
  QStringList prompts() const {
    QStringList out;
    for (const QByteArray &body : requests_) {
      const QJsonObject o = QJsonDocument::fromJson(body).object();
      for (const QJsonValue &v : o.value(QStringLiteral("messages")).toArray()) {
        const QJsonObject m = v.toObject();
        if (m.value(QStringLiteral("role")).toString() == QStringLiteral("user"))
          out.append(m.value(QStringLiteral("content")).toString());
      }
    }
    return out;
  }
  QStringList models() const {
    QStringList out;
    for (const QByteArray &body : requests_)
      out.append(QJsonDocument::fromJson(body).object().value(QStringLiteral("model")).toString());
    return out;
  }

  static Reply summaryReply(const QString &text) {
    Reply r;
    r.content = text;
    return r;
  }

private:
  static Reply defaultReply(const QByteArray &) {
    Reply r;
    r.content = QStringLiteral("Goal: preserve work. Decisions: keep history. Files: src/a.cpp. "
                               "State: compacted. Errors: none. Open questions: none. "
                               "Next steps: continue. Commands: npm test. Paths: /tmp/a.");
    return r;
  }

  QTcpServer server_;
  std::function<Reply(const QByteArray &)> handler_;
  QList<QByteArray> requests_;
};
