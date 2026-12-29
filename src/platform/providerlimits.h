// Live subscription / quota window limits for agent providers.
// Collectors read local credentials (never written or logged) and query the
// provider's usage endpoint or CLI. Safe to call from worker threads.
#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

namespace lazycoder {

struct ProviderLimitWindow {
  QString id;
  QString label;
  double usedPercent = 0; // 0..100, clamped
  qint64 resetAtMs = 0;
  QString status; // ok | rate-limited
};

struct ProviderLimitInfo {
  QString provider;
  QString label;
  QString billing; // subscription | api-key | free | unavailable | error
  QString plan;
  QString note;
  QVector<ProviderLimitWindow> windows;
  bool pending = false;
  qint64 fetchedAtMs = 0;

  bool usable() const
  {
    return billing == QStringLiteral("subscription") || billing == QStringLiteral("api-key")
        || !windows.isEmpty();
  }
};

// Pure parsers (exposed for unit tests).
ProviderLimitInfo parseClaudeUsageJson(const QByteArray &json);
ProviderLimitInfo parseOpenCodeUsageJson(const QByteArray &json, int httpStatus);
ProviderLimitInfo parseAntigravityUsageJson(const QByteArray &json);
ProviderLimitInfo parseCodexUsageJson(const QByteArray &json);

// Collectors.
ProviderLimitInfo collectClaudeLimits(const QString &claudeApiKey);
ProviderLimitInfo collectOpenCodeLimits(const QString &opencodeApiKey);
ProviderLimitInfo collectAntigravityLimits(const QString &agyPath);
ProviderLimitInfo collectCodexLimits();

} // namespace lazycoder
