#include "core/backgroundgenerator.h"

#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QMimeDatabase>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

namespace lazycoder {

namespace {

constexpr qint64 kMaxImageBytes = 30LL * 1024 * 1024;
constexpr int kMaxErrorLength = 600;

BackgroundGenerationResult failure(const QString &message)
{
  BackgroundGenerationResult result;
  result.error = message;
  return result;
}

QString apiErrorMessage(const QByteArray &payload)
{
  const QJsonDocument doc = QJsonDocument::fromJson(payload);
  if (!doc.isObject()) return {};
  const QJsonObject object = doc.object();
  const QJsonValue error = object.value(QStringLiteral("error"));
  if (error.isObject()) {
    const QString message = error.toObject().value(QStringLiteral("message")).toString().trimmed();
    if (!message.isEmpty()) return message;
  } else if (error.isString()) {
    const QString message = error.toString().trimmed();
    if (!message.isEmpty()) return message;
  }
  return object.value(QStringLiteral("message")).toString().trimmed();
}

struct RawReply {
  bool ok = false;
  bool timedOut = false;
  bool cancelled = false;
  int status = 0;
  QString networkError;
  QByteArray body;
  QString error;
};

// Waits for a reply with a hard timeout and optional cancellation poll. The
// reply is always finished/aborted before it is deleted.
RawReply waitForReply(QNetworkReply *reply, int timeoutMs, bool *aborted,
                      const std::function<bool()> &isCancelled)
{
  RawReply out;
  if (!reply) {
    out.error = QStringLiteral("The image request could not be started.");
    return out;
  }
  QEventLoop loop;
  QTimer deadline;
  deadline.setSingleShot(true);
  QTimer poll;
  poll.setInterval(150);
  QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
  QObject::connect(&deadline, &QTimer::timeout, &loop, [&] {
    out.timedOut = true;
    reply->abort();
  });
  if (isCancelled) {
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
      if (isCancelled()) {
        out.cancelled = true;
        reply->abort();
      }
    });
    poll.start();
  }
  deadline.start(qMax(1, timeoutMs));
  if (!reply->isFinished()) loop.exec();
  poll.stop();
  deadline.stop();
  *aborted = out.timedOut || out.cancelled;
  out.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  out.networkError = reply->errorString();
  out.ok = reply->error() == QNetworkReply::NoError;
  if (reply->isOpen()) out.body = reply->readAll();
  reply->deleteLater();
  return out;
}

QString headerMessageForStatus(const RawReply &raw, const QString &what)
{
  if (raw.timedOut) {
    return QStringLiteral("The image %1 timed out. Try again or use a smaller/faster model.").arg(what);
  }
  if (raw.cancelled) return QStringLiteral("Background image generation was cancelled.");
  const QString apiMessage = apiErrorMessage(raw.body);
  if (raw.status < 200 || raw.status >= 300) {
    if (!apiMessage.isEmpty()) return apiMessage.left(kMaxErrorLength);
    if (raw.status > 0) {
      return QStringLiteral("The image API returned HTTP %1.").arg(raw.status);
    }
  }
  if (!raw.ok && raw.status == 0) {
    return QStringLiteral("Could not reach the image API: %1")
        .arg(raw.networkError.isEmpty() ? QStringLiteral("connection failed") : raw.networkError)
        .left(kMaxErrorLength);
  }
  if (!raw.ok) {
    return QStringLiteral("The image API request failed: %1")
        .arg(raw.networkError.isEmpty() ? QStringLiteral("unknown error") : raw.networkError)
        .left(kMaxErrorLength);
  }
  if (raw.status < 200 || raw.status >= 300) {
    return QStringLiteral("The image API returned HTTP %1.").arg(raw.status);
  }
  return {};
}

QString mimeForReference(const QString &path)
{
  const QString mime = QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchExtension).name();
  if (mime == QStringLiteral("image/png") || mime == QStringLiteral("image/jpeg")
      || mime == QStringLiteral("image/webp")) {
    return mime;
  }
  return QStringLiteral("image/webp");
}

} // namespace

QString BackgroundGenerator::endpointUrl(const QString &baseUrl, bool useReference)
{
  QString base = baseUrl.trimmed();
  while (base.endsWith(QLatin1Char('/'))) base.chop(1);
  if (base.isEmpty()) return {};
  if (base.endsWith(QStringLiteral("/images/generations"))) {
    base.chop(int(sizeof("/images/generations") - 1));
  } else if (base.endsWith(QStringLiteral("/images/edits"))) {
    base.chop(int(sizeof("/images/edits") - 1));
  } else if (base.endsWith(QStringLiteral("/images"))) {
    base.chop(int(sizeof("/images") - 1));
  }
  return base + (useReference ? QStringLiteral("/images/edits")
                              : QStringLiteral("/images/generations"));
}

