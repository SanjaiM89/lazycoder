// Display model for one session's conversation in the terminal front-ends.
// Fed from ConversationStore seeds (history) and AgentLoop streaming signals
// (live turns) by CliApp; rendered by the TUI/plain front-ends. Blocks keep
// the store's part order (text / reasoning / tool / retry) so a resumed or
// still-streaming session reads exactly like the desktop thread.
#pragma once

#include "core/conversationstore.h"

#include <QHash>
#include <QString>
#include <QVector>

namespace lazycoder {

struct TranscriptBlock {
  enum class Kind { User, AssistantText, Reasoning, Tool, Retry, System, Error };
  Kind kind = Kind::System;
  QString messageId; // owning store message (tool blocks: the assistant message)
  QString text;
  ToolCall tool; // Kind::Tool only
  int attempt = 0; // Kind::Retry only
  bool streaming = false;
};

class Transcript {
public:
  void clear();
  void seed(const Session &session);

  void appendUser(const QString &messageId, const QString &content);
  void appendSystem(const QString &text);
  void appendError(const QString &text);
  void appendAssistantText(const QString &messageId, const QString &delta);
  void appendReasoning(const QString &messageId, const QString &delta);
  void appendRetry(const QString &messageId, int attempt, const QString &message);
  // Insert-or-update a tool block (started/updated/finished all use this).
  void upsertTool(const QString &messageId, const ToolCall &call);
  void finishMessage(const QString &messageId);

  const QVector<TranscriptBlock> &blocks() const { return blocks_; }
  bool isEmpty() const { return blocks_.isEmpty(); }

private:
  void appendStreaming(const QString &messageId, TranscriptBlock::Kind kind, const QString &delta);
  QVector<TranscriptBlock> blocks_;
  QHash<QString, int> toolIndex_; // tool call id -> block index
};

// Word-wrap one paragraph-aware text into display lines of at most `width`
// terminal cells. Explicit newlines are preserved; overlong words hard-break.
QStringList wrapText(const QString &text, int width);

} // namespace lazycoder
