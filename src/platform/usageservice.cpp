#include "platform/usageservice.h"

#include "core/conversationstore.h"
#include "core/tokens.h"

#include <algorithm>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>

namespace lazycoder {

namespace {

constexpr qint64 kHourMs = 60LL * 60 * 1000;
constexpr qint64 kDayMs = 24 * kHourMs;

qint64 tokenCount(const QJsonValue &value)
{
  const double n = value.toDouble(0.0);
  return n > 0 ? qint64(qRound(n)) : 0;
}

bool makeRecord(UsageRecord *record, const QString &provider, const QString &model,
                const QString &sessionId, qint64 timestampMs, qint64 uncached, qint64 cached,
                qint64 cacheWrite, qint64 output, qint64 reasoning, double costUsd)
{
  record->provider = provider;
  record->model = model.isEmpty() ? QStringLiteral("unknown") : model;
  record->sessionId = sessionId;
  record->timestampMs = timestampMs;
  record->uncachedInputTokens = uncached;
  record->cachedInputTokens = cached;
  record->cacheCreationTokens = cacheWrite;
  record->outputTokens = output;
  record->reasoningTokens = reasoning;
  record->totalTokens = uncached + cached + cacheWrite + output;
  record->costUsd = costUsd;
  return record->totalTokens != 0 || costUsd != 0.0;
}

QString homePath()
{
  return QDir::homePath();
}

} // namespace

UsageService::UsageService(ConversationStore *store) : store_(store) {}

UsageService::OwnSnapshot UsageService::snapshotOwn(int days) const
{
  const int windowDays = snapDays(days);
  const qint64 sinceMs = QDateTime::currentMSecsSinceEpoch() - qint64(windowDays) * kDayMs;
  OwnSnapshot snapshot;
  QSet<QString> sessions;
  if (store_) {
    for (const Session &session : store_->sessions()) {
      for (const Message &message : session.messages) {
        if (message.usage.isEmpty()) continue;
        const qint64 at = message.createdAt > 0 ? message.createdAt : session.updatedAt;
        if (at < sinceMs) continue;
        const QJsonObject &usage = message.usage;
        const qint64 cached = tokenCount(usage.value(QStringLiteral("cacheReadTokens")));
        UsageRecord record;
        const QString model = message.extra.value(QStringLiteral("model")).toString(
            session.model.isEmpty() ? QStringLiteral("local model") : session.model);
        if (makeRecord(&record, QStringLiteral("lazycoder"), model, session.id, at,
                       qMax<qint64>(0, tokenCount(usage.value(QStringLiteral("inputTokens"))) - cached),
                       cached,
                       tokenCount(usage.value(QStringLiteral("cacheWriteTokens"))),
                       tokenCount(usage.value(QStringLiteral("outputTokens"))),
                       tokenCount(usage.value(QStringLiteral("reasoningTokens"))),
                       usage.value(QStringLiteral("costUsd")).toDouble())) {
          snapshot.records.append(record);
          sessions.insert(session.id);
        }
      }
    }
  }
  snapshot.sessions = int(sessions.size());
  return snapshot;
}

UsageSummary UsageService::computeSummary(int days, const OwnSnapshot &own) const
{
  const int windowDays = snapDays(days);
  const qint64 to = QDateTime::currentMSecsSinceEpoch();
  const qint64 from = to - qint64(windowDays) * kDayMs;

  QVector<UsageRecord> records = own.records;
  QVector<SourceInfo> sources;
  sources.append({QStringLiteral("lazycoder"), QStringLiteral("LazyCoder"), QStringLiteral("ok"),
                  own.sessions, QString()});
  sources.append(collectClaude(from, records));
  sources.append(collectOpenCode(windowDays, from, to, records));
  sources.append(collectAntigravity(records));

  QHash<QString, int> providerSessions;
  for (const SourceInfo &source : sources) providerSessions.insert(source.id, source.sessions);

  return aggregate(windowDays, from, to, records, sources, providerSessions);
}

UsageService::SourceInfo UsageService::collectClaude(qint64 sinceMs, QVector<UsageRecord> &records) const
{
  const QString configDir = qEnvironmentVariable("CLAUDE_CONFIG_DIR").trimmed();
  const QString root = configDir.isEmpty() ? homePath() + QStringLiteral("/.claude") : configDir;
  const QString projects = root + QStringLiteral("/projects");
  if (!QFileInfo(projects).isDir()) {
    return {QStringLiteral("claude"), QStringLiteral("Claude Code"), QStringLiteral("missing"), 0,
            QStringLiteral("No Claude Code transcripts found.")};
  }
  const qint64 since = sinceMs - 36 * kHourMs;
  QSet<QString> sessions;
  int scanned = 0;
  QDirIterator it(projects, QStringList{QStringLiteral("*.jsonl")}, QDir::Files,
                  QDirIterator::Subdirectories);
  int fileCount = 0;
  while (it.hasNext() && fileCount < 4000) {
    const QString path = it.next();
    ++fileCount;
    const QFileInfo info(path);
    if (info.lastModified().toMSecsSinceEpoch() < since) continue;
    ++scanned;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) continue;
    struct Accum {
      qint64 uncached = 0, cached = 0, cacheWrite = 0, output = 0;
      QString model;
      qint64 at = 0;
      QString sessionId;
    };
    QHash<QString, Accum> dedupe;
    // Stream line-by-line (never slurp whole transcripts) and skip lines
    // without a usage object before paying for a JSON parse - most lines
    // are tool results. Keeps wide-window (90d) scans affordable.
    while (!file.atEnd()) {
      const QByteArray rawLine = file.readLine();
      if (!rawLine.contains("\"usage\"")) continue;
      const QJsonDocument doc = QJsonDocument::fromJson(rawLine);
      if (!doc.isObject()) continue;
      const QJsonObject parsed = doc.object();
      if (parsed.value(QStringLiteral("type")).toString() != QStringLiteral("assistant")) continue;
      const QJsonObject message = parsed.value(QStringLiteral("message")).toObject();
      const QJsonObject usage = message.value(QStringLiteral("usage")).toObject();
      if (usage.isEmpty()) continue;
      const QString model = message.value(QStringLiteral("model")).toString();
      if (model.isEmpty() || model == QStringLiteral("<synthetic>")) continue;
      const QDateTime stamp = QDateTime::fromString(parsed.value(QStringLiteral("timestamp")).toString(),
                                                    Qt::ISODateWithMs);
      if (!stamp.isValid()) continue;
      const qint64 at = stamp.toMSecsSinceEpoch();
      if (at < sinceMs) continue;
      const QString sessionId = parsed.value(QStringLiteral("sessionId")).toString(
          QFileInfo(path).baseName());
      const QString key = message.value(QStringLiteral("id")).toString() + QLatin1Char(':')
          + parsed.value(QStringLiteral("requestId")).toString();
      Accum &acc = dedupe[key];
      acc.uncached = qMax(acc.uncached, tokenCount(usage.value(QStringLiteral("input_tokens"))));
      acc.cached = qMax(acc.cached, tokenCount(usage.value(QStringLiteral("cache_read_input_tokens"))));
      acc.cacheWrite = qMax(acc.cacheWrite, tokenCount(usage.value(QStringLiteral("cache_creation_input_tokens"))));
      acc.output = qMax(acc.output, tokenCount(usage.value(QStringLiteral("output_tokens"))));
      acc.model = model;
      acc.at = at;
      acc.sessionId = sessionId;
    }
    for (auto iter = dedupe.constBegin(); iter != dedupe.constEnd(); ++iter) {
      UsageRecord record;
      if (makeRecord(&record, QStringLiteral("claude"), iter->model, iter->sessionId, iter->at,
                     iter->uncached, iter->cached, iter->cacheWrite, iter->output, 0, 0.0)) {
        records.append(record);
        sessions.insert(iter->sessionId);
      }
    }
  }
  return {QStringLiteral("claude"), QStringLiteral("Claude Code"), QStringLiteral("ok"),
          int(sessions.size()),
          scanned ? QString() : QStringLiteral("No recent Claude Code transcripts.")};
}

