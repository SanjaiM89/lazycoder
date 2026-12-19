#include "agent/sse.h"

namespace lazycoder {

QVector<SseEvent> SseParser::feed(const QByteArray &chunk)
{
  QVector<SseEvent> events;
  buffer_.append(chunk);
  // Bound memory against a misbehaving endpoint streaming without line
  // terminators (the chat client's 16 MiB cap covers the raw body, not
  // this parser's retained state): drop the in-flight event and resync.
  if (buffer_.size() > 16 * 1024 * 1024 || dataLines_.size() > 10000) {
    reset();
    return events;
  }

  int offset = 0;
  int newline = buffer_.indexOf('\n', offset);
  while (newline >= 0) {
    QByteArray raw = buffer_.mid(offset, newline - offset);
    offset = newline + 1;
    if (raw.endsWith('\r')) raw.chop(1);

    const QString line = QString::fromUtf8(raw);
    if (line.isEmpty()) {
      dispatch(events);
    } else if (line.startsWith(QLatin1Char(':'))) {
      // comment / keep-alive
    } else {
      const qsizetype colon = line.indexOf(QLatin1Char(':'));
      const QString field = colon < 0 ? line : line.left(colon);
      QString value = colon < 0 ? QString() : line.mid(colon + 1);
      if (value.startsWith(QLatin1Char(' '))) value.remove(0, 1);
      if (field == QStringLiteral("event")) eventName_ = value;
      else if (field == QStringLiteral("data")) dataLines_.append(value);
      // id / retry are not needed by the chat streams.
    }
    newline = buffer_.indexOf('\n', offset);
  }
  if (offset > 0) buffer_.remove(0, offset);
  return events;
}

void SseParser::reset()
{
  buffer_.clear();
  eventName_.clear();
  dataLines_.clear();
}

void SseParser::dispatch(QVector<SseEvent> &out)
{
  if (!dataLines_.isEmpty()) {
    out.append(SseEvent{eventName_, dataLines_.join(QLatin1Char('\n'))});
  }
  eventName_.clear();
  dataLines_.clear();
}

} // namespace lazycoder
