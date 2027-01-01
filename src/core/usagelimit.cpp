#include "core/usagelimit.h"

#include <QDateTime>
#include <QRegularExpression>
#include <QTimeZone>

namespace lazycoder {
namespace {

constexpr auto kCaseInsensitive = QRegularExpression::CaseInsensitiveOption;

bool looksLikeLimit(const QString &text)
{
  static const QRegularExpression limitRe(
      QStringLiteral("usage limit|quota|limit reached|rate limit|too many requests|"
                     "out of credits|insufficient credits|weekly limit|daily limit"),
      kCaseInsensitive);
  if (limitRe.match(text).hasMatch()) return true;
  // A bare 429 only counts when it also hints at a retry/reset window.
  if (text.contains(QStringLiteral("429"))) {
    static const QRegularExpression hintRe(QStringLiteral("retry|reset|try again"), kCaseInsensitive);
    return hintRe.match(text).hasMatch();
  }
  return false;
}

// "20m46s", "1h 2m", "45 seconds" -> milliseconds.
qint64 durationMs(const QString &unitText)
{
  static const QRegularExpression unitRe(
      QStringLiteral("(\\d+)\\s*(h|hours?|m|mins?|minutes?|s|secs?|seconds?)"),
      kCaseInsensitive);
  qint64 ms = 0;
  auto it = unitRe.globalMatch(unitText);
  while (it.hasNext()) {
    const QRegularExpressionMatch match = it.next();
    const qint64 value = match.captured(1).toLongLong();
    const QString unit = match.captured(2).toLower();
    if (unit.startsWith(QLatin1Char('h'))) ms += value * 3600 * 1000;
    else if (unit.startsWith(QLatin1Char('m'))) ms += value * 60 * 1000;
    else ms += value * 1000;
  }
  return ms;
}

qint64 nextClockMs(int hour, int minute, bool hasAmPm, bool pm, const QString &zoneName,
                   qint64 nowMs)
{
  QTimeZone zone = zoneName.isEmpty() ? QTimeZone::systemTimeZone()
                                      : QTimeZone(zoneName.toUtf8());
  if (!zone.isValid()) zone = QTimeZone::systemTimeZone();
  const QDateTime now = QDateTime::fromMSecsSinceEpoch(nowMs, zone);
  QVector<int> hours;
  if (hasAmPm) {
    hours.append((hour % 12) + (pm ? 12 : 0));
  } else if (hour > 12) {
    hours.append(hour);
  } else {
    hours.append(hour);
    if (hour < 12) hours.append(hour + 12);
  }
  qint64 best = 0;
  for (int h : hours) {
    if (h < 0 || h > 23) continue;
    QDateTime candidate(now.date(), QTime(h, minute), zone);
    if (candidate.toMSecsSinceEpoch() <= nowMs) candidate = candidate.addDays(1);
    const qint64 ms = candidate.toMSecsSinceEpoch();
    if (best == 0 || ms < best) best = ms;
  }
  return best;
}

} // namespace

UsageLimitInfo parseUsageLimit(const QString &message, qint64 nowMs)
{
  UsageLimitInfo info;
  if (message.trimmed().isEmpty()) return info;
  info.limited = looksLikeLimit(message);
  if (!info.limited) return info;

  // Relative durations win: "Resets in 20m46s", "retry in 2 hours".
  static const QRegularExpression inRe(
      QStringLiteral("\\b(?:resets?|retry|try again|available)\\s+in\\s+"
                     "((?:\\d+\\s*(?:h|hours?|m|mins?|minutes?|s|secs?|seconds?)\\s*[,.]?\\s*)+)"),
      kCaseInsensitive);
  if (const auto match = inRe.match(message); match.hasMatch()) {
    const qint64 ms = durationMs(match.captured(1));
    if (ms > 0) {
      info.resetAtMs = nowMs + ms;
      return info;
    }
  }
  // Epoch/relative seconds in a JSON body: "retry_after": 900.
  static const QRegularExpression retryAfterRe(
      QStringLiteral("\"?(?:retry_after|retryAfter|reset_after|resetAfter)\"?\\s*[:=]\\s*(\\d+)"));
  if (const auto match = retryAfterRe.match(message); match.hasMatch()) {
    info.resetAtMs = nowMs + match.captured(1).toLongLong() * 1000;
    return info;
  }
  // Window wording: "100000 tokens per 60 seconds per account".
  static const QRegularExpression perWindowRe(
      QStringLiteral("\\bper\\s+(\\d+)\\s*(hours?|hrs?|h|minutes?|mins?|m|seconds?|secs?|s)\\b"),
      kCaseInsensitive);
  if (const auto match = perWindowRe.match(message); match.hasMatch()) {
    const qint64 ms = durationMs(match.captured(1) + QLatin1Char(' ') + match.captured(2));
    if (ms > 0) {
      info.resetAtMs = nowMs + ms;
      return info;
    }
  }

  // Absolute clock time: "Retry after 11:52 AM (Asia/Calcutta)",
  // "Resets 11:52 AM", "try again at 14:05".
  static const QRegularExpression clockRe(
      QStringLiteral("(?:retry after|resets?|reset at|try again|available)\\s*(?:at|after|on)?\\s*"
                     "(\\d{1,2})(?::(\\d{2}))?\\s*([ap]\\.?\\s*m\\.?)?"
                     "(?:\\s*\\(([^)]+)\\))?"),
      kCaseInsensitive);
  if (const auto match = clockRe.match(message); match.hasMatch()) {
    const int hour = match.captured(1).toInt();
    const int minute = match.captured(2).isEmpty() ? 0 : match.captured(2).toInt();
    QString ampm = match.captured(3).toLower();
    ampm.remove(QLatin1Char('.'));
    ampm.remove(QLatin1Char(' '));
    const QString zoneName = match.captured(4).trimmed();
    if (hour >= 0 && hour <= 23 && minute >= 0 && minute <= 59) {
      info.resetAtMs = nextClockMs(hour, minute, !ampm.isEmpty(), ampm.startsWith(QLatin1Char('p')),
                                   zoneName, nowMs);
    }
  }
  return info;
}

QString usageResetDescription(qint64 resetAtMs, qint64 nowMs)
{
  if (resetAtMs <= 0) return QStringLiteral("Reset time unavailable - retry manually");
  if (resetAtMs <= nowMs) return QStringLiteral("Reset passed - retry now");
  const QDateTime at = QDateTime::fromMSecsSinceEpoch(resetAtMs);
  const QDateTime now = QDateTime::fromMSecsSinceEpoch(nowMs);
  if (at.date() != now.date())
    return QStringLiteral("Resets %1 on %2").arg(at.toString(QStringLiteral("h:mm AP")),
                                               at.toString(QStringLiteral("MMM d")));
  return QStringLiteral("Resets %1").arg(at.toString(QStringLiteral("h:mm AP")));
}

} // namespace lazycoder