UsageService::SourceInfo UsageService::collectOpenCode(int days, qint64 from, qint64 to,
                                                       QVector<UsageRecord> &records) const
{
  Q_UNUSED(from);
  const QString dataHome = qEnvironmentVariable("XDG_DATA_HOME").trimmed();
  const QString dataDir = (dataHome.isEmpty() ? homePath() + QStringLiteral("/.local/share") : dataHome)
      + QStringLiteral("/opencode");
  const bool hasData = QFileInfo(dataDir).isDir();

  QString binary = qEnvironmentVariable("OPENCODE_BIN").trimmed();
  if (binary.isEmpty()) binary = QStandardPaths::findExecutable(QStringLiteral("opencode"));
  if (binary.isEmpty()) binary = QStandardPaths::findExecutable(QStringLiteral("opencode-ai"));
  if (binary.isEmpty()) {
    const QString candidate = homePath() + QStringLiteral("/.opencode/bin/opencode");
    if (QFileInfo(candidate).isExecutable()) binary = candidate;
  }
  if (binary.isEmpty()) {
    return {QStringLiteral("opencode"), QStringLiteral("OpenCode"),
            hasData ? QStringLiteral("partial") : QStringLiteral("missing"), 0,
            hasData ? QStringLiteral("OpenCode data found, but its CLI is not available for usage totals.")
                    : QStringLiteral("OpenCode is not installed.")};
  }

  QProcess process;
  process.setProgram(binary);
  process.setArguments({QStringLiteral("stats"), QStringLiteral("--json"), QStringLiteral("--full"),
                        QStringLiteral("--days"), QString::number(qMax(1, days))});
  process.start();
  if (!process.waitForFinished(30000)) {
    process.kill();
    process.waitForFinished(1000);
    return {QStringLiteral("opencode"), QStringLiteral("OpenCode"), QStringLiteral("partial"), 0,
            QStringLiteral("OpenCode usage could not be read: timed out")};
  }
  const QJsonDocument doc = QJsonDocument::fromJson(process.readAllStandardOutput());
  if (!doc.isObject()) {
    return {QStringLiteral("opencode"), QStringLiteral("OpenCode"), QStringLiteral("partial"), 0,
            QStringLiteral("OpenCode usage could not be read: invalid stats output")};
  }
  const QJsonObject stats = doc.object();
  const qint64 rangeTo = qint64(stats.value(QStringLiteral("range")).toObject()
                                    .value(QStringLiteral("to")).toDouble()) > 0
      ? qint64(stats.value(QStringLiteral("range")).toObject().value(QStringLiteral("to")).toDouble())
      : to;
  const int sessions = int(stats.value(QStringLiteral("sessions")).toDouble());
  const QJsonArray models = stats.value(QStringLiteral("models")).toArray();
  const auto appendRecord = [&records, rangeTo](const QString &model, const QJsonObject &entry) {
    const QJsonObject tokens = entry.value(QStringLiteral("tokens")).toObject();
    const QJsonObject cache = tokens.value(QStringLiteral("cache")).toObject();
    UsageRecord record;
    if (makeRecord(&record, QStringLiteral("opencode"), model, QStringLiteral("opencode:stats"), rangeTo,
                   tokenCount(tokens.value(QStringLiteral("input"))),
                   tokenCount(cache.value(QStringLiteral("read"))),
                   tokenCount(cache.value(QStringLiteral("write"))),
                   tokenCount(tokens.value(QStringLiteral("output"))),
                   tokenCount(tokens.value(QStringLiteral("reasoning"))),
                   entry.value(QStringLiteral("cost")).toDouble())) {
      records.append(record);
    }
  };
  if (!models.isEmpty()) {
    for (const QJsonValue &value : models) {
      const QJsonObject entry = value.toObject();
      const QJsonObject model = entry.value(QStringLiteral("model")).toObject();
      const QString providerId = model.value(QStringLiteral("providerID")).toString();
      const QString id = model.value(QStringLiteral("id")).toString();
      const QString name = !providerId.isEmpty() && providerId != QStringLiteral("opencode")
          ? providerId + QLatin1Char('/') + id
          : (id.isEmpty() ? QStringLiteral("unknown") : id);
      appendRecord(name, entry);
    }
  } else {
    appendRecord(QStringLiteral("opencode"), stats);
  }
  return {QStringLiteral("opencode"), QStringLiteral("OpenCode"), QStringLiteral("ok"), sessions, QString()};
}

