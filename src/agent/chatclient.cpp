#include "agent/chatclient.h"

#include "core/logger.h"
#include "core/tokens.h"
#include "core/usagelimit.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>

namespace lazycoder {

namespace {

QString compactJson(const QJsonObject &object)
{
  return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

QJsonArray openAiMessages(const QVector<ChatTurnMessage> &messages)
{
  QJsonArray out;
  for (const ChatTurnMessage &message : messages) {
    QJsonObject entry;
    if (message.role == QStringLiteral("tool")) {
      entry[QStringLiteral("role")] = QStringLiteral("tool");
      entry[QStringLiteral("tool_call_id")] = message.toolCallId;
      entry[QStringLiteral("content")] = message.content;
    } else {
      entry[QStringLiteral("role")] = message.role;
      if (!message.images.isEmpty()) {
        QJsonArray content;
        if (!message.content.isEmpty()) {
          content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                     {QStringLiteral("text"), message.content}});
        }
        for (const ChatImage &image : message.images) {
          const QString url = !image.dataUrl.isEmpty()
              ? image.dataUrl
              : QStringLiteral("data:") + image.mimeType + QStringLiteral(";base64,")
                  + QString::fromLatin1(image.data.toBase64());
          content.append(QJsonObject{
              {QStringLiteral("type"), QStringLiteral("image_url")},
              {QStringLiteral("image_url"), QJsonObject{{QStringLiteral("url"), url}}},
          });
        }
        entry[QStringLiteral("content")] = content;
      } else if (!message.content.isEmpty() || message.toolCalls.isEmpty()) {
        entry[QStringLiteral("content")] = message.content;
      }
      if (!message.toolCalls.isEmpty()) {
        QJsonArray calls;
        for (const ChatToolCall &call : message.toolCalls) {
          calls.append(QJsonObject{
              {QStringLiteral("id"), call.id},
              {QStringLiteral("type"), QStringLiteral("function")},
              {QStringLiteral("function"),
               QJsonObject{{QStringLiteral("name"), call.name},
                           {QStringLiteral("arguments"),
                            call.argumentsText.isEmpty() ? compactJson(call.arguments)
                                                        : call.argumentsText}}},
          });
        }
        entry[QStringLiteral("tool_calls")] = calls;
      }
    }
    out.append(entry);
  }
  return out;
}

// Anthropic keeps the system prompt outside the message list and represents
// tool use/results as content blocks. Consecutive tool results are merged into
// one user message, as the Messages API expects.
QJsonArray anthropicMessages(const QVector<ChatTurnMessage> &messages, QString *systemOut)
{
  QJsonArray out;
  QString system;
  bool lastWasToolResult = false;

  for (const ChatTurnMessage &message : messages) {
    if (message.role == QStringLiteral("system")) {
      if (!system.isEmpty()) system += QStringLiteral("\n\n");
      system += message.content;
      continue;
    }
    if (message.role == QStringLiteral("tool")) {
      const QJsonObject block{{QStringLiteral("type"), QStringLiteral("tool_result")},
                              {QStringLiteral("tool_use_id"), message.toolCallId},
                              {QStringLiteral("content"), message.content}};
      if (!lastWasToolResult || out.isEmpty()) {
        out.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                               {QStringLiteral("content"), QJsonArray{block}}});
      } else {
        QJsonObject last = out.last().toObject();
        QJsonArray content = last.value(QStringLiteral("content")).toArray();
        content.append(block);
        last[QStringLiteral("content")] = content;
        out[out.size() - 1] = last;
      }
      lastWasToolResult = true;
      continue;
    }
    lastWasToolResult = false;
    if (message.role == QStringLiteral("user") && !message.images.isEmpty()) {
      QJsonArray content;
      if (!message.content.isEmpty()) {
        content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                   {QStringLiteral("text"), message.content}});
      }
      for (const ChatImage &image : message.images) {
        const QString payload = !image.dataUrl.isEmpty()
            ? image.dataUrl.mid(image.dataUrl.indexOf(QLatin1Char(',')) + 1)
            : QString::fromLatin1(image.data.toBase64());
        content.append(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("image")},
            {QStringLiteral("source"),
             QJsonObject{{QStringLiteral("type"), QStringLiteral("base64")},
                         {QStringLiteral("media_type"), image.mimeType},
                         {QStringLiteral("data"), payload}}},
        });
      }
      out.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                             {QStringLiteral("content"), content}});
      continue;
    }
    if (message.role == QStringLiteral("assistant")) {
      if (message.toolCalls.isEmpty()) {
        out.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("assistant")},
                               {QStringLiteral("content"), message.content}});
        continue;
      }
      QJsonArray content;
      if (!message.content.isEmpty()) {
        content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                   {QStringLiteral("text"), message.content}});
      }
      for (const ChatToolCall &call : message.toolCalls) {
        content.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("tool_use")},
                                   {QStringLiteral("id"), call.id},
                                   {QStringLiteral("name"), call.name},
                                   {QStringLiteral("input"), call.arguments}});
      }
      out.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("assistant")},
                             {QStringLiteral("content"), content}});
      continue;
    }
    out.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                           {QStringLiteral("content"), message.content}});
  }
  if (systemOut) *systemOut = system;

  // Rolling prompt-cache breakpoint on the last content block: the whole
  // history prefix up to here is cacheable for the next turn.
  if (!out.isEmpty()) {
    QJsonObject last = out.last().toObject();
    const QJsonValue content = last.value(QStringLiteral("content"));
    const QJsonObject cacheControl{{QStringLiteral("type"), QStringLiteral("ephemeral")}};
    if (content.isArray()) {
      QJsonArray blocks = content.toArray();
      if (!blocks.isEmpty()) {
        QJsonObject block = blocks.last().toObject();
        block[QStringLiteral("cache_control")] = cacheControl;
        blocks[blocks.size() - 1] = block;
        last[QStringLiteral("content")] = blocks;
        out[out.size() - 1] = last;
      }
    } else if (content.isString() && !content.toString().isEmpty()) {
      last[QStringLiteral("content")] = QJsonArray{QJsonObject{
          {QStringLiteral("type"), QStringLiteral("text")},
          {QStringLiteral("text"), content.toString()},
          {QStringLiteral("cache_control"), cacheControl}}};
      out[out.size() - 1] = last;
    }
  }
  return out;
}