QJsonObject BackgroundGenerator::generationPayload(const BackgroundGenerationRequest &request)
{
  // Deliberately omit response_format: gpt-image-1 rejects it while DALL-E
  // may return either b64_json or url, both of which parseImageResponse()
  // handles. Size is left to the provider so the same request works across
  // OpenAI-compatible Images endpoints.
  QJsonObject body;
  body[QStringLiteral("model")] = request.model.trimmed();
  body[QStringLiteral("prompt")] = request.prompt.trimmed();
  body[QStringLiteral("n")] = 1;
  return body;
}

BackgroundGenerationResult BackgroundGenerator::parseImageResponse(const QByteArray &payload)
{
  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(payload, &parseError);
  if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
    return failure(QStringLiteral("The image API returned an invalid response."));
  }
  const QJsonObject object = doc.object();
  const QJsonArray data = object.value(QStringLiteral("data")).toArray();
  if (data.isEmpty()) {
    const QString apiMessage = apiErrorMessage(payload);
    return failure(apiMessage.isEmpty() ? QStringLiteral("The image API response did not contain an image.")
                                        : apiMessage.left(kMaxErrorLength));
  }
  const QJsonObject first = data.first().toObject();
  BackgroundGenerationResult result;
  result.revisedPrompt = first.value(QStringLiteral("revised_prompt")).toString();

  const QString b64 = first.value(QStringLiteral("b64_json")).toString().trimmed();
  if (!b64.isEmpty()) {
    QString encoded = b64;
    const int comma = int(encoded.indexOf(QLatin1Char(',')));
    if (encoded.startsWith(QStringLiteral("data:")) && comma > 0) {
      const QString header = encoded.mid(5, comma - 5);
      result.mimeType = header.section(QLatin1Char(';'), 0, 0).trimmed();
      encoded = encoded.mid(comma + 1);
    }
    result.imageBytes = QByteArray::fromBase64(encoded.toLatin1());
    if (result.imageBytes.isEmpty()) {
      return failure(QStringLiteral("The image API returned empty image data."));
    }
    if (result.imageBytes.size() > kMaxImageBytes) {
      return failure(QStringLiteral("The generated image is larger than 30 MB."));
    }
    result.ok = true;
    return result;
  }

  const QString url = first.value(QStringLiteral("url")).toString().trimmed();
  if (url.isEmpty()) {
    return failure(QStringLiteral("The image API response did not contain image data."));
  }
  // Some compatible servers put a data: URL in the url field.
  if (url.startsWith(QStringLiteral("data:"))) {
    const int comma = int(url.indexOf(QLatin1Char(',')));
    if (comma > 0) {
      const QString header = url.mid(5, comma - 5);
      if (header.contains(QStringLiteral("base64"))) {
        result.mimeType = header.section(QLatin1Char(';'), 0, 0).trimmed();
        result.imageBytes = QByteArray::fromBase64(url.mid(comma + 1).toLatin1());
        if (result.imageBytes.isEmpty()) {
          return failure(QStringLiteral("The image API returned empty image data."));
        }
        if (result.imageBytes.size() > kMaxImageBytes) {
          return failure(QStringLiteral("The generated image is larger than 30 MB."));
        }
        result.ok = true;
        return result;
      }
    }
    return failure(QStringLiteral("The image API returned an unsupported data URL."));
  }
  const QUrl parsed(url);
  if (!parsed.isValid() || (parsed.scheme() != QStringLiteral("http")
                            && parsed.scheme() != QStringLiteral("https"))) {
    return failure(QStringLiteral("The image API returned an invalid image URL."));
  }
  result.imageUrl = parsed.toString();
  result.ok = true;
  return result;
}