UsageService::SourceInfo UsageService::collectAntigravity(QVector<UsageRecord> &records) const
{
  Q_UNUSED(records);
  // antigravity-usage.js decodes the Gemini app's SQLite/protobuf store; this
  // build does not read it yet, so outside sessions are never counted.
  const QStringList roots{
      homePath() + QStringLiteral("/.gemini/antigravity"), homePath() + QStringLiteral("/.gemini/antigravity-cli"),
      homePath() + QStringLiteral("/.gemini/antigravity-ide"), homePath() + QStringLiteral("/.gemini/antigravity-backup"),
      homePath() + QStringLiteral("/.config/antigravity")};
  bool installed = false;
  for (const QString &root : roots) {
    if (QFileInfo(root).isDir()) { installed = true; break; }
  }
  if (!installed) {
    return {QStringLiteral("antigravity"), QStringLiteral("Antigravity"), QStringLiteral("missing"), 0,
            QStringLiteral("Antigravity is not installed.")};
  }
  return {QStringLiteral("antigravity"), QStringLiteral("Antigravity"), QStringLiteral("partial"), 0,
          QStringLiteral("Antigravity databases are not read by this build.")};
}

UsageSummary UsageService::aggregate(int days, qint64 from, qint64 to,
                                     const QVector<UsageRecord> &records,
                                     const QVector<SourceInfo> &sources,
                                     const QHash<QString, int> &providerSessions) const
{
  UsageSummary summary;
  summary.days = days;
  summary.from = from;
  summary.to = to;
  summary.resolution = days <= 1 ? QStringLiteral("hour") : QStringLiteral("day");
  const qint64 bucketMs = days <= 1 ? kHourMs : kDayMs;
  const qint64 start = (from / bucketMs) * bucketMs;
  const int bucketCount = int((to - start + bucketMs - 1) / bucketMs);
  for (int i = 0; i < bucketCount; ++i) {
    UsageSeriesBucket bucket;
    bucket.start = start + qint64(i) * bucketMs;
    summary.series.append(bucket);
  }

  struct ProviderAccum {
    QSet<QString> sessions;
    qint64 tokens = 0;
    double cost = 0;
  };
  struct ModelAccum {
    QString provider;
    QString model;
    QSet<QString> sessions;
    qint64 tokens = 0;
    double cost = 0;
  };
  QHash<QString, ProviderAccum> providers;
  QHash<QString, ModelAccum> models;
  UsageTotals totals;

  for (const UsageRecord &record : records) {
    if (!summary.series.isEmpty()) {
      int index = int((record.timestampMs - start) / bucketMs);
      index = qBound(0, index, summary.series.size() - 1);
      summary.series[index].values[record.provider] += record.totalTokens;
    }
    ProviderAccum &provider = providers[record.provider];
    if (!record.sessionId.isEmpty()) provider.sessions.insert(record.sessionId);
    provider.tokens += record.totalTokens;
    provider.cost += record.costUsd;

    const QString modelKey = record.provider + QLatin1Char('\0') + record.model;
    ModelAccum &model = models[modelKey];
    model.provider = record.provider;
    model.model = record.model;
    if (!record.sessionId.isEmpty()) model.sessions.insert(record.sessionId);
    model.tokens += record.totalTokens;
    model.cost += record.costUsd;

    totals.input += record.uncachedInputTokens;
    totals.cacheRead += record.cachedInputTokens;
    totals.cacheWrite += record.cacheCreationTokens;
    totals.output += record.outputTokens;
    totals.reasoning += record.reasoningTokens;
    totals.tokens += record.totalTokens;
    totals.costUsd += record.costUsd;
  }

  for (auto it = providers.constBegin(); it != providers.constEnd(); ++it) {
    UsageProviderRow row;
    row.kind = it.key();
    row.sessions = providerSessions.value(it.key(), int(it->sessions.size()));
    row.tokens = it->tokens;
    row.costUsd = it->cost;
    row.share = totals.tokens ? double(it->tokens) / double(totals.tokens) : 0;
    row.costShare = totals.costUsd > 0 ? it->cost / totals.costUsd : 0;
    summary.providers.append(row);
  }
  std::sort(summary.providers.begin(), summary.providers.end(),
            [](const UsageProviderRow &a, const UsageProviderRow &b) { return a.tokens > b.tokens; });

  for (auto it = models.constBegin(); it != models.constEnd(); ++it) {
    UsageModelRow row;
    row.provider = it->provider;
    row.model = it->model;
    row.sessions = int(it->sessions.size());
    row.tokens = it->tokens;
    row.costUsd = it->cost;
    row.share = totals.tokens ? double(it->tokens) / double(totals.tokens) : 0;
    summary.models.append(row);
  }
  std::sort(summary.models.begin(), summary.models.end(),
            [](const UsageModelRow &a, const UsageModelRow &b) { return a.tokens > b.tokens; });

  int sessionTotal = 0;
  for (const UsageProviderRow &row : summary.providers) {
    sessionTotal += row.sessions;
    summary.totals.tokens = totals.tokens;
  }
  summary.totals = totals;
  summary.totals.sessions = sessionTotal;

  for (const SourceInfo &source : sources) {
    summary.sources.append({source.id, source.label, source.status != QStringLiteral("missing"),
                            source.sessions, source.message});
  }
  return summary;
}

} // namespace lazycoder