QString messageFromErrorBody(const QByteArray &body)
{
  const QJsonDocument doc = QJsonDocument::fromJson(body);
  if (!doc.isObject()) return {};
  const QJsonObject error = doc.object().value(QStringLiteral("error")).toObject();
  QString message = error.value(QStringLiteral("message")).toString();
  if (message.isEmpty()) message = doc.object().value(QStringLiteral("message")).toString();
  return message;
}

bool isRetryableStatus(int status)
{
  // chat.js RETRYABLE_STATUS.
  static const QSet<int> statuses{408, 409, 425, 429, 500, 502, 503, 504};
  return statuses.contains(status);
}

bool isContextOverflow(int status, const QString &body)
{
  // chat.js isContextOverflowError.
  if (status == 413) return true;
  if (status != 400) return false;
  static const QRegularExpression pattern(
      QStringLiteral("context_length_exceeded|maximum context length|prompt is too long|too many tokens|context window|input length.*exceeds"),
      QRegularExpression::CaseInsensitiveOption);
  return pattern.match(body).hasMatch();
}

// chat.js normalizeToolCalls: drop nameless calls, make every id unique.
QVector<ChatToolCall> normalizeCalls(const QVector<ChatToolCall> &calls)
{
  QSet<QString> seen;
  QVector<ChatToolCall> out;
  for (int i = 0; i < calls.size(); ++i) {
    ChatToolCall call = calls[i];
    if (call.name.trimmed().isEmpty()) continue;
    QString id = call.id.trimmed();
    if (id.isEmpty()) id = QStringLiteral("call_%1").arg(i);
    while (seen.contains(id)) id += QLatin1Char('_') + QString::number(i);
    seen.insert(id);
    call.id = id;
    out.append(call);
  }
  return out;
}

} // namespace

ChatClient::ChatClient(QObject *parent) : QObject(parent)
{
  stallTimer_.setSingleShot(true);
  connect(&stallTimer_, &QTimer::timeout, this, [this] {
    if (!running_) return;
    failOnce(QStringLiteral("The model stopped responding. Check the endpoint and try again."), false);
  });
}

void ChatClient::configure(const QString &baseUrl, const QString &apiKey, const QString &model,
                           double temperature, int maxTokens)
{
  baseUrl_ = baseUrl;
  apiKey_ = apiKey;
  model_ = model;
  temperature_ = temperature;
  maxTokens_ = maxTokens;
}

