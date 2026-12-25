#include "core/backgroundgenerator.h"

#include <QBuffer>
#include <QColor>
#include <QElapsedTimer>
#include <QFile>
#include <QHostAddress>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

#include <functional>

using namespace lazycoder;

namespace {

QByteArray pngBytes(const QColor &color = QColor(40, 110, 200))
{
  QImage image(12, 8, QImage::Format_RGB32);
  image.fill(color);
  QByteArray bytes;
  QBuffer buffer(&bytes);
  buffer.open(QIODevice::WriteOnly);
  image.save(&buffer, "PNG");
  return bytes;
}

QByteArray httpReply(int status, const QByteArray &contentType, const QByteArray &body)
{
  QByteArray reason = "OK";
  if (status == 400) reason = "Bad Request";
  else if (status == 401) reason = "Unauthorized";
  else if (status == 500) reason = "Internal Server Error";
  QByteArray reply = "HTTP/1.1 " + QByteArray::number(status) + " " + reason + "\r\n";
  reply += "Content-Type: " + contentType + "\r\n";
  reply += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
  reply += "Connection: close\r\n\r\n";
  reply += body;
  return reply;
}

bool decodeChunked(const QByteArray &raw, QByteArray *out)
{
  out->clear();
  int pos = 0;
  while (true) {
    const int lineEnd = raw.indexOf("\r\n", pos);
    if (lineEnd < 0) return false;
    bool ok = false;
    const int size = raw.mid(pos, lineEnd - pos).split(';').first().trimmed().toInt(&ok, 16);
    if (!ok || size < 0) return false;
    pos = lineEnd + 2;
    if (size == 0) return true;
    if (raw.size() < pos + size + 2) return false;
    out->append(raw.mid(pos, size));
    pos += size + 2;
  }
}

struct CapturedRequest {
  QByteArray method;
  QByteArray path;
  QByteArray headers;
  QByteArray body;
};

// Minimal HTTP server so the real QNetworkAccessManager path is exercised
// without talking to an external API. Returning an empty response stalls the
// connection (used for cancellation/timeout tests).
class LocalHttpServer : public QObject {
public:
  using Handler = std::function<QByteArray(const CapturedRequest &, int index)>;

  explicit LocalHttpServer(QObject *parent = nullptr) : QObject(parent)
  {
    connect(&server_, &QTcpServer::newConnection, this, [this] {
      while (QTcpSocket *socket = server_.nextPendingConnection()) {
        auto buffer = std::make_shared<QByteArray>();
        auto handled = std::make_shared<bool>(false);
        connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer, handled] {
          if (*handled) return;
          buffer->append(socket->readAll());
          const int headerEnd = int(buffer->indexOf("\r\n\r\n"));
          if (headerEnd < 0) return;
          const QByteArray headers = buffer->left(headerEnd);
          QByteArray body;
          if (headers.toLower().contains("transfer-encoding: chunked")) {
            if (!decodeChunked(buffer->mid(headerEnd + 4), &body)) return;
          } else {
            int contentLength = 0;
            for (const QByteArray &line : headers.split('\n')) {
              const QByteArray trimmed = line.trimmed();
              if (trimmed.toLower().startsWith("content-length:"))
                contentLength = trimmed.mid(15).trimmed().toInt();
            }
            if (buffer->size() < headerEnd + 4 + contentLength) return;
            body = buffer->mid(headerEnd + 4, contentLength);
          }
          *handled = true;
          CapturedRequest req;
          const QList<QByteArray> lines = headers.split('\n');
          if (!lines.isEmpty()) {
            const QList<QByteArray> first = lines.first().trimmed().split(' ');
            if (first.size() >= 2) {
              req.method = first[0];
              req.path = first[1];
            }
          }
          req.headers = headers;
          req.body = body;
          requests_.append(req);
          const QByteArray response =
              handler_ ? handler_(req, int(requests_.size()) - 1) : QByteArray();
          if (response.isEmpty()) return; // stalled
          socket->write(response);
          socket->disconnectFromHost();
        });
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
      }
    });
  }

  bool listen() { return server_.listen(QHostAddress::LocalHost, 0); }
  QString baseUrl() const
  {
    return QStringLiteral("http://127.0.0.1:%1/v1").arg(server_.serverPort());
  }
  QString rootUrl() const
  {
    return QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort());
  }
  void setHandler(Handler handler) { handler_ = std::move(handler); }
  const QVector<CapturedRequest> &requests() const { return requests_; }

