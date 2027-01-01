#include "agent/mcpclient.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkInterface>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

#include <functional>

using namespace lazycoder;

namespace {

// Minimal in-process Streamable HTTP MCP endpoint. One request per
// connection (Connection: close) keeps framing trivial while still exercising
// real HTTP, session headers, JSON and SSE responses, and custom headers.
class MockMcpHttpServer : public QObject {
  Q_OBJECT
public:
  enum class ToolMode { Json, Sse };

  explicit MockMcpHttpServer(QObject *parent = nullptr) : QObject(parent)
  {
    connect(&server_, &QTcpServer::newConnection, this, [this] {
      while (server_.hasPendingConnections()) {
        QTcpSocket *socket = server_.nextPendingConnection();
        auto *buffer = new QByteArray;
        connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer] {
          buffer->append(socket->readAll());
          const int headerEnd = buffer->indexOf("\r\n\r\n");
          if (headerEnd < 0) return;
          const QByteArray headerBlock = buffer->left(headerEnd);
          int contentLength = 0;
          for (const QByteArray &line : headerBlock.split('\n')) {
            if (line.toLower().startsWith("content-length:"))
              contentLength = line.mid(15).trimmed().toInt();
          }
          const QByteArray body = buffer->mid(headerEnd + 4);
          if (body.size() < contentLength) return;
          handle(socket, headerBlock, body.left(contentLength));
          socket->disconnectFromHost();
        });
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QTcpSocket::disconnected, this, [buffer] { delete buffer; });
      }
    });
    QVERIFY(server_.listen(QHostAddress::LocalHost, 0));
  }

  QString url() const
  {
    return QStringLiteral("http://127.0.0.1:%1/mcp").arg(server_.serverPort());
  }

  ToolMode toolMode = ToolMode::Json;
  QByteArray imageBytes = QByteArray::fromHex("89504e470d0a1a0a");
  QString imageMime = QStringLiteral("image/png");
  int initializeCount = 0;
  int notificationCount = 0;
  bool sawCustomHeader = false;
  bool sawContentType = false;
  bool sawAccept = false;
  bool sawSessionOnToolCall = false;
  bool sawProtocolVersion = false;
  int unauthorizedCount = 0;

private:
  void handle(QTcpSocket *socket, const QByteArray &headers, const QByteArray &body)
  {
    const QList<QByteArray> lines = headers.split('\n');
    QHash<QByteArray, QByteArray> map;
    for (const QByteArray &line : lines.mid(1)) {
      const int colon = line.indexOf(':');
      if (colon > 0) map.insert(line.left(colon).trimmed().toLower(),
                                line.mid(colon + 1).trimmed());
    }
    if (map.value("x-test-key") == "secret") sawCustomHeader = true;
    if (map.value("content-type").toLower().contains("application/json")) sawContentType = true;
    const QByteArray accept = map.value("accept").toLower();
    if (accept.contains("application/json") && accept.contains("text/event-stream")) sawAccept = true;
    if (map.value("mcp-protocol-version") == "2024-11-05") sawProtocolVersion = true;

    const QJsonObject message = QJsonDocument::fromJson(body).object();
    const QString method = message.value(QStringLiteral("method")).toString();
    const QJsonValue id = message.value(QStringLiteral("id"));
    const QJsonObject params = message.value(QStringLiteral("params")).toObject();

    if (method == QStringLiteral("initialize")) {
      ++initializeCount;
      if (map.value("x-test-key") != "secret") {
        ++unauthorizedCount;
        send(socket, 401, "application/json", QByteArrayLiteral("{\"error\":\"unauthorized\"}"));
        return;
      }
      send(socket, 200, "application/json",
           QJsonDocument(QJsonObject{
                             {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                             {QStringLiteral("id"), id},
                             {QStringLiteral("result"),
                              QJsonObject{{QStringLiteral("protocolVersion"), QStringLiteral("2024-11-05")},
                                          {QStringLiteral("capabilities"), QJsonObject{}},
                                          {QStringLiteral("serverInfo"),
                                           QJsonObject{{QStringLiteral("name"), QStringLiteral("http-mock")},
                                                       {QStringLiteral("version"), QStringLiteral("1")}}}}}})
               .toJson(QJsonDocument::Compact),
           "Mcp-Session-Id: sess-abc123\r\n");
      return;
    }
    if (method == QStringLiteral("notifications/initialized")) {
      ++notificationCount;
      send(socket, 202, "application/json", QByteArray());
      return;
    }
    const bool hasSession = map.value("mcp-session-id") == "sess-abc123";
    if (method == QStringLiteral("tools/list")) {
      send(socket, 200, "application/json",
           QJsonDocument(QJsonObject{
                             {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                             {QStringLiteral("id"), id},
                             {QStringLiteral("result"),
                              QJsonObject{{QStringLiteral("tools"),
                                           QJsonArray{QJsonObject{
                                               {QStringLiteral("name"), QStringLiteral("shot")},
                                               {QStringLiteral("description"), QStringLiteral("Screenshot")},
                                               {QStringLiteral("inputSchema"),
                                                QJsonObject{{QStringLiteral("type"), QStringLiteral("object")}}}}}}}}})
               .toJson(QJsonDocument::Compact));
      return;
    }
    if (method == QStringLiteral("tools/call")) {
      sawSessionOnToolCall = hasSession;
      const QString tool = params.value(QStringLiteral("name")).toString();
      Q_UNUSED(tool);
      const QJsonArray content{
          QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                      {QStringLiteral("text"), QStringLiteral("captured")}},
          QJsonObject{{QStringLiteral("type"), QStringLiteral("image")},
                      {QStringLiteral("data"), QString::fromLatin1(imageBytes.toBase64())},
                      {QStringLiteral("mimeType"), imageMime}}};
      const QJsonObject result{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                               {QStringLiteral("id"), id},
                               {QStringLiteral("result"),
                                QJsonObject{{QStringLiteral("content"), content}}}};
      if (toolMode == ToolMode::Sse) {
        const QByteArray event = "event: message\ndata: "
            + QJsonDocument(result).toJson(QJsonDocument::Compact) + "\n\n";
        send(socket, 200, "text/event-stream", event);
      } else {
        send(socket, 200, "application/json; charset=utf-8",
             QJsonDocument(result).toJson(QJsonDocument::Compact));
      }
      return;
    }
    send(socket, 200, "application/json",
         QJsonDocument(QJsonObject{
                           {QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                           {QStringLiteral("id"), id},
                           {QStringLiteral("error"),
                            QJsonObject{{QStringLiteral("code"), -32601},
                                        {QStringLiteral("message"), QStringLiteral("unknown method")}}}})
             .toJson(QJsonDocument::Compact));
  }

  void send(QTcpSocket *socket, int status, const QByteArray &contentType, const QByteArray &body,
            const QByteArray &extraHeaders = QByteArray())
  {
    QByteArray response = "HTTP/1.1 " + QByteArray::number(status) + " Ready\r\n";
    response += "Content-Type: " + contentType + "\r\n";
    response += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    response += "Connection: close\r\n";
    response += extraHeaders;
    response += "\r\n";
    response += body;
    socket->write(response);
    socket->flush();
  }

  QTcpServer server_;
};

} // namespace