bool ChatClient::isAnthropic() const
{
  return providerHint_ == QStringLiteral("anthropic") || baseUrl_.contains(QStringLiteral("anthropic"));
}

QNetworkRequest ChatClient::makeRequest() const
{
  QString base = baseUrl_;
  while (base.endsWith(QLatin1Char('/'))) base.chop(1);
  const QUrl url(base + QStringLiteral("/chat/completions"));
  QNetworkRequest request(url);
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
  if (!apiKey_.isEmpty()) {
    request.setRawHeader(QStringLiteral("Authorization").toLatin1(),
                         (QStringLiteral("Bearer ") + apiKey_).toLatin1());
  }
  return request;
}

void ChatClient::start(const QString &requestId, const QVector<ChatTurnMessage> &messages,
                       const QVector<ToolSchema> &tools)
{
  if (running_) abort();
  requestId_ = requestId;
  running_ = true;
  aborted_ = false;
  settled_ = false;
  parser_.reset();
  rawHead_.clear();
  rawBody_.clear();
  usage_ = QJsonObject();
  anthropicUsageRaw_ = QJsonObject();
  emittedCallIds_.clear();
  retryAttempt_ = 0;
  emittedAny_ = false;
  overflowSignalled_ = false;
  lastMessages_ = messages;
  lastTools_ = tools;
  openAiCalls_.clear();
  anthropicBlocks_.clear();
  pendingCalls_.clear();
  stallTimer_.start(stallTimeout_);
  if (isAnthropic()) sendAnthropic(messages, tools);
  else sendOpenAi(messages, tools);
}

void ChatClient::sendOpenAi(const QVector<ChatTurnMessage> &messages, const QVector<ToolSchema> &tools)
{
  QJsonObject body{
      {QStringLiteral("model"), model_},
      {QStringLiteral("messages"), openAiMessages(messages)},
      {QStringLiteral("stream"), true},
      {QStringLiteral("stream_options"), QJsonObject{{QStringLiteral("include_usage"), true}}},
      {QStringLiteral("temperature"), temperature_},
  };
  if (maxTokens_ > 0) body[QStringLiteral("max_tokens")] = maxTokens_;
  // Stable per-session routing hint so OpenAI's automatic prompt cache
  // keeps hitting the same machine for this conversation's prefix.
  if (!promptCacheKey_.isEmpty())
    body[QStringLiteral("prompt_cache_key")] = promptCacheKey_;
  if (!reasoningEffort_.isEmpty() && reasoningEffort_ != QStringLiteral("auto")) {
    body[QStringLiteral("reasoning_effort")] = reasoningEffort_;
  }
  if (!tools.isEmpty()) {
    QJsonArray definitions;
    for (const ToolSchema &tool : tools) {
      definitions.append(QJsonObject{
          {QStringLiteral("type"), QStringLiteral("function")},
          {QStringLiteral("function"),
           QJsonObject{{QStringLiteral("name"), tool.name},
                       {QStringLiteral("description"), tool.description},
                       {QStringLiteral("parameters"), tool.parameters}}},
      });
    }
    body[QStringLiteral("tools")] = definitions;
    body[QStringLiteral("tool_choice")] = QStringLiteral("auto");
  }
  QNetworkRequest request = makeRequest();
  attachReply(nam_.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact)));
}

