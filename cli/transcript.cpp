#include "transcript.h"

#include "termkeys.h"

#include <QJsonObject>

namespace lazycoder {
namespace {

QString attachmentNote(const QJsonArray &attachments)
{
  QStringList notes;
  for (const QJsonValue &value : attachments) {
    const QJsonObject object = value.toObject();
    const QString name = object.value(QStringLiteral("name")).toString();
    const QString mime = object.value(QStringLiteral("mime")).toString();
    if (mime.startsWith(QStringLiteral("image/")) && !name.isEmpty()) {
      notes.append(QStringLiteral("[image: %1]").arg(name));
    }
  }
  return notes.join(QLatin1Char(' '));
}

} // namespace

void Transcript::clear()
{
  blocks_.clear();
  toolIndex_.clear();
}

void Transcript::seed(const Session &session)
{
  clear();
  for (const Message &message : session.messages) {
    if (message.isUser()) {
      TranscriptBlock block;
      block.kind = TranscriptBlock::Kind::User;
      block.messageId = message.id;
      block.text = message.content;
      const QString note = attachmentNote(message.attachments);
      if (!note.isEmpty()) {
        if (!block.text.isEmpty()) block.text += QLatin1Char('\n');
        block.text += note;
      }
      if (!block.text.isEmpty()) blocks_.append(block);
      continue;
    }
    if (message.isAssistant()) {
      bool sawPart = false;
      for (const QJsonValue &partValue : message.parts) {
        const QJsonObject part = partValue.toObject();
        const QString type = part.value(QStringLiteral("type")).toString();
        TranscriptBlock block;
        block.messageId = message.id;
        if (type == QStringLiteral("text")) {
          block.kind = TranscriptBlock::Kind::AssistantText;
          block.text = part.value(QStringLiteral("text")).toString();
        } else if (type == QStringLiteral("reasoning")) {
          block.kind = TranscriptBlock::Kind::Reasoning;
          block.text = part.value(QStringLiteral("text")).toString();
        } else if (type == QStringLiteral("retry")) {
          block.kind = TranscriptBlock::Kind::Retry;
          block.attempt = part.value(QStringLiteral("attempt")).toInt();
          block.text = part.value(QStringLiteral("message")).toString();
        } else if (type == QStringLiteral("tool")) {
          const QString toolId = part.value(QStringLiteral("id")).toString();
          const ToolCall *call = nullptr;
          for (const ToolCall &candidate : message.toolCalls) {
            if (candidate.id == toolId) {
              call = &candidate;
              break;
            }
          }
          if (!call) continue;
          block.kind = TranscriptBlock::Kind::Tool;
          block.tool = *call;
          toolIndex_.insert(call->id, blocks_.size());
        } else {
          continue;
        }
        if (block.kind != TranscriptBlock::Kind::Tool && block.text.isEmpty()) continue;
        blocks_.append(block);
        sawPart = true;
      }
      if (!sawPart) {
        if (!message.reasoning.isEmpty()) {
          TranscriptBlock block;
          block.kind = TranscriptBlock::Kind::Reasoning;
          block.messageId = message.id;
          block.text = message.reasoning;
          blocks_.append(block);
        }
        for (const ToolCall &call : message.toolCalls) {
          TranscriptBlock block;
          block.kind = TranscriptBlock::Kind::Tool;
          block.messageId = message.id;
          block.tool = call;
          toolIndex_.insert(call.id, blocks_.size());
          blocks_.append(block);
        }
        if (!message.content.isEmpty()) {
          TranscriptBlock block;
          block.kind = TranscriptBlock::Kind::AssistantText;
          block.messageId = message.id;
          block.text = message.content;
          blocks_.append(block);
        }
      }
      if (message.streaming) {
        for (TranscriptBlock &block : blocks_) {
          if (block.messageId == message.id) block.streaming = true;
        }
      }
      if (!message.error.isEmpty()) {
        TranscriptBlock block;
        block.kind = TranscriptBlock::Kind::Error;
        block.messageId = message.id;
        block.text = message.error;
        blocks_.append(block);
      }
      continue;
    }
    if (message.role == QStringLiteral("system") && !message.content.isEmpty()) {
      TranscriptBlock block;
      block.kind = TranscriptBlock::Kind::System;
      block.messageId = message.id;
      block.text = message.content;
      blocks_.append(block);
    }
  }
}

void Transcript::appendUser(const QString &messageId, const QString &content)
{
  TranscriptBlock block;
  block.kind = TranscriptBlock::Kind::User;
  block.messageId = messageId;
  block.text = content;
  blocks_.append(block);
}

void Transcript::appendSystem(const QString &text)
{
  if (text.isEmpty()) return;
  TranscriptBlock block;
  block.kind = TranscriptBlock::Kind::System;
  block.text = text;
  blocks_.append(block);
}

void Transcript::appendError(const QString &text)
{
  if (text.isEmpty()) return;
  TranscriptBlock block;
  block.kind = TranscriptBlock::Kind::Error;
  block.text = text;
  blocks_.append(block);
}

void Transcript::appendStreaming(const QString &messageId, TranscriptBlock::Kind kind,
                                  const QString &delta)
{
  if (delta.isEmpty()) return;
  if (!blocks_.isEmpty()) {
    TranscriptBlock &last = blocks_.last();
    if (last.kind == kind && last.messageId == messageId && last.streaming) {
      last.text += delta;
      return;
    }
  }
  TranscriptBlock block;
  block.kind = kind;
  block.messageId = messageId;
  block.text = delta;
  block.streaming = true;
  blocks_.append(block);
}

void Transcript::appendAssistantText(const QString &messageId, const QString &delta)
{
  appendStreaming(messageId, TranscriptBlock::Kind::AssistantText, delta);
}

void Transcript::appendReasoning(const QString &messageId, const QString &delta)
{
  appendStreaming(messageId, TranscriptBlock::Kind::Reasoning, delta);
}

void Transcript::appendRetry(const QString &messageId, int attempt, const QString &message)
{
  TranscriptBlock block;
  block.kind = TranscriptBlock::Kind::Retry;
  block.messageId = messageId;
  block.attempt = attempt;
  block.text = message;
  block.streaming = true;
  blocks_.append(block);
}

void Transcript::upsertTool(const QString &messageId, const ToolCall &call)
{
  const auto it = toolIndex_.constFind(call.id);
  if (it != toolIndex_.constEnd() && it.value() < blocks_.size()) {
    TranscriptBlock &block = blocks_[it.value()];
    block.tool = call;
    block.streaming = call.status == QStringLiteral("running");
    return;
  }
  TranscriptBlock block;
  block.kind = TranscriptBlock::Kind::Tool;
  block.messageId = messageId;
  block.tool = call;
  block.streaming = call.status == QStringLiteral("running");
  toolIndex_.insert(call.id, blocks_.size());
  blocks_.append(block);
}

void Transcript::finishMessage(const QString &messageId)
{
  for (TranscriptBlock &block : blocks_) {
    if (block.messageId == messageId) block.streaming = false;
  }
}

QStringList wrapText(const QString &text, int width)
{
  QStringList lines;
  if (width < 1) width = 1;
  const QStringList paragraphs = text.split(QLatin1Char('\n'));
  for (const QString &paragraph : paragraphs) {
    if (paragraph.isEmpty()) {
      lines.append(QString());
      continue;
    }
    QString current;
    int currentWidth = 0;
    const auto appendLine = [&lines](const QString &line) {
      QString trimmed = line;
      while (trimmed.endsWith(QLatin1Char(' '))) trimmed.chop(1);
      lines.append(trimmed);
    };
    const QStringList words = paragraph.split(QLatin1Char(' '), Qt::KeepEmptyParts);
    for (const QString &word : words) {
      const int wordWidth = cliTextWidth(word);
      if (!current.isEmpty() && currentWidth + 1 + wordWidth <= width) {
        current += QLatin1Char(' ') + word;
        currentWidth += 1 + wordWidth;
        continue;
      }
      if (!current.isEmpty()) appendLine(current);
      if (wordWidth <= width) {
        current = word;
        currentWidth = wordWidth;
        continue;
      }
      // Hard-break an overlong word by terminal cells.
      current.clear();
      currentWidth = 0;
      int segmentWidth = 0;
      for (const QChar &ch : word) {
        if (ch.isHighSurrogate()) {
          current += ch;
          continue;
        }
        const int charWidth = cliCharWidth(ch.unicode());
        if (segmentWidth + charWidth > width && !current.isEmpty()) {
          appendLine(current);
          current.clear();
          segmentWidth = 0;
        }
        current += ch;
        segmentWidth += charWidth;
      }
      currentWidth = segmentWidth;
    }
    appendLine(current);
  }
  return lines;
}

} // namespace lazycoder
