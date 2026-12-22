// Incremental Server-Sent Events parser used by the streaming chat client.
// Handles split chunks, CRLF, comments, multi-line data and named events.
#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace lazycoder {

struct SseEvent {
  QString event;
  QString data;
};

class SseParser {
public:
  QVector<SseEvent> feed(const QByteArray &chunk);
  void reset();

private:
  void dispatch(QVector<SseEvent> &out);
  QByteArray buffer_;
  QString eventName_;
  QStringList dataLines_;
};

} // namespace lazycoder