void ChatClient::sendAnthropic(const QVector<ChatTurnMessage> &messages, const QVector<ToolSchema> &tools)
{
  QString system;
  const QJsonArray converted = anthropicMessages(messages, &system);
  QJsonObject body{
      {QStringLiteral("model"), model_},
      {QStringLiteral("messages"), converted},
      {QStringLiteral("max_tokens"), maxTokens_ > 0 ? maxTokens_ : 8192},
      {QStringLiteral("temperature"), temperature_},
      {QStringLiteral("stream"), true},
  };
  // Prompt caching (ephemeral): cache the stable prefix — system prompt,
  // then tools (breakpoint on the last definition covers all of them),
  // plus a rolling breakpoint on the last message (see anthropicMessages).
  // Repeat turns then read the prefix at cache prices instead of full input.
  const QJsonObject cacheControl{{QStringLiteral("type"), QStringLiteral("ephemeral")}};
  if (!system.isEmpty()) {
    body[QStringLiteral("system")] = QJsonArray{QJsonObject{
        {QStringLiteral("type"), QStringLiteral("text")},
        {QStringLiteral("text"), system},
        {QStringLiteral("cache_control"), cacheControl}}};
  }
  if (!tools.isEmpty()) {
    QJsonArray definitions;
    for (const ToolSchema &tool : tools) {
      definitions.append(QJsonObject{{QStringLiteral("name"), tool.name},
                                     {QStringLiteral("description"), tool.description},
                                     {QStringLiteral("input_schema"), tool.parameters}});
    }
    QJsonObject lastDef = definitions.last().toObject();
    lastDef[QStringLiteral("cache_control")] = cacheControl;
    definitions[definitions.size() - 1] = lastDef;
    body[QStringLiteral("tools")] = definitions;
  }

  QString base = baseUrl_;
  while (base.endsWith(QLatin1Char('/'))) base.chop(1);
  QNetworkRequest request(QUrl(base + QStringLiteral("/messages")));
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
  request.setRawHeader(QStringLiteral("anthropic-version").toLatin1(), QByteArrayLiteral("2023-06-01"));
  if (!apiKey_.isEmpty()) {
    request.setRawHeader(QStringLiteral("x-api-key").toLatin1(), apiKey_.toLatin1());
  }
  attachReply(nam_.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact)));
}

void ChatClient::attachReply(QNetworkReply *reply)
{
  reply_ = reply;

  connect(reply, &QNetworkReply::readyRead, this, [this] {
    if (!reply_) return;
    const QByteArray chunk = reply_->readAll();
    if (rawBody_.size() < 16 * 1024 * 1024) rawBody_.append(chunk.left(16 * 1024 * 1024 - rawBody_.size()));
    if (rawHead_.size() < 8192) rawHead_.append(chunk.left(8192 - rawHead_.size()));
    buffer_.append(chunk);
    stallTimer_.start(stallTimeout_);
    processEvents();
  });

  connect(reply, &QNetworkReply::finished, this, [this] {
    QPointer<QNetworkReply> reply = reply_;
    if (!reply) return;
    reply_ = nullptr;
    const QByteArray chunk = reply->readAll();
    if (rawBody_.size() < 16 * 1024 * 1024) rawBody_.append(chunk.left(16 * 1024 * 1024 - rawBody_.size()));
    if (rawHead_.size() < 8192) rawHead_.append(chunk.left(8192 - rawHead_.size()));
    buffer_.append(chunk);
    processEvents();

    if (!settled_) {
      const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      const bool httpError = status >= 400;
      const bool transportError = reply->error() != QNetworkReply::NoError;
      if (aborted_) {
        failOnce(QStringLiteral("Generation stopped"), true);
      } else if ((transportError || httpError) && !emittedAny_) {
        const QString bodyText = QString::fromUtf8(rawBody_.left(8192));
        const QString failure = QStringLiteral("Request failed (%1): %2")
                                    .arg(status > 0 ? QString::number(status) : QStringLiteral("network"))
                                    .arg(bodyText.left(400));
        const bool retryable = isRetryableStatus(status)
            || (transportError && status == 0
                && reply->error() != QNetworkReply::OperationCanceledError);
        if (isContextOverflow(status, bodyText)) {
          overflowSignalled_ = true;
          emit contextOverflow(requestId_, failure);
          settleSilently();
        } else if (status == 429) {
          const qint64 now = QDateTime::currentMSecsSinceEpoch();
          const QString errorMessage = messageFromErrorBody(rawBody_);
          const UsageLimitInfo limit = parseUsageLimit(
              errorMessage.isEmpty() ? bodyText : errorMessage + QLatin1Char(' ') + bodyText, now);
          qint64 resetAtMs = limit.resetAtMs > now ? limit.resetAtMs : 0;
          const QByteArray retryAfter = reply->rawHeader(QByteArrayLiteral("Retry-After"));
          if (!retryAfter.isEmpty()) {
            bool afterOk = false;
            const qint64 seconds = retryAfter.trimmed().toLongLong(&afterOk);
            if (afterOk && seconds > 0) {
              resetAtMs = now + seconds * 1000;
            } else {
              QDateTime retryAt = QDateTime::fromString(
                  QString::fromLatin1(retryAfter).trimmed(), Qt::RFC2822Date);
              if (!retryAt.isValid())
                retryAt = QDateTime::fromString(QString::fromLatin1(retryAfter).trimmed(), Qt::ISODate);
              if (retryAt.isValid() && retryAt.toMSecsSinceEpoch() > now)
                resetAtMs = retryAt.toMSecsSinceEpoch();
            }
          }
          qint64 delayMs = resetAtMs > now ? resetAtMs - now : 5000;
          delayMs = qBound<qint64>(qint64(1000), delayMs + 250, qint64(60 * 60 * 1000));
          if (resetAtMs <= now || resetAtMs > now + delayMs) resetAtMs = now + delayMs;
          QString what = errorMessage;
          if (what.isEmpty()) what = QStringLiteral("Rate limit reached");
          scheduleRateLimitWait(int(delayMs), resetAtMs, what);
        } else if (retryable && retryAttempt_ < 4) {
          // DSH-classified retry budget: 4 retries, exponential backoff
          // 500ms -> 10s with jitter, Retry-After clamped to the same cap.
          int delay = int(qMin(500 * (1 << retryAttempt_), 10000))
                      + QRandomGenerator::global()->bounded(250);
          const QByteArray retryAfter = reply->rawHeader(QByteArrayLiteral("Retry-After"));
          bool afterOk = false;
          const int seconds = retryAfter.toInt(&afterOk);
          if (afterOk && seconds > 0) delay = qMin(seconds, 10) * 1000; // clamp before ×1000 (overflow)
          const QString what = status > 0 ? QStringLiteral("HTTP ") + QString::number(status)
                                          : reply->errorString();
          scheduleRetry(delay, what);
        } else {
          QString message = messageFromErrorBody(rawBody_);
          if (message.isEmpty()) {
            message = httpError ? failure : reply->errorString();
          }
          failOnce(message, false);
        }
      } else if (transportError) {
        QString message = messageFromErrorBody(rawBody_);
        if (message.isEmpty()) message = reply->errorString();
        failOnce(message, false);
      } else if (!emittedAny_ && tryJsonFallback()) {
        // Non-SSE JSON body handled; tryJsonFallback settled the turn.
      } else {
        // A well-behaved server ends with an explicit terminator; settle the
        // turn with what arrived if it just closes the connection.
        flushOpenAiCalls();
        finishOnce(QStringLiteral("stop"));
      }
    }
    reply->deleteLater();
  });
}

