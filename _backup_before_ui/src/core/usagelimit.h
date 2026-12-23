// Parsing of provider usage-limit errors so the desktop and the CLI can
// offer the same recovery the T3 client does: "Resume at reset" and
// "Snooze until reset" instead of a dead error card.
#pragma once

#include <QString>

namespace lazycoder {

struct UsageLimitInfo {
  bool limited = false; // the message is a usage/quota limit, not a transient error
  qint64 resetAtMs = 0;  // when the limit lifts; 0 when the message carries no time
};

// Case-insensitive scan of an error message:
//   "Individual quota reached. ... Resets in 20m46s."
//   "Usage limit reached. Retry after 11:52 AM (Asia/Calcutta)."
//   {"error": "rate limited", "retry_after": 900}
// nowMs anchors relative durations and the next occurrence of a clock time.
UsageLimitInfo parseUsageLimit(const QString &message, qint64 nowMs);

// "Resets 11:52 AM" (local time), "Reset passed - retry now", or
// "Reset time unavailable - retry manually" when resetAtMs is 0.
QString usageResetDescription(qint64 resetAtMs, qint64 nowMs);

} // namespace lazycoder
