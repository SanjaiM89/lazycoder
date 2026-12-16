// The conversation thread: user bubbles, assistant messages with the
// thinking panel and markdown body, streaming updates routed by request id,
// and the worked-for footer.
#pragma once

#include "core/conversationstore.h"
#include "ui/thinkingpanel.h"

#include <QHash>
#include <QWidget>

namespace lazycoder {

struct LiveStream {
  QString requestId;
  QString sessionId;
  QString messageId;
  QString content;
  QString reasoning;
  QJsonArray parts; // mirror of Message.parts while streaming
  PartDeltaBuffer partsBuffer; // buffered deltas not yet merged into parts
  QVector<ToolCall> toolCalls;
  bool running = false;
  qint64 startedAt = 0;
  qint64 outputChars = 0;
  qint64 firstDeltaAt = 0;
  // Generation-active time for the live tok/s pill (delta gaps capped at
  // 1s, mirroring AgentLoop's clock): tool pauses must not dilute it.
  qint64 lastDeltaAt = 0;
  qint64 generationMs = 0;
};

class ThreadView : public QWidget {
  Q_OBJECT
public:
  explicit ThreadView(QWidget *parent = nullptr);

  void setSession(const Session &session, const LiveStream *live = nullptr);
  void beginAssistant(const QString &requestId, const QString &messageId);
  void appendText(const QString &requestId, const QString &delta);
  void appendReasoning(const QString &requestId, const QString &delta);
  void toolStarted(const QString &requestId, const ToolCall &call);
  void toolFinished(const QString &requestId, const ToolCall &call);
  void retryStatus(const QString &requestId, int attempt, const QString &message, qint64 delayMs);
  void finishAssistant(const QString &requestId);
  void failAssistant(const QString &requestId, const QString &message);
  void appendUserMessage(const Message &message);
  void scrollToBottom();
  bool scrollToToolCall(const QString &toolCallId);

protected:
  void resizeEvent(QResizeEvent *event) override;

signals:
  void retryRequested();
  void copyRequested(const QString &text);
  void continueRequested(const Message &message);
  void openChangeRequested(const QString &path);
  void reviewRequested(const QString &path);
  void undoRequested();
  void openSubagentRequested(const QString &sessionId);

private:
  class AssistantMessage;
  AssistantMessage *liveMessage(const QString &requestId);
  void clearMessages();
  void addUserMessage(const Message &message);
  void addAssistantMessage(const Message &message);

  class ScrollArea *scroll_ = nullptr;
  QWidget *content_ = nullptr;
  class QVBoxLayout *layout_ = nullptr;
  QWidget *empty_ = nullptr;
  QHash<QString, AssistantMessage *> live_;
  QString lastSessionSignature_;
  bool stickToBottom_ = true;
  class IconButton *jump_ = nullptr;
};

} // namespace lazycoder