void ChatClient::processEvents()
{
  const QVector<SseEvent> events = parser_.feed(buffer_);
  buffer_.clear();
  for (const SseEvent &event : events) {
    if (settled_) break;
    if (isAnthropic()) handleAnthropicEvent(event.event, event.data);
    else handleOpenAiEvent(event.data);
  }
}

void ChatClient::handleOpenAiEvent(const QString &data)
{
  const QString payload = data.trimmed();
  if (payload.isEmpty()) return;
  if (payload == QStringLiteral("[DONE]")) {
    finishOnce(QStringLiteral("stop"));
    return;
  }
  const QJsonDocument doc = QJsonDocument::fromJson(payload.toUtf8());
  if (!doc.isObject()) return;
  const QJsonObject object = doc.object();

  if (object.contains(QStringLiteral("error"))) {
    const QJsonValue error = object.value(QStringLiteral("error"));
    QString message = error.toObject().value(QStringLiteral("message")).toString();
    if (message.isEmpty() && error.isString()) message = error.toString();
    failOnce(message.isEmpty() ? QStringLiteral("The model returned an error") : message, false);
    return;
  }

  if (object.value(QStringLiteral("usage")).isObject()) {
    const QJsonObject normalized = normalizeUsage(object.value(QStringLiteral("usage")).toObject());
    if (!normalized.isEmpty()) {
      usage_ = normalized;
      emit usageReceived(requestId_, normalized);
    }
  }

  const QJsonArray choices = object.value(QStringLiteral("choices")).toArray();
  if (choices.isEmpty()) return;
  const QJsonObject choice = choices.first().toObject();
  const QJsonObject delta = choice.value(QStringLiteral("delta")).toObject();

  const QString content = delta.value(QStringLiteral("content")).toString();
  if (!content.isEmpty()) { emittedAny_ = true; emit textDelta(requestId_, content); }

  QString reasoning = delta.value(QStringLiteral("reasoning_content")).toString();
  if (reasoning.isEmpty()) reasoning = delta.value(QStringLiteral("reasoning")).toString();
  if (!reasoning.isEmpty()) { emittedAny_ = true; emit reasoningDelta(requestId_, reasoning); }

  if (!delta.value(QStringLiteral("tool_calls")).toArray().isEmpty()) emittedAny_ = true;
  for (const QJsonValue &value : delta.value(QStringLiteral("tool_calls")).toArray()) {
    const QJsonObject entry = value.toObject();
    const int index = entry.value(QStringLiteral("index")).toInt();
    // Server-supplied index is untrusted: bound it and the live-call count
    // so a misbehaving endpoint can't grow the map without limit.
    if (index < 0 || index > 255) continue;
    if (!openAiCalls_.contains(index) && openAiCalls_.size() >= 64) continue;
    ChatToolCall &call = openAiCalls_[index];
    if (entry.value(QStringLiteral("id")).isString()) call.id = entry.value(QStringLiteral("id")).toString();
    const QJsonObject function = entry.value(QStringLiteral("function")).toObject();
    if (function.value(QStringLiteral("name")).isString()
        && call.name.size() < 4096) {
      call.name += function.value(QStringLiteral("name")).toString();
    }
    if (function.value(QStringLiteral("arguments")).isString()
        && call.argumentsText.size() < 1024 * 1024) {
      call.argumentsText += function.value(QStringLiteral("arguments")).toString();
    }
  }

  const QJsonValue finish = choice.value(QStringLiteral("finish_reason"));
  if (!finish.isNull() && !finish.isUndefined()) {
    flushOpenAiCalls();
    finishOnce(finish.toString());
  }
}

