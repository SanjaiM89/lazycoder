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
  // Text + reasoning + tool-argument characters (the live output estimate).
  qint64 outputChars = 0;
  qint64 firstDeltaAt = 0;
  // Generation-active time for the live tok/s pill: wall time while the
  // model is producing output, paused while tools execute. generationMs
  // holds completed spans; generationResumedAt is the open span start
  // (0 while paused or before the first delta).
  qint64 generationMs = 0;
  qint64 generationResumedAt = 0;
  // Concrete usage reported by the engine for this turn (cumulative across
  // steps); replaces the live character estimate as soon as it arrives.
  QJsonObject realUsage;
  qint64 contextTokens = 0;
  QString model;
  // While > 0 the turn is waiting out a provider rate limit until this instant.
  qint64 rateLimitResetAtMs = 0;
  int runningToolCount() const
  {
    int count = 0;
    for (const ToolCall &call : toolCalls)
      if (call.status == QStringLiteral("running")) ++count;
    return count;
  }
};

class ThreadView : public QWidget {
  Q_OBJECT
public:
  explicit ThreadView(QWidget *parent = nullptr);

  void setSession(const Session &session, const LiveStream *live = nullptr);
  bool hasLiveAssistant(const QString &requestId) const;
  void beginAssistant(const QString &requestId, const QString &messageId);
  void appendText(const QString &requestId, const QString &delta);
  void appendReasoning(const QString &requestId, const QString &delta);
  void toolStarted(const QString &requestId, const ToolCall &call);
  void toolFinished(const QString &requestId, const ToolCall &call);
  void toolOutput(const QString &requestId, const QString &callId, const QString &chunk);
  void retryStatus(const QString &requestId, int attempt, const QString &message, qint64 delayMs);
  void rateLimitStatus(const QString &requestId, qint64 resetAtMs, const QString &message);
  void finishAssistant(const QString &requestId);
  void failAssistant(const QString &requestId, const QString &message);
  void appendUserMessage(const Message &message);
  // Render-only: hide a known injected prefix (e.g. a role system prompt
  // prepended to CLI-engine turns) from user bubbles. Stored messages are
  // untouched; the prefix ends at the first "\n---\n" separator.
  void setStripUserPrefix(const QString &prefix) { stripUserPrefix_ = prefix.trimmed(); }
  void scrollToBottom();
  bool scrollToToolCall(const QString &toolCallId);
  // User-driven expansion/collapse: stop auto-sticking to the bottom so the
  // growing body does not yank the transcript past the row that was clicked.
  void holdScrollPosition();

  // DeepSeek Harness conversation column: adaptive by default
  // (clamp(680, 64% of the view, 880)), overridden by a dragged width
  // preference (0 = adaptive).
  void setContentWidthPreference(int width);
  int contentWidthPreference() const { return widthPreference_; }
  int contentWidth() const { return contentWidth_; }
  // Embedded occurrences (the side thread) keep the adaptive column but do
  // not offer drag handles.
  void setWidthHandlesEnabled(bool enabled);

protected:
  void paintEvent(QPaintEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;

signals:
  void retryRequested();
  void stopRequested();
  void uncompactRequested();
  void copyRequested(const QString &text);
  void continueRequested(const Message &message);
  void openChangeRequested(const QString &path);
  void reviewRequested(const QString &path);
  void undoRequested();
  void openSubagentRequested(const QString &sessionId);
  // A file or image in the transcript was clicked: open it. The path may be
  // workspace-relative, absolute, or a materialized attachment in the temp dir.
  void fileOpenRequested(const QString &path);
  // The column was dragged to a new width: persist the preference.
  void contentWidthChanged(int width);
  // The resolved column width changed (resize, panel toggle or drag). The
  // composer bars follow it; this one is not persisted.
  void columnWidthChanged(int width);

private:
  class AssistantMessage;
  AssistantMessage *liveMessage(const QString &requestId);
  QString stripUserPrefixFrom(const QString &content) const;
  void clearMessages();
  void clearSessionCache();
  void addUserMessage(const Message &message);
  void addAssistantMessage(const Message &message);
  void updateContentWidth();
  void positionWidthHandles(int side);

  class ScrollArea *scroll_ = nullptr;
  QWidget *content_ = nullptr;
  class QVBoxLayout *layout_ = nullptr;
  QWidget *empty_ = nullptr;
  class GlisseLoaderOverlay *loader_ = nullptr;
  struct CachedSession {
    QWidget *content = nullptr;
    QVBoxLayout *layout = nullptr;
    QWidget *empty = nullptr;
    QString signature;
  };
  QHash<QString, CachedSession> sessionCache_;
  QStringList sessionCacheOrder_;
  QString activeCacheKey_;
  QHash<QString, AssistantMessage *> live_;
  QString lastSessionSignature_;
  bool stickToBottom_ = true;
  QString stripUserPrefix_;
  bool layoutSyncPending_ = false;
  class IconButton *jump_ = nullptr;
  QWidget *leftHandle_ = nullptr;
  QWidget *rightHandle_ = nullptr;
  int widthPreference_ = 0;
  int contentWidth_ = 0;
  bool handlesEnabled_ = true;
};

} // namespace lazycoder
