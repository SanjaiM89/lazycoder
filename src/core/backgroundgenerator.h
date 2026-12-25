// OpenAI-compatible Images API client for Home background generation.
// Uses JSON /images/generations for text-to-image and multipart
// /images/edits when the current custom background is supplied as a
// reference. The returned bytes are validated and staged by BackgroundStore
// before they can be previewed or saved.
#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <functional>

namespace lazycoder {

struct BackgroundGenerationRequest {
  // API root such as https://api.openai.com/v1 (or a full /images/... URL).
  QString baseUrl;
  QString apiKey;
  // Explicit image model; never falls back to the chat model.
  QString model;
  QString prompt;
  bool useReference = false;
  QString referencePath;
  // Optional cheap cancellation poll used by the agent tool while waiting.
  std::function<bool()> isCancelled;
};

struct BackgroundGenerationResult {
  bool ok = false;
  QByteArray imageBytes; // set for b64_json responses or data: URLs
  QString mimeType;
  QString imageUrl;      // set when the API returned a remote URL
  QString revisedPrompt;
  QString error;
};

class BackgroundGenerator {
public:
  // Resolves the endpoint for generation or reference editing, accepting
  // either an API root, an /images root, or a full endpoint URL.
  static QString endpointUrl(const QString &baseUrl, bool useReference);
  // JSON body for POST /images/generations.
  static QJsonObject generationPayload(const BackgroundGenerationRequest &request);
  // Parses an OpenAI Images API response. b64_json is decoded into
  // imageBytes; a url is returned in imageUrl for the caller to download.
  static BackgroundGenerationResult parseImageResponse(const QByteArray &payload);

  // Performs the request synchronously (call off the UI thread). The request
  // is aborted after timeoutMs or when request.isCancelled() becomes true.
  static BackgroundGenerationResult generate(const BackgroundGenerationRequest &request,
                                             int timeoutMs = 180000);
};

} // namespace lazycoder