void ChatClient::handleAnthropicEvent(const QString &event, const QString &data)
{
  const QJsonObject object = QJsonDocument::fromJson(data.toUtf8()).object();
  if (event == QStringLiteral("content_block_start")) {
    const int index = object.value(QStringLiteral("index")).toInt();
    if (index < 0 || index > 255) return;
    if (!anthropicBlocks_.contains(index) && anthropicBlocks_.size() >= 64) return;
    const QJsonObject block = object.value(QStringLiteral("content_block")).toObject();
    Block &entry = anthropicBlocks_[index];
    entry.type = block.value(QStringLiteral("type")).toString();
    entry.id = block.value(QStringLiteral("id")).toString();
    entry.name = block.value(QStringLiteral("name")).toString();
    if (entry.type == QStringLiteral("text")) entry.text = block.value(QStringLiteral("text")).toString();
    if (entry.type == QStringLiteral("tool_use")) emittedAny_ = true;
    if (block.value(QStringLiteral("usage")).isObject()) {
      anthropicUsageRaw_ = block.value(QStringLiteral("usage")).toObject();
    }
  } else if (event == QStringLiteral("content_block_delta")) {
    const int index = object.value(QStringLiteral("index")).toInt();
    if (index < 0 || index > 255) return;
    Block &entry = anthropicBlocks_[index];
    const QJsonObject delta = object.value(QStringLiteral("delta")).toObject();
    const QString type = delta.value(QStringLiteral("type")).toString();
    if (type == QStringLiteral("text_delta")) {
      const QString text = delta.value(QStringLiteral("text")).toString();
      if (!text.isEmpty()) emittedAny_ = true;
      emit textDelta(requestId_, text);
    } else if (type == QStringLiteral("thinking_delta")) {
      const QString think = delta.value(QStringLiteral("thinking")).toString();
      if (!think.isEmpty()) emittedAny_ = true;
      emit reasoningDelta(requestId_, think);
    } else if (type == QStringLiteral("input_json_delta")) {
      if (entry.json.size() < 1024 * 1024)
        entry.json += delta.value(QStringLiteral("partial_json")).toString();
    }
  } else if (event == QStringLiteral("content_block_stop")) {
    const int index = object.value(QStringLiteral("index")).toInt();
    const Block entry = anthropicBlocks_.take(index);
    if (entry.type == QStringLiteral("tool_use")) {
      ChatToolCall call;
      call.id = entry.id;
      call.name = entry.name;
      call.argumentsText = entry.json;
      call.arguments = QJsonDocument::fromJson(entry.json.toUtf8()).object();
      for (const ChatToolCall &clean : normalizeCalls({call})) {
        if (emittedCallIds_.contains(clean.id)) continue;
        emittedCallIds_.insert(clean.id);
        emit toolCallReady(requestId_, clean);
      }
    }
  } else if (event == QStringLiteral("message_delta")) {
    if (object.value(QStringLiteral("usage")).isObject()) {
      QJsonObject raw = anthropicUsageRaw_;
      const QJsonObject deltaUsage = object.value(QStringLiteral("usage")).toObject();
      for (auto it = deltaUsage.constBegin(); it != deltaUsage.constEnd(); ++it) raw[it.key()] = it.value();
      const QJsonObject normalized = normalizeUsage(raw);
      if (!normalized.isEmpty()) emit usageReceived(requestId_, normalized);
    }
    const QString stop = object.value(QStringLiteral("delta")).toObject()
                             .value(QStringLiteral("stop_reason")).toString();
    if (!stop.isEmpty()) finishOnce(stop);
  } else if (event == QStringLiteral("message_stop")) {
    finishOnce(QStringLiteral("stop"));
  } else if (event == QStringLiteral("error")) {
    QString message = object.value(QStringLiteral("error")).toObject()
                          .value(QStringLiteral("message")).toString();
    if (message.isEmpty()) message = QStringLiteral("The model returned an error");
    failOnce(message, false);
  }
}