private:
  QTcpServer server_;
  Handler handler_;
  QVector<CapturedRequest> requests_;
};

} // namespace

class TestBackgroundGenerator : public QObject {
  Q_OBJECT
private slots:
  void endpointResolution()
  {
    QCOMPARE(BackgroundGenerator::endpointUrl(QStringLiteral("https://api.openai.com/v1"), false),
             QStringLiteral("https://api.openai.com/v1/images/generations"));
    QCOMPARE(BackgroundGenerator::endpointUrl(QStringLiteral("https://api.openai.com/v1/"), true),
             QStringLiteral("https://api.openai.com/v1/images/edits"));
    QCOMPARE(BackgroundGenerator::endpointUrl(QStringLiteral("https://example.test/v1/images"), false),
             QStringLiteral("https://example.test/v1/images/generations"));
    QCOMPARE(BackgroundGenerator::endpointUrl(
                 QStringLiteral("https://example.test/v1/images/generations"), true),
             QStringLiteral("https://example.test/v1/images/edits"));
    QCOMPARE(BackgroundGenerator::endpointUrl(QStringLiteral("https://example.test/v1/images/edits"),
                                              false),
             QStringLiteral("https://example.test/v1/images/generations"));
    QVERIFY(BackgroundGenerator::endpointUrl(QString(), false).isEmpty());
  }

  void payloadOmitsResponseFormat()
  {
    BackgroundGenerationRequest request;
    request.model = QStringLiteral("  gpt-image-1  ");
    request.prompt = QStringLiteral("  misty forest  ");
    const QJsonObject body = BackgroundGenerator::generationPayload(request);
    QCOMPARE(body.value(QStringLiteral("model")).toString(), QStringLiteral("gpt-image-1"));
    QCOMPARE(body.value(QStringLiteral("prompt")).toString(), QStringLiteral("misty forest"));
    QCOMPARE(body.value(QStringLiteral("n")).toInt(), 1);
    QVERIFY(!body.contains(QStringLiteral("response_format")));
    QVERIFY(!body.contains(QStringLiteral("size")));
  }

  void parsesBase64DataAndUrlResponses()
  {
    const QByteArray png = pngBytes();
    QVERIFY(!png.isEmpty());

    const QJsonObject b64{{QStringLiteral("data"),
                           QJsonArray{QJsonObject{{QStringLiteral("b64_json"),
                                                   QString::fromLatin1(png.toBase64())},
                                                  {QStringLiteral("revised_prompt"),
                                                   QStringLiteral("refined")}}}}};
    BackgroundGenerationResult parsed = BackgroundGenerator::parseImageResponse(
        QJsonDocument(b64).toJson(QJsonDocument::Compact));
    QVERIFY(parsed.ok);
    QCOMPARE(parsed.imageBytes, png);
    QCOMPARE(parsed.revisedPrompt, QStringLiteral("refined"));

    // Some compatible endpoints return a data: URL in b64_json.
    const QJsonObject dataUrl{
        {QStringLiteral("data"),
         QJsonArray{QJsonObject{
             {QStringLiteral("b64_json"),
              QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64())}}}}};
    parsed = BackgroundGenerator::parseImageResponse(
        QJsonDocument(dataUrl).toJson(QJsonDocument::Compact));
    QVERIFY(parsed.ok);
    QCOMPARE(parsed.imageBytes, png);
    QCOMPARE(parsed.mimeType, QStringLiteral("image/png"));