class TestMcpHttp : public QObject {
  Q_OBJECT
private slots:
  void streamableHttpJsonAndSseWithImage()
  {
    for (const MockMcpHttpServer::ToolMode mode :
         {MockMcpHttpServer::ToolMode::Json, MockMcpHttpServer::ToolMode::Sse}) {
      MockMcpHttpServer server;
      server.toolMode = mode;
      McpServerConfig config;
      config.name = QStringLiteral("remote");
      config.url = server.url();
      config.headers = QJsonObject{{QStringLiteral("X-Test-Key"), QStringLiteral("secret")}};
      McpClient client(config);

      QVector<McpTool> tools;
      bool gotTools = false;
      connect(&client, &McpClient::toolsListed, this,
              [&](const QString &name, const QVector<McpTool> &list) {
                QCOMPARE(name, QStringLiteral("remote"));
                tools = list;
                gotTools = true;
              });
      QString output;
      bool resultOk = false;
      bool gotResult = false;
      QByteArray imageData;
      QString imageMime;
      connect(&client, &McpClient::toolResult, this,
              [&](const QString &, const QString &, const QString &text, bool ok, int,
                  const QByteArray &data, const QString &mime) {
                output = text;
                resultOk = ok;
                imageData = data;
                imageMime = mime;
                gotResult = true;
              });
      connect(&client, &McpClient::failed, this, [](const QString &, const QString &message) {
        qWarning("mcp http failed: %s", qPrintable(message));
      });

      client.start();
      QTRY_VERIFY_WITH_TIMEOUT(gotTools, 8000);
      QCOMPARE(tools.size(), 1);
      QCOMPARE(tools.first().name, QStringLiteral("shot"));
      QCOMPARE(server.initializeCount, 1);
      QCOMPARE(server.notificationCount, 1);
      QVERIFY(server.sawCustomHeader);
      QVERIFY(server.sawContentType);
      QVERIFY(server.sawAccept);
      QVERIFY(server.sawProtocolVersion);
      QCOMPARE(server.unauthorizedCount, 0);

      const int id = client.callTool(QStringLiteral("shot"), QJsonObject{});
      QVERIFY(id >= 0);
      QTRY_VERIFY_WITH_TIMEOUT(gotResult, 8000);
      QVERIFY(resultOk);
      QCOMPARE(output, QStringLiteral("captured"));
      QCOMPARE(imageData, server.imageBytes);
      QCOMPARE(imageMime, server.imageMime);
      QVERIFY(server.sawSessionOnToolCall);
      client.stop();
    }
  }

  void httpErrorAndMissingSession()
  {
    MockMcpHttpServer server;
    McpServerConfig config;
    config.name = QStringLiteral("remote");
    config.url = server.url();
    // No custom key: initialize fails with 401.
    McpClient client(config);
    QString failure;
    bool failed = false;
    connect(&client, &McpClient::failed, this, [&](const QString &, const QString &message) {
      failure = message;
      failed = true;
    });
    client.start();
    QTRY_VERIFY_WITH_TIMEOUT(failed, 8000);
    QVERIFY2(failure.contains(QStringLiteral("401")), qPrintable(failure));
    QCOMPARE(server.unauthorizedCount, 1);
    QVERIFY(client.callTool(QStringLiteral("shot"), QJsonObject{}) < 0);
    client.stop();
  }
};

QTEST_MAIN(TestMcpHttp)
#include "test_mcp_http.moc"