void ChatClient::settleSilently()
{
  settled_ = true;
  running_ = false;
  stallTimer_.stop();
}

void ChatClient::scheduleRetry(int delayMs, const QString &message)
{
  const int attempt = retryAttempt_ + 1;
  retryAttempt_ = attempt;
  stallTimer_.stop();
  emit retrying(requestId_, attempt, message, delayMs);
  const QString id = requestId_;
  QTimer::singleShot(delayMs, this, [this, id] {
    if (settled_ || aborted_ || requestId_ != id) return;
    rawBody_.clear();
    rawHead_.clear();
    buffer_.clear();
    parser_.reset();
    openAiCalls_.clear();
    anthropicBlocks_.clear();
    usage_ = QJsonObject();
    anthropicUsageRaw_ = QJsonObject();
    stallTimer_.start(stallTimeout_);
    if (isAnthropic()) sendAnthropic(lastMessages_, lastTools_);
    else sendOpenAi(lastMessages_, lastTools_);
  });
}

void ChatClient::scheduleRateLimitWait(int delayMs, qint64 resetAtMs, const QString &message)
{
  stallTimer_.stop();
  emit rateLimitWaiting(requestId_, resetAtMs, message);
  const QString id = requestId_;
  QTimer::singleShot(delayMs, this, [this, id] {
    if (settled_ || aborted_ || requestId_ != id) return;
    emit rateLimitWaiting(id, 0, QString());
    rawBody_.clear();
    rawHead_.clear();
    buffer_.clear();
    parser_.reset();
    openAiCalls_.clear();
    anthropicBlocks_.clear();
    usage_ = QJsonObject();
    anthropicUsageRaw_ = QJsonObject();
    stallTimer_.start(stallTimeout_);
    if (isAnthropic()) sendAnthropic(lastMessages_, lastTools_);
    else sendOpenAi(lastMessages_, lastTools_);
  });
}

void ChatClient::flushOpenAiCalls()
{
  QVector<ChatToolCall> calls;
  for (auto it = openAiCalls_.constBegin(); it != openAiCalls_.constEnd(); ++it) {
    ChatToolCall call = it.value();
    call.arguments = QJsonDocument::fromJson(call.argumentsText.toUtf8()).object();
    calls.append(call);
  }
  openAiCalls_.clear();
  for (const ChatToolCall &call : normalizeCalls(calls)) {
    if (emittedCallIds_.contains(call.id)) continue;
    emittedCallIds_.insert(call.id);
    emittedAny_ = true;
    emit toolCallReady(requestId_, call);
  }
}

