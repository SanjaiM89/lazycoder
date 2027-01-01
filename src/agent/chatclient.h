// Streaming chat client: OpenAI-compatible /chat/completions and Anthropic
// /v1/messages, implemented natively with Qt Network. Emits incremental text,
// reasoning and completed tool calls; a stalled stream fails instead of
// hanging the turn forever.
#pragma once

#include "agent/sse.h"

#include <QByteArray>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVector>

class QNetworkReply;
class QNetworkRequest;

namespace lazycoder {

struct ChatToolCall {
  QString id;
  QString name;
  QJsonObject arguments;
  QString argumentsText;
};

struct ChatImage {
  QString mimeType;
  QByteArray data;
  // Original data: URL when the image arrived as one (stored attachments):
  // providers reuse it verbatim instead of a base64 decode+re-encode
  // round-trip on every request round.
  QString dataUrl;
};

struct ChatTurnMessage {
  QString role; // system | user | assistant | tool
  QString content;
  QString reasoning;
  QVector<ChatToolCall> toolCalls;
  QString toolCallId;
  QVector<ChatImage> images;
};

struct ToolSchema {
  QString name;
  QString description;
  QJsonObject parameters;
};

class ChatClient : public QObject {
  Q_OBJECT
public:
  explicit ChatClient(QObject *parent = nullptr);

  void configure(const QString &baseUrl, const QString &apiKey, const QString &model,
                 double temperature, int maxTokens);
  void setProviderHint(const QString &hint) { providerHint_ = hint; }
  // Stable per-session key for OpenAI prompt-cache routing (body param).
  void setPromptCacheKey(const QString &key) { promptCacheKey_ = key; }
  void setReasoningEffort(const QString &effort) { reasoningEffort_ = effort; }
  void setStallTimeout(int milliseconds) { stallTimeout_ = milliseconds; }

  bool running() const { return running_; }
  QString requestId() const { return requestId_; }

  void start(const QString &requestId, const QVector<ChatTurnMessage> &messages,
             const QVector<ToolSchema> &tools);
  void abort();

signals:
  void textDelta(const QString &requestId, const QString &delta);
  void reasoningDelta(const QString &requestId, const QString &delta);
  void toolCallReady(const QString &requestId, const ChatToolCall &call);
  void usageReceived(const QString &requestId, const QJsonObject &usage);
  void retrying(const QString &requestId, int attempt, const QString &message, qint64 delayMs);
  // resetAtMs == 0 clears the waiting state (request resumed or ended).
  void rateLimitWaiting(const QString &requestId, qint64 resetAtMs, const QString &message);
  void contextOverflow(const QString &requestId, const QString &message);
  void finished(const QString &requestId, const QString &finishReason);
  void failed(const QString &requestId, const QString &message, bool aborted);

private:
  struct Block {
    QString type;
    QString id;
    QString name;
    QString text;
    QString json;
  };

  bool isAnthropic() const;
  QNetworkRequest makeRequest() const;
  void sendOpenAi(const QVector<ChatTurnMessage> &messages, const QVector<ToolSchema> &tools);
  void sendAnthropic(const QVector<ChatTurnMessage> &messages, const QVector<ToolSchema> &tools);
  void attachReply(QNetworkReply *reply);
  void processEvents();
  void handleOpenAiEvent(const QString &data);
  void handleAnthropicEvent(const QString &event, const QString &data);
  void finishOnce(const QString &reason);
  void failOnce(const QString &message, bool aborted);
  void settleSilently();
  void resetStreamState();
  void flushOpenAiCalls();
  bool tryJsonFallback();
  void scheduleRetry(int delayMs, const QString &message);
  void scheduleRateLimitWait(int delayMs, qint64 resetAtMs, const QString &message);

  QNetworkAccessManager nam_;
  QPointer<QNetworkReply> reply_;
  SseParser parser_;
  QByteArray buffer_;
  QByteArray rawHead_;
  QTimer stallTimer_;

  QString baseUrl_;
  QString apiKey_;
  QString model_;
  QString providerHint_;
  QString promptCacheKey_;
  QString reasoningEffort_;
  double temperature_ = 0.7;
  int maxTokens_ = 4096;
  int stallTimeout_ = 180000;

  QString requestId_;
  bool running_ = false;
  bool aborted_ = false;
  bool settled_ = false;

  QVector<ChatToolCall> pendingCalls_;
  QMap<int, ChatToolCall> openAiCalls_;
  QMap<int, Block> anthropicBlocks_;

  // Retry / fallback state (chat.js fetchWithRetry + overflow + JSON body).
  QVector<ChatTurnMessage> lastMessages_;
  QVector<ToolSchema> lastTools_;
  QByteArray rawBody_;
  QJsonObject usage_;
  QJsonObject anthropicUsageRaw_;
  QSet<QString> emittedCallIds_;
  int retryAttempt_ = 0;
  bool emittedAny_ = false;
  bool overflowSignalled_ = false;
};

} // namespace lazycoder