BackgroundGenerationResult BackgroundGenerator::generate(const BackgroundGenerationRequest &request,
                                                          int timeoutMs)
{
  const QString prompt = request.prompt.trimmed();
  if (prompt.isEmpty()) {
    return failure(QStringLiteral("Describe the background image you want to generate."));
  }
  if (prompt.size() > 4000) {
    return failure(QStringLiteral("The background prompt is too long (limit 4000 characters)."));
  }
  const QString model = request.model.trimmed();
  if (model.isEmpty()) {
    return failure(QStringLiteral("Set an image model in Settings → Appearance before generating a background."));
  }
  const QString endpoint = endpointUrl(request.baseUrl, request.useReference);
  if (endpoint.isEmpty()) {
    return failure(QStringLiteral("Set an image API endpoint before generating a background."));
  }
  const QUrl url(endpoint);
  if (!url.isValid() || (url.scheme() != QStringLiteral("http")
                         && url.scheme() != QStringLiteral("https"))
      || url.host().isEmpty()) {
    return failure(QStringLiteral("The image API endpoint is not a valid HTTP(S) URL."));
  }

  QByteArray referenceBytes;
  QString referenceName;
  QString referenceMime;
  if (request.useReference) {
    const QFileInfo info(request.referencePath);
    if (request.referencePath.isEmpty() || !info.isFile()) {
      return failure(QStringLiteral("There is no current custom background to use as a reference."));
    }
    if (info.size() <= 0 || info.size() > kMaxImageBytes) {
      return failure(QStringLiteral("The reference background is too large to send."));
    }
    QFile reference(request.referencePath);
    if (!reference.open(QIODevice::ReadOnly)) {
      return failure(QStringLiteral("The reference background could not be read."));
    }
    referenceBytes = reference.readAll();
    if (referenceBytes.isEmpty()) {
      return failure(QStringLiteral("The reference background is empty."));
    }
    referenceName = info.fileName();
    if (referenceName.isEmpty()) referenceName = QStringLiteral("reference.webp");
    referenceMime = mimeForReference(request.referencePath);
  }

  QNetworkAccessManager nam;
  QNetworkRequest netRequest(url);
  netRequest.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("LazyCode"));
  netRequest.setRawHeader("Accept", "application/json, image/*");
  if (!request.apiKey.trimmed().isEmpty()) {
    netRequest.setRawHeader("Authorization",
                            QByteArrayLiteral("Bearer ") + request.apiKey.trimmed().toUtf8());
  }

  QNetworkReply *reply = nullptr;
  QByteArray body;
  if (request.useReference) {
    auto *multi = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    const auto addField = [multi](const QString &name, const QString &value) {
      QHttpPart part;
      part.setHeader(QNetworkRequest::ContentDispositionHeader,
                     QStringLiteral("form-data; name=\"%1\"").arg(name));
      part.setBody(value.toUtf8());
      multi->append(part);
    };
    addField(QStringLiteral("model"), model);
    addField(QStringLiteral("prompt"), prompt);
    QHttpPart imagePart;
    imagePart.setHeader(QNetworkRequest::ContentTypeHeader, referenceMime);
    imagePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                        QStringLiteral("form-data; name=\"image\"; filename=\"%1\"")
                            .arg(QString(referenceName).replace(QLatin1Char('"'), QLatin1Char('_'))));
    auto *file = new QFile(request.referencePath);
    file->setParent(multi);
    if (!file->open(QIODevice::ReadOnly)) {
      delete multi;
      return failure(QStringLiteral("The reference background could not be read."));
    }
    imagePart.setBodyDevice(file);
    multi->append(imagePart);
    reply = nam.post(netRequest, multi);
    multi->setParent(reply);
  } else {
    body = QJsonDocument(generationPayload(request)).toJson(QJsonDocument::Compact);
    netRequest.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    reply = nam.post(netRequest, body);
  }

  bool aborted = false;
  const RawReply raw = waitForReply(reply, timeoutMs, &aborted, request.isCancelled);
  const QString rawError = headerMessageForStatus(raw, QStringLiteral("generation"));
  if (!rawError.isEmpty()) return failure(rawError);

  BackgroundGenerationResult result = parseImageResponse(raw.body);
  if (!result.ok || result.imageUrl.isEmpty()) return result;

  // The API returned a URL instead of b64_json: fetch the image bytes. Never
  // forward the API key to a URL chosen by the response.
  QNetworkRequest imageRequest{QUrl(result.imageUrl)};
  imageRequest.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("LazyCode"));
  QNetworkReply *imageReply = nam.get(imageRequest);
  const RawReply imageRaw = waitForReply(imageReply, timeoutMs, &aborted, request.isCancelled);
  const QString imageError = headerMessageForStatus(imageRaw, QStringLiteral("download"));
  if (!imageError.isEmpty()) return failure(imageError);
  if (imageRaw.body.isEmpty()) {
    return failure(QStringLiteral("The image download was empty."));
  }
  if (imageRaw.body.size() > kMaxImageBytes) {
    return failure(QStringLiteral("The generated image is larger than 30 MB."));
  }
  result.imageBytes = imageRaw.body;
  result.imageUrl.clear();
  if (result.mimeType.isEmpty()) {
    result.mimeType = QStringLiteral("image/png");
  }
  return result;
}

} // namespace lazycoder