bool ChatClient::tryJsonFallback()
{
  const QByteArray trimmed = rawBody_.trimmed();
  if (!trimmed.startsWith('{')) return false;
  const QJsonDocument doc = QJsonDocument::fromJson(trimmed);
  if (!doc.isObject()) return false;
  const QJsonObject object = doc.object();

  if (isAnthropic()) {
    const QJsonArray content = object.value(QStringLiteral("content")).toArray();
    if (content.isEmpty()) return false;
    QVector<ChatToolCall> calls;
    for (const QJsonValue &value : content) {
      const QJsonObject block = value.toObject();
      const QString type = block.value(QStringLiteral("type")).toString();
      if (type == QStringLiteral("text")) {
        const QString text = block.value(QStringLiteral("text")).toString();
        if (!text.isEmpty()) { emittedAny_ = true; emit textDelta(requestId_, text); }
      } else if (type == QStringLiteral("thinking")) {
        const QString think = block.value(QStringLiteral("thinking")).toString();
        if (!think.isEmpty()) { emittedAny_ = true; emit reasoningDelta(requestId_, think); }
      } else if (type == QStringLiteral("tool_use")) {
        ChatToolCall call;
        call.id = block.value(QStringLiteral("id")).toString();
        call.name = block.value(QStringLiteral("name")).toString();
        call.arguments = block.value(QStringLiteral("input")).toObject();
        call.argumentsText = compactJson(call.arguments);
        calls.append(call);
      }
    }
    const QJsonObject normalized = normalizeUsage(object.value(QStringLiteral("usage")).toObject());
    if (!normalized.isEmpty()) emit usageReceived(requestId_, normalized);
    for (const ChatToolCall &call : normalizeCalls(calls)) emit toolCallReady(requestId_, call);
    finishOnce(object.value(QStringLiteral("stop_reason")).toString(QStringLiteral("stop")));
    return true;
  }

  const QJsonArray choices = object.value(QStringLiteral("choices")).toArray();
  if (choices.isEmpty()) return false;
  const QJsonObject choice = choices.first().toObject();
  const QJsonObject message = choice.value(QStringLiteral("message")).toObject();
  const QString thought = !message.value(QStringLiteral("reasoning_content")).toString().isEmpty()
      ? message.value(QStringLiteral("reasoning_content")).toString()
      : message.value(QStringLiteral("reasoning")).toString();
  if (!thought.isEmpty()) { emittedAny_ = true; emit reasoningDelta(requestId_, thought); }
  const QString text = message.value(QStringLiteral("content")).toString();
  if (!text.isEmpty()) { emittedAny_ = true; emit textDelta(requestId_, text); }
  QVector<ChatToolCall> calls;
  for (const QJsonValue &value : message.value(QStringLiteral("tool_calls")).toArray()) {
    const QJsonObject entry = value.toObject();
    const QJsonObject function = entry.value(QStringLiteral("function")).toObject();
    ChatToolCall call;
    call.id = entry.value(QStringLiteral("id")).toString();
    call.name = function.value(QStringLiteral("name")).toString();
    call.argumentsText = function.value(QStringLiteral("arguments")).toString(QStringLiteral("{}"));
    call.arguments = QJsonDocument::fromJson(call.argumentsText.toUtf8()).object();
    calls.append(call);
  }
  const QJsonObject normalized = normalizeUsage(object.value(QStringLiteral("usage")).toObject());
  if (!normalized.isEmpty()) emit usageReceived(requestId_, normalized);
  for (const ChatToolCall &call : normalizeCalls(calls)) emit toolCallReady(requestId_, call);
  finishOnce(choice.value(QStringLiteral("finish_reason")).toString(QStringLiteral("stop")));
  return true;
}

void ChatClient::finishOnce(const QString &reason)
{
  if (settled_) return;
  settled_ = true;
  running_ = false;
  stallTimer_.stop();
  rawBody_.clear();
  rawHead_.clear();
  buffer_.clear();
  lastMessages_.clear();
  lastTools_.clear();
  emit finished(requestId_, reason);
}

void ChatClient::failOnce(const QString &message, bool aborted)
{
  if (settled_) return;
  settled_ = true;
  running_ = false;
  aborted_ = aborted;
  stallTimer_.stop();
  rawBody_.clear();
  rawHead_.clear();
  buffer_.clear();
  lastMessages_.clear();
  lastTools_.clear();
  QPointer<QNetworkReply> reply = reply_;
  reply_ = nullptr;
  logWarn(QStringLiteral("chat stream failed: ") + message);
  emit failed(requestId_, message, aborted);
  if (reply) {
    reply->abort();
    reply->deleteLater();
  }
}

void ChatClient::abort()
{
  if (!running_) return;
  failOnce(QStringLiteral("Generation stopped"), true);
}

} // namespace lazycoder