    // A data: URL in the url field is decoded too.
    const QJsonObject urlData{
        {QStringLiteral("data"),
         QJsonArray{QJsonObject{
             {QStringLiteral("url"),
              QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64())}}}}};
    parsed = BackgroundGenerator::parseImageResponse(
        QJsonDocument(urlData).toJson(QJsonDocument::Compact));
    QVERIFY(parsed.ok);
    QCOMPARE(parsed.imageBytes, png);

    // A remote URL is returned for the caller to download.
    const QJsonObject remote{
        {QStringLiteral("data"),
         QJsonArray{QJsonObject{{QStringLiteral("url"),
                                 QStringLiteral("https://images.example/a.png")}}}}};
    parsed = BackgroundGenerator::parseImageResponse(
        QJsonDocument(remote).toJson(QJsonDocument::Compact));
    QVERIFY(parsed.ok);
    QVERIFY(parsed.imageBytes.isEmpty());
    QCOMPARE(parsed.imageUrl, QStringLiteral("https://images.example/a.png"));
  }

  void parsesApiErrorsAndInvalidResponses()
  {
    QVERIFY(!BackgroundGenerator::parseImageResponse(QByteArray()).ok);
    QVERIFY(!BackgroundGenerator::parseImageResponse("not json").ok);

    BackgroundGenerationResult result = BackgroundGenerator::parseImageResponse(
        QByteArrayLiteral("{\"error\":{\"message\":\"Incorrect API key provided\"}}"));
    QVERIFY(!result.ok);
    QCOMPARE(result.error, QStringLiteral("Incorrect API key provided"));

    result = BackgroundGenerator::parseImageResponse(QByteArrayLiteral("{\"data\":[]}"));
    QVERIFY(!result.ok);
    QVERIFY(!result.error.isEmpty());

    result = BackgroundGenerator::parseImageResponse(
        QByteArrayLiteral("{\"data\":[{\"url\":\"file:///etc/passwd\"}]}"));
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("invalid image URL")));

    result = BackgroundGenerator::parseImageResponse(
        QByteArrayLiteral("{\"data\":[{\"b64_json\":\"\"}]}"));
    QVERIFY(!result.ok);
  }

  void rejectsInvalidRequestsBeforeNetwork()
  {
    BackgroundGenerationRequest request;
    request.baseUrl = QStringLiteral("http://127.0.0.1:1/v1");
    request.model = QStringLiteral("gpt-image-1");

    request.prompt.clear();
    BackgroundGenerationResult result = BackgroundGenerator::generate(request, 1000);
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("Describe")));

    request.prompt = QStringLiteral("a lake");
    request.model.clear();
    result = BackgroundGenerator::generate(request, 1000);
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("image model")));

    request.model = QStringLiteral("gpt-image-1");
    request.baseUrl.clear();
    result = BackgroundGenerator::generate(request, 1000);
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("endpoint")));

    request.baseUrl = QStringLiteral("ftp://example.test/v1");
    result = BackgroundGenerator::generate(request, 1000);
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("not a valid")));

    request.baseUrl = QStringLiteral("http://127.0.0.1:1/v1");
    request.useReference = true;
    request.referencePath = QStringLiteral("/does/not/exist.webp");
    result = BackgroundGenerator::generate(request, 1000);
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("reference")));
  }

  void generationUsesOpenAiCompatibleJsonRequest()
  {
    const QByteArray png = pngBytes();
    LocalHttpServer server;
    QVERIFY(server.listen());
    server.setHandler([png](const CapturedRequest &, int) {
      const QJsonObject body{
          {QStringLiteral("data"),
           QJsonArray{QJsonObject{{QStringLiteral("b64_json"),
                                   QString::fromLatin1(png.toBase64())}}}}};
      return httpReply(200, "application/json", QJsonDocument(body).toJson(QJsonDocument::Compact));
    });

    BackgroundGenerationRequest request;
    request.baseUrl = server.baseUrl();
    request.apiKey = QStringLiteral("sk-test");
    request.model = QStringLiteral("gpt-image-1");
    request.prompt = QStringLiteral("a calm lake at dawn");
    const BackgroundGenerationResult result = BackgroundGenerator::generate(request, 10000);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.imageBytes, png);

    QCOMPARE(server.requests().size(), 1);
    const CapturedRequest &req = server.requests().first();
    QCOMPARE(req.method, QByteArray("POST"));
    QCOMPARE(req.path, QByteArray("/v1/images/generations"));
    const QByteArray lowerHeaders = req.headers.toLower();
    QVERIFY(lowerHeaders.contains("authorization: bearer sk-test"));
    QVERIFY(lowerHeaders.contains("content-type: application/json"));
    const QJsonObject body = QJsonDocument::fromJson(req.body).object();
    QCOMPARE(body.value(QStringLiteral("model")).toString(), QStringLiteral("gpt-image-1"));
    QCOMPARE(body.value(QStringLiteral("prompt")).toString(),
             QStringLiteral("a calm lake at dawn"));
    QCOMPARE(body.value(QStringLiteral("n")).toInt(), 1);
    QVERIFY(!body.contains(QStringLiteral("response_format")));
  }

  void referenceEditUsesMultipartAndDownloadsUrlWithoutKey()
  {
    const QByteArray png = pngBytes(QColor(180, 60, 40));
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString referencePath = dir.filePath(QStringLiteral("reference.png"));
    QFile reference(referencePath);
    QVERIFY(reference.open(QIODevice::WriteOnly));
    QCOMPARE(reference.write(png), qint64(png.size()));
    reference.close();

    LocalHttpServer server;
    QVERIFY(server.listen());
    server.setHandler([png, &server](const CapturedRequest &, int index) {
      if (index == 0) {
        const QJsonObject body{
            {QStringLiteral("data"),
             QJsonArray{QJsonObject{{QStringLiteral("url"),
                                     server.rootUrl() + QStringLiteral("/generated.png")}}}}};
        return httpReply(200, "application/json",
                         QJsonDocument(body).toJson(QJsonDocument::Compact));
      }
      return httpReply(200, "image/png", png);
    });

    BackgroundGenerationRequest request;
    // Passing a full endpoint URL must still resolve to /images/edits when
    // the reference flag is set.
    request.baseUrl = server.baseUrl() + QStringLiteral("/images/generations");
    request.apiKey = QStringLiteral("sk-secret");
    request.model = QStringLiteral("gpt-image-1");
    request.prompt = QStringLiteral("make it dusk");
    request.useReference = true;
    request.referencePath = referencePath;
    const BackgroundGenerationResult result = BackgroundGenerator::generate(request, 10000);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.imageBytes, png);

    QCOMPARE(server.requests().size(), 2);
    const CapturedRequest &edit = server.requests().at(0);
    QCOMPARE(edit.method, QByteArray("POST"));
    QCOMPARE(edit.path, QByteArray("/v1/images/edits"));
    const QByteArray editHeaders = edit.headers.toLower();
    QVERIFY(editHeaders.contains("authorization: bearer sk-secret"));
    QVERIFY(editHeaders.contains("content-type: multipart/form-data; boundary="));
    QVERIFY(edit.body.contains("name=\"model\""));
    QVERIFY(edit.body.contains("gpt-image-1"));
    QVERIFY(edit.body.contains("name=\"prompt\""));
    QVERIFY(edit.body.contains("make it dusk"));
    QVERIFY(edit.body.contains("name=\"image\"; filename=\"reference.png\""));
    QVERIFY(edit.body.toLower().contains("image/png"));
    QVERIFY(edit.body.contains(png));

    const CapturedRequest &download = server.requests().at(1);
    QCOMPARE(download.method, QByteArray("GET"));
    QCOMPARE(download.path, QByteArray("/generated.png"));
    QVERIFY(!download.headers.toLower().contains("authorization")); // key not forwarded
  }

  void surfacesApiErrorMessage()
  {
    LocalHttpServer server;
    QVERIFY(server.listen());
    server.setHandler([](const CapturedRequest &, int) {
      return httpReply(401, "application/json",
                       QByteArrayLiteral("{\"error\":{\"message\":\"Invalid API key\"}}"));
    });
    BackgroundGenerationRequest request;
    request.baseUrl = server.baseUrl();
    request.apiKey = QStringLiteral("bad");
    request.model = QStringLiteral("gpt-image-1");
    request.prompt = QStringLiteral("a lake");
    const BackgroundGenerationResult result = BackgroundGenerator::generate(request, 10000);
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("Invalid API key")));
  }

  void cancellationAbortsStalledRequest()
  {
    LocalHttpServer server;
    QVERIFY(server.listen());
    server.setHandler([](const CapturedRequest &, int) { return QByteArray(); });
    BackgroundGenerationRequest request;
    request.baseUrl = server.baseUrl();
    request.model = QStringLiteral("gpt-image-1");
    request.prompt = QStringLiteral("a forest");
    request.isCancelled = [] { return true; };
    QElapsedTimer timer;
    timer.start();
    const BackgroundGenerationResult result = BackgroundGenerator::generate(request, 10000);
    QVERIFY(!result.ok);
    QVERIFY(result.error.contains(QStringLiteral("cancelled")));
    QVERIFY(timer.elapsed() < 5000);
  }
};

QTEST_MAIN(TestBackgroundGenerator)
#include "test_backgroundgenerator.moc"
