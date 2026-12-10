// Usage collector for the dashboard. Port of qoder-rebuild/src/main/services/
// usage.js: this app's own session usage plus locally installed agent tools
// (Claude Code transcripts, OpenCode stats), aggregated into hourly/daily
// series. Antigravity's SQLite usage store is not read by this build yet.
#pragma once

#include <QHash>
#include <QPair>
#include <QString>
#include <QVector>

namespace lazycoder {

class ConversationStore;

struct UsageRecord {
  QString provider;
  QString model;
  QString sessionId;
  qint64 timestampMs = 0;
  qint64 uncachedInputTokens = 0;
  qint64 cachedInputTokens = 0;
  qint64 cacheCreationTokens = 0;
  qint64 outputTokens = 0;
  qint64 reasoningTokens = 0;
  qint64 totalTokens = 0;
  double costUsd = 0;
};

struct UsageProviderRow {
  QString kind;
  int sessions = 0;
  qint64 tokens = 0;
  double costUsd = 0;
  double share = 0;
  double costShare = 0;
};

struct UsageModelRow {
  QString provider;
  QString model;
  int sessions = 0;
  qint64 tokens = 0;
  double costUsd = 0;
  double share = 0;
};

struct UsageSeriesBucket {
  qint64 start = 0;
  QHash<QString, qint64> values; // provider -> tokens
};

struct UsageTotals {
  qint64 tokens = 0;
  qint64 input = 0;
  qint64 cacheRead = 0;
  qint64 cacheWrite = 0;
  qint64 output = 0;
  qint64 reasoning = 0;
  double costUsd = 0;
  int sessions = 0;
};

struct UsageSource {
  QString kind;
  QString label;
  bool available = false;
  int sessions = 0;
  QString note;
};

struct UsageSummary {
  int days = 1;
  qint64 from = 0;
  qint64 to = 0;
  QString resolution; // "hour" | "day"
  QVector<UsageProviderRow> providers;
  QVector<UsageModelRow> models;
  QVector<UsageSeriesBucket> series;
  UsageTotals totals;
  QVector<UsageSource> sources;
};

class UsageService {
public:
  explicit UsageService(ConversationStore *store);

  // usage.js summary(): windowDays snapped to 1/7/30/90, cached 60s.
  UsageSummary summary(int days);

private:
  struct SourceInfo {
    QString id;
    QString label;
    QString status; // ok | partial | missing
    int sessions = 0;
    QString message;
  };

  SourceInfo collectOwn(qint64 sinceMs, QVector<UsageRecord> &records);
  SourceInfo collectClaude(qint64 sinceMs, QVector<UsageRecord> &records);
  SourceInfo collectOpenCode(int days, qint64 from, qint64 to, QVector<UsageRecord> &records);
  SourceInfo collectAntigravity(QVector<UsageRecord> &records);
  UsageSummary aggregate(int days, qint64 from, qint64 to, const QVector<UsageRecord> &records,
                         const QVector<SourceInfo> &sources,
                         const QHash<QString, int> &providerSessions);

  ConversationStore *store_;
  QHash<int, QPair<qint64, UsageSummary>> cache_; // windowDays -> (at, value)
};

} // namespace lazycoder
