#include "platform/usageservice.h"

#include "core/conversationstore.h"
#include "core/tokens.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QUuid>

namespace lazycoder {

namespace {

constexpr qint64 kHourMs = 60LL * 60 * 1000;
constexpr qint64 kDayMs = 24 * kHourMs;

qint64 tokenCount(const QJsonValue &value)
{
  const double n = value.toDouble(0.0);
  // NOTE: qRound() returns a 32-bit int — OpenCode cache-read counts run
  // into the billions and wrapped negative, zeroing its provider totals.
  // Clamp in the double domain first: llround(1e30) is UB (out of range).
  return n > 0 ? qint64(std::llround(qMin(n, 9e15))) : 0;
}

qint64 saturatingAdd(qint64 a, qint64 b)
{
  if (b > 0 && a > std::numeric_limits<qint64>::max() - b) return std::numeric_limits<qint64>::max();
  if (b < 0 && a < std::numeric_limits<qint64>::min() - b) return std::numeric_limits<qint64>::min();
  return a + b;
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
  record->totalTokens = saturatingAdd(saturatingAdd(uncached, cached), saturatingAdd(cacheWrite, output));
  record->costUsd = costUsd;
  return record->totalTokens != 0 || costUsd != 0.0;
}

QString homePath()
{
  return QDir::homePath();
}

// Reads OpenCode's local SQLite store directly so usage lands in the right
// day/hour bucket (the CLI stats command only exposes window totals). Forked
// sessions copy their parent's messages, so rows older than the fork's own
// creation are skipped; that matches the CLI's deduplicated totals exactly.
bool ocReadDatabase(const QString &path, qint64 from, qint64 to, QVector<UsageRecord> *records,
                    int *sessionsOut)
{
  if (!QSqlDatabase::drivers().contains(QStringLiteral("QSQLITE"))) return false;
  const QString connection =
      QStringLiteral("opencode-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
  bool ok = false;
  {
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
    db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=3000"));
    db.setDatabaseName(path);
    if (db.open()) {
      QSet<QString> tables;
      {
        QSqlQuery names(db);
        if (names.exec(QStringLiteral("SELECT name FROM sqlite_master WHERE type='table'"))) {
          while (names.next()) tables.insert(names.value(0).toString());
        }
      }
      if (tables.contains(QStringLiteral("session_message"))
          && tables.contains(QStringLiteral("session_v2"))) {
        QSqlQuery q(db);
        q.setForwardOnly(true);
        if (q.prepare(QStringLiteral(
                "SELECT m.session_id, m.time_created, "
                "json_extract(m.data, '$.model.id'), "
                "json_extract(m.data, '$.model.providerID'), "
                "json_extract(m.data, '$.tokens.input'), "
                "json_extract(m.data, '$.tokens.output'), "
                "json_extract(m.data, '$.tokens.reasoning'), "
                "json_extract(m.data, '$.tokens.cache.read'), "
                "json_extract(m.data, '$.tokens.cache.write'), "
                "json_extract(m.data, '$.cost') "
                "FROM session_message m JOIN session_v2 s ON s.id = m.session_id "
                "WHERE m.type = 'assistant' AND m.time_created >= ? AND m.time_created <= ? "
                "AND json_extract(m.data, '$.tokens') IS NOT NULL "
                "AND (s.fork_session_id IS NULL OR m.time_created >= s.time_created)"))) {
          q.addBindValue(from);
          q.addBindValue(to);
          if (q.exec()) {
            QSet<QString> sessions;
            while (q.next()) {
              const QString sessionId = q.value(0).toString();
              const qint64 at = q.value(1).toLongLong();
              if (at < from || at > to) continue;
              const QString modelId = q.value(2).toString();
              const QString providerId = q.value(3).toString();
              const QString model = !providerId.isEmpty() && providerId != QStringLiteral("opencode")
                  ? providerId + QLatin1Char('/') + modelId
                  : modelId;
              UsageRecord record;
              if (makeRecord(&record, QStringLiteral("opencode"), model, sessionId, at,
                             qMax<qint64>(0, q.value(4).toLongLong()),
                             qMax<qint64>(0, q.value(7).toLongLong()),
                             qMax<qint64>(0, q.value(8).toLongLong()),
                             qMax<qint64>(0, q.value(5).toLongLong()),
                             qMax<qint64>(0, q.value(6).toLongLong()),
                             qMax(0.0, q.value(9).toDouble()))) {
                records->append(record);
                if (!sessionId.isEmpty()) sessions.insert(sessionId);
              }
            }
            *sessionsOut = int(sessions.size());
            ok = true;
          }
        }
      }
      db.close();
    }
  }
  QSqlDatabase::removeDatabase(connection);
  return ok;
}

} // namespace

UsageService::UsageService(ConversationStore *store) : store_(store) {}

void UsageService::applyCost(UsageRecord *record, bool reportedKnown, double reportedCost) const
{
  record->costUsd = 0;
  record->costKnown = false;
  if (reportedKnown) {
    record->costUsd = qMax(0.0, reportedCost);
    record->costKnown = true;
    return;
  }
  QJsonObject usage{{QStringLiteral("inputTokens"), double(record->uncachedInputTokens)},
                    {QStringLiteral("outputTokens"), double(record->outputTokens)},
                    {QStringLiteral("cacheReadTokens"), double(record->cachedInputTokens)},
                    {QStringLiteral("cacheWriteTokens"), double(record->cacheCreationTokens)},
                    {QStringLiteral("totalTokens"), double(record->totalTokens)}};
  const CostBreakdown cost = computeUsageCost(usage, pricing_, record->model);
  if (cost.known) {
    record->costUsd = cost.total;
    record->costKnown = true;
  }
}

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
        const bool reportedKnown = usage.contains(QStringLiteral("costUsd"));
        const double reportedCost = usage.value(QStringLiteral("costUsd")).toDouble();
        if (makeRecord(&record, QStringLiteral("lazycoder"), model, session.id, at,
                       qMax<qint64>(0, tokenCount(usage.value(QStringLiteral("inputTokens"))) - cached),
                       cached,
                       tokenCount(usage.value(QStringLiteral("cacheWriteTokens"))),
                       tokenCount(usage.value(QStringLiteral("outputTokens"))),
                       tokenCount(usage.value(QStringLiteral("reasoningTokens"))),
                       reportedKnown ? reportedCost : 0.0)) {
          applyCost(&record, reportedKnown, reportedCost);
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
  sources.append({QStringLiteral("lazycoder"), QStringLiteral("LazyCode"), QStringLiteral("ok"),
                  own.sessions, QString()});
  sources.append(collectClaude(from, records));
  sources.append(collectOpenCode(windowDays, from, to, records));
  sources.append(collectAntigravity(from, to, records));
  sources.append(collectCodex(from, to, records));

  QHash<QString, int> providerSessions;
  for (const SourceInfo &source : sources) providerSessions.insert(source.id, source.sessions);

  return aggregate(windowDays, from, to, records, sources, providerSessions);
}

UsageProviderResult UsageService::collectProvider(const QString &kind, int days, qint64 from,
                                                   qint64 to) const
{
  UsageProviderResult out;
  out.kind = kind;
  SourceInfo info;
  if (kind == QStringLiteral("claude")) {
    info = collectClaude(from, out.records);
  } else if (kind == QStringLiteral("opencode")) {
    info = collectOpenCode(days, from, to, out.records);
  } else if (kind == QStringLiteral("antigravity")) {
    info = collectAntigravity(from, to, out.records);
  } else if (kind == QStringLiteral("codex")) {
    info = collectCodex(from, to, out.records);
  } else {
    info = {kind, kind, QStringLiteral("missing"), 0, QString(), false};
  }
  out.source = {info.id, info.label, info.status != QStringLiteral("missing"), info.sessions,
                info.message, info.pending};
  return out;
}

UsageSummary UsageService::summarizeUsage(int days, qint64 from, qint64 to,
                                          const QVector<UsageRecord> &records,
                                          const QVector<UsageSource> &sources) const
{
  QVector<SourceInfo> internal;
  internal.reserve(sources.size());
  QHash<QString, int> providerSessions;
  for (const UsageSource &source : sources) {
    SourceInfo info;
    info.id = source.kind;
    info.label = source.label;
    info.status = source.available ? QStringLiteral("ok") : QStringLiteral("missing");
    info.sessions = source.sessions;
    info.message = source.note;
    info.pending = source.pending;
    internal.append(info);
    providerSessions.insert(source.kind, source.sessions);
  }
  return aggregate(days, from, to, records, internal, providerSessions);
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
        applyCost(&record, false, 0.0);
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
  const QString dataHome = qEnvironmentVariable("XDG_DATA_HOME").trimmed();
  const QString dataDir = (dataHome.isEmpty() ? homePath() + QStringLiteral("/.local/share") : dataHome)
      + QStringLiteral("/opencode");
  const bool hasData = QFileInfo(dataDir).isDir();

  const QString dbPath = dataDir + QStringLiteral("/opencode.db");
  if (QFileInfo(dbPath).isFile()) {
    QVector<UsageRecord> dbRecords;
    int dbSessions = 0;
    if (ocReadDatabase(dbPath, from, to, &dbRecords, &dbSessions)) {
      for (UsageRecord &record : dbRecords) {
        const double reported = record.costUsd;
        applyCost(&record, reported > 0.0, reported);
      }
      records += dbRecords;
      return {QStringLiteral("opencode"), QStringLiteral("OpenCode"), QStringLiteral("ok"),
              dbSessions, QString()};
    }
  }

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
  const auto appendRecord = [this, &records, rangeTo](const QString &model, const QJsonObject &entry) {
    const QJsonObject tokens = entry.value(QStringLiteral("tokens")).toObject();
    const QJsonObject cache = tokens.value(QStringLiteral("cache")).toObject();
    UsageRecord record;
    const double reported = entry.value(QStringLiteral("cost")).toDouble();
    if (makeRecord(&record, QStringLiteral("opencode"), model, QStringLiteral("opencode:stats"), rangeTo,
                   tokenCount(tokens.value(QStringLiteral("input"))),
                   tokenCount(cache.value(QStringLiteral("read"))),
                   tokenCount(cache.value(QStringLiteral("write"))),
                   tokenCount(tokens.value(QStringLiteral("output"))),
                   tokenCount(tokens.value(QStringLiteral("reasoning"))),
                   reported)) {
      applyCost(&record, reported > 0.0, reported);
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

namespace {

// Antigravity usage decoding: per-conversation SQLite DBs carry protobuf
// blobs (gen_metadata.data, steps.metadata) whose usage sub-messages hold
// the token counters. Field numbers/wanted-sets and the model-id table
// mirror T3's antigravityUsageReader.ts (itself cross-checked against
// ccusage's Antigravity parser); only the fields we need are materialized
// so multi-MB blobs stay cheap to scan.
struct PbVal {
  bool isBytes = false;
  qint64 num = 0;
  QByteArray bytes;
};
using PbFields = QHash<int, QVector<PbVal>>;

bool parsePbVarint(const char *&p, const char *end, quint64 *out)
{
  quint64 value = 0;
  for (int shift = 0; shift < 64; shift += 7) {
    if (p >= end) return false;
    const unsigned char byte = static_cast<unsigned char>(*p++);
    if (shift == 63 && byte > 1) return false;
    value |= quint64(byte & 127) << shift;
    if (byte < 128) {
      *out = value;
      return true;
    }
  }
  return false;
}

bool parsePbFields(const QByteArray &bytes, const QSet<int> *wanted, PbFields *out)
{
  out->clear();
  const char *p = bytes.constData();
  const char *end = p + bytes.size();
  const auto keep = [wanted](qint64 number) {
    return !wanted || wanted->contains(int(number));
  };
  while (p < end) {
    quint64 tag = 0;
    if (!parsePbVarint(p, end, &tag)) return false;
    const quint64 number = tag / 8;
    const int wire = int(tag % 8);
    if (number == 0 || number > (1u << 29)) return false;
    if (wire == 0) {
      quint64 v = 0;
      if (!parsePbVarint(p, end, &v)) return false;
      if (keep(qint64(number))) {
        PbVal val;
        val.num = v > quint64(qint64(9000000000000000000LL)) ? qint64(9000000000000000000LL)
                                                             : qint64(v);
        (*out)[int(number)].append(val);
      }
    } else if (wire == 1 || wire == 5 || wire == 2) {
      quint64 len = wire == 1 ? 8 : wire == 5 ? 4 : 0;
      if (wire == 2 && !parsePbVarint(p, end, &len)) return false;
      if (len > quint64(end - p)) return false;
      if (wire == 2 && keep(qint64(number))) {
        PbVal val;
        val.isBytes = true;
        val.bytes = QByteArray(p, int(len));
        (*out)[int(number)].append(val);
      }
      p += len;
    } else {
      return false;
    }
  }
  return p == end;
}

qint64 pbNumber(const PbFields &fields, int key)
{
  const auto it = fields.constFind(key);
  if (it == fields.constEnd() || it->isEmpty() || it->first().isBytes) return 0;
  return it->first().num;
}

QByteArray pbBytes(const PbFields &fields, int key)
{
  const auto it = fields.constFind(key);
  if (it == fields.constEnd() || it->isEmpty() || !it->first().isBytes) return {};
  return it->first().bytes;
}

PbFields pbNested(const PbFields &fields, int key, const QSet<int> *wanted)
{
  PbFields out;
  const QByteArray bytes = pbBytes(fields, key);
  if (!bytes.isEmpty()) parsePbFields(bytes, wanted, &out);
  return out;
}

QString pbText(const PbFields &fields, int key)
{
  return QString::fromUtf8(pbBytes(fields, key)).trimmed();
}

// -1 when the timestamp message carries no seconds (T3's null).
qint64 pbTimestamp(const PbFields &fields)
{
  const qint64 seconds = pbNumber(fields, 1);
  // protobuf fields are clamped at parse time but 9e18 s × 1000 overflows.
  if (seconds <= 0 || seconds > 9000000000000000LL) return -1;
  return seconds * 1000 + pbNumber(fields, 2) / 1000000;
}

QString agModelName(QString name)
{
  name = name.toLower().trimmed();
  static const QRegularExpression paren(QStringLiteral("\\s*\\(([^)]*)\\)\\s*$"));
  const auto match = paren.match(name);
  if (match.hasMatch())
    name = name.left(match.capturedStart()) + QLatin1Char('-') + match.captured(1);
  name.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral("-"));
  if (name.startsWith(QStringLiteral("claude-"))) {
    static const QRegularExpression claude(
        QStringLiteral("^claude-(\\d+(?:\\.\\d+)?)-(sonnet|opus|haiku)"));
    const auto cm = claude.match(name);
    if (cm.hasMatch())
      name = QStringLiteral("claude-%1-%2").arg(cm.captured(2), cm.captured(1));
    name.replace(QLatin1Char('.'), QLatin1Char('-'));
  }
  return name;
}

bool agIsConcreteModel(const QString &model)
{
  static const QRegularExpression shape(
      QStringLiteral("^(?:gemini-\\d|claude-(?:sonnet|opus|haiku)-\\d|gpt-)"));
  static const QRegularExpression rejected(
      QStringLiteral("^gemini-3-flash-(?:agent(?:-[ab])?|[ab])$"));
  return shape.match(model).hasMatch() && !rejected.match(model).hasMatch();
}

// Offline fallback id -> model table (learned names win when present).
const QHash<qint64, QString> &agModelIdTable()
{
  static const QHash<qint64, QString> table{
      {246, QStringLiteral("gemini-2.5-pro")}, {312, QStringLiteral("gemini-2.5-flash")},
      {313, QStringLiteral("gemini-2.5-flash-thinking")}, {329, QStringLiteral("gemini-2.5-flash-thinking")},
      {330, QStringLiteral("gemini-2.5-flash-lite")}, {281, QStringLiteral("claude-sonnet-4")},
      {282, QStringLiteral("claude-sonnet-4")}, {290, QStringLiteral("claude-opus-4")},
      {291, QStringLiteral("claude-opus-4")}, {333, QStringLiteral("claude-sonnet-4-5")},
      {334, QStringLiteral("claude-sonnet-4-5")}, {340, QStringLiteral("claude-haiku-4-5")},
      {342, QStringLiteral("gpt-oss-120b-medium")}, {1026, QStringLiteral("claude-opus-4-6")},
      {1035, QStringLiteral("claude-sonnet-4-6")}, {1016, QStringLiteral("gemini-3.1-pro")},
      {1036, QStringLiteral("gemini-3.1-pro")}, {1037, QStringLiteral("gemini-3.1-pro")},
      {1018, QStringLiteral("gemini-3-flash-preview")}, {1084, QStringLiteral("gemini-3-flash-preview")},
      {1047, QStringLiteral("gemini-3-flash-preview")}, {1020, QStringLiteral("gemini-3.5-flash-medium")},
      {1021, QStringLiteral("gemini-3.1-flash-image")}, {1050, QStringLiteral("gemini-3.1-flash-lite")},
      {1071, QStringLiteral("gemini-3.6-flash-high")}, {1072, QStringLiteral("gemini-3.6-flash-medium")},
      {1073, QStringLiteral("gemini-3.6-flash-low")}, {1132, QStringLiteral("gemini-3.5-flash-high")},
      {1133, QStringLiteral("gemini-3.5-flash-high")}, {1187, QStringLiteral("gemini-3.5-flash-extra-low")},
      {1196, QStringLiteral("gemini-3.6-flash")}, {1266, QStringLiteral("gemini-3.6-flash")},
      {1298, QStringLiteral("gemini-3.7-flash-high")}, {1299, QStringLiteral("gemini-3.7-flash-medium")},
      {1300, QStringLiteral("gemini-3.7-flash-low")}, {1301, QStringLiteral("gemini-3.7-flash-tiered")},
      {1318, QStringLiteral("gemini-3.8-flash-high")}, {1319, QStringLiteral("gemini-3.8-flash-medium")},
      {1320, QStringLiteral("gemini-3.8-flash-low")}, {1322, QStringLiteral("gemini-3.8-flash-tiered")},
      {1402, QStringLiteral("claude-opus-5-5")}, {1417, QStringLiteral("gemini-4-argon")},
      {1418, QStringLiteral("gemini-4-argon")}, {1419, QStringLiteral("gemini-4-argon")},
      {1427, QStringLiteral("gemini-4-carbon")}, {1437, QStringLiteral("gemini-4-carbon")},
      {1525, QStringLiteral("gemini-4-hydrogen")}, {1526, QStringLiteral("gemini-4-hydrogen")},
      {1527, QStringLiteral("gemini-4-hydrogen")}, {1532, QStringLiteral("gemini-4-neon")},
      {1533, QStringLiteral("gemini-4-neon")}, {1537, QStringLiteral("gemini-pro-orchestrator-neon")},
      {1667, QStringLiteral("gemini-pro-orchestrator")},
      {1669, QStringLiteral("gemini-4-hydrogen-orchestrator")},
      {1681, QStringLiteral("gemini-pro-orchestrator-argon")},
  };
  return table;
}

struct AgMeta {
  QString model;
  qint64 modelId = 0;
  qint64 timestampMs = -1;
  QVector<PbFields> usages;
};

bool agMetadata(const QByteArray &bytes, bool step, AgMeta *out)
{
  static const QSet<int> rootFields{1};
  static const QSet<int> genFields{3, 4, 9, 17, 19, 21};
  static const QSet<int> stepFields{1, 8, 9, 24, 28};
  static const QSet<int> stepModelFields{1, 8, 12};
  static const QSet<int> usageFields{1, 2, 3, 4, 5, 7, 9, 10, 11, 12};
  static const QSet<int> retryFields{2};
  static const QSet<int> timeWrapperFields{4};
  static const QSet<int> timestampFields{1, 2};

  PbFields root;
  if (!parsePbFields(bytes, step ? &stepFields : &rootFields, &root)) return false;
  PbFields data;
  PbFields model;
  if (step) {
    data = root;
    model = pbNested(data, 24, &stepModelFields);
  } else {
    if (pbBytes(root, 1).isEmpty()) return false;
    data = pbNested(root, 1, &genFields);
    model = data;
  }
  QVector<PbFields> usages;
  PbFields primary;
  bool havePrimary = false;
  const QByteArray usageBytes = pbBytes(data, step ? 9 : 4);
  if (!usageBytes.isEmpty() && parsePbFields(usageBytes, &usageFields, &primary)) {
    usages.append(primary);
    havePrimary = true;
  }
  const auto retries = data.value(step ? 28 : 17);
  for (const PbVal &retry : retries) {
    if (!retry.isBytes) continue;
    PbFields retryFieldsParsed;
    if (!parsePbFields(retry.bytes, &retryFields, &retryFieldsParsed)) continue;
    const QByteArray retryUsage = pbBytes(retryFieldsParsed, 2);
    if (retryUsage.isEmpty()) continue;
    PbFields parsed;
    if (parsePbFields(retryUsage, &usageFields, &parsed)) usages.append(parsed);
  }
  const QString firstName = agModelName(pbText(model, step ? 12 : 19));
  const QString secondName = agModelName(pbText(model, step ? 8 : 21));
  QString resolvedModel;
  for (const QString &candidate : {firstName, secondName}) {
    if (agIsConcreteModel(candidate)) {
      resolvedModel = candidate;
      break;
    }
  }
  if (resolvedModel.isEmpty()) {
    for (const QString &candidate : {firstName, secondName}) {
      if (!candidate.isEmpty() && !candidate.startsWith(QStringLiteral("model_"))
          && !candidate.startsWith(QStringLiteral("model-"))) {
        resolvedModel = candidate;
        break;
      }
    }
  }
  qint64 modelId = pbNumber(model, step ? 1 : 3);
  if (modelId == 0 && havePrimary) modelId = pbNumber(primary, 1);
  qint64 timestampMs = -1;
  if (step) {
    timestampMs = pbTimestamp(pbNested(data, 8, &timestampFields));
    if (timestampMs < 0) timestampMs = pbTimestamp(pbNested(data, 1, &timestampFields));
  } else {
    timestampMs = pbTimestamp(pbNested(pbNested(data, 9, &timeWrapperFields), 4, &timestampFields));
  }
  *out = AgMeta{resolvedModel, modelId, timestampMs, usages};
  return true;
}

struct AgCandidate {
  UsageRecord record;
  qint64 modelId = 0;
  int modelQuality = 0; // 4 concrete, 3 learned, 2 table fallback, 1 named, 0 none
  qint64 timestampQuality = 0;
  QStringList keys;
};

void agRememberModel(QHash<qint64, QString> *learned, QSet<qint64> *conflicted, qint64 id,
                     const QString &model)
{
  if (id <= 0 || !agIsConcreteModel(model)) return;
  if (conflicted->contains(id)) return;
  const auto it = learned->constFind(id);
  if (it == learned->constEnd())
    learned->insert(id, model);
  else if (it.value() != model) {
    learned->remove(id);
    conflicted->insert(id);
  }
}

QVector<AgCandidate> agCandidates(QString sessionId, const QMap<qint64, AgMeta> &generations,
                                  const QVector<QPair<qint64, AgMeta>> &steps, qint64 trajectoryTs,
                                  qint64 fallbackTs)
{
  QVector<AgCandidate> records;
  const auto build = [&](const AgMeta &entry, const PbFields &usage, const AgMeta *generation,
                         const QString &source, int sourceIndex, int usageIndex) {
    const qint64 modelId = pbNumber(usage, 1) != 0 ? pbNumber(usage, 1) : entry.modelId;
    const auto matches = [&](const AgMeta &meta) { return modelId == 0 || meta.modelId == modelId; };
    QString model;
    if (matches(entry) && !entry.model.isEmpty())
      model = entry.model;
    else if (generation && matches(*generation))
      model = generation->model;
    const qint64 output = qMax(pbNumber(usage, 3), pbNumber(usage, 9) + pbNumber(usage, 10));
    UsageRecord record;
    record.provider = QStringLiteral("antigravity");
    record.sessionId = sessionId;
    record.model = model;
    record.timestampMs = entry.timestampMs >= 0 ? entry.timestampMs
                        : trajectoryTs >= 0   ? trajectoryTs
                                              : fallbackTs;
    record.uncachedInputTokens = pbNumber(usage, 2);
    record.cachedInputTokens = pbNumber(usage, 5);
    record.cacheCreationTokens = pbNumber(usage, 4);
    record.outputTokens = output;
    record.reasoningTokens = qMin(output, pbNumber(usage, 9));
    record.totalTokens = record.uncachedInputTokens + record.cachedInputTokens
        + record.cacheCreationTokens + record.outputTokens;
    if (record.totalTokens == 0) return;
    QStringList keys;
    for (int field : {11, 12, 7}) {
      const QString id = pbText(usage, field);
      if (!id.isEmpty()) keys.append(QStringLiteral("antigravity:%1:%2").arg(field).arg(id));
    }
    AgCandidate candidate;
    candidate.record = record;
    candidate.modelId = modelId;
    candidate.modelQuality = agIsConcreteModel(model) ? 4 : !model.isEmpty() ? 1 : 0;
    candidate.timestampQuality = entry.timestampMs >= 0 ? 2 : trajectoryTs >= 0 ? 1 : 0;
    candidate.keys = keys;
    if (keys.isEmpty())
      candidate.keys.append(QStringLiteral("antigravity:%1:%2:%3:%4")
                                .arg(sessionId, source)
                                .arg(sourceIndex)
                                .arg(usageIndex));
    records.append(candidate);
  };
  int index = 0;
  for (const auto &[idx, entry] : steps) {
    const AgMeta *generation = nullptr;
    const auto git = generations.constFind(idx);
    if (git != generations.constEnd()) generation = &git.value();
    for (int u = 0; u < entry.usages.size(); ++u)
      build(entry, entry.usages[u], generation, QStringLiteral("step"), index, u);
    ++index;
  }
  index = 0;
  for (auto it = generations.constBegin(); it != generations.constEnd(); ++it) {
    for (int u = 0; u < it.value().usages.size(); ++u)
      build(it.value(), it.value().usages[u], nullptr, QStringLiteral("generation"), index, u);
    ++index;
  }
  return records;
}

// Returns false only when the DB could not be opened/read at all.
bool agReadDatabase(const QString &path, const QString &sessionId, qint64 fallbackTs,
                    QVector<AgCandidate> *candidates, QHash<qint64, QString> *learned,
                    QSet<qint64> *conflicted)
{
  const QString connection =
      QStringLiteral("antigravity-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
  QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
  db.setDatabaseName(path);
  if (!db.open()) {
    QSqlDatabase::removeDatabase(connection);
    return false;
  }
  const auto readMetaRows = [&](const QString &query, bool step,
                                QVector<QPair<qint64, AgMeta>> *rows) {
    QSqlQuery q(db);
    if (!q.exec(query)) return;
    while (q.next()) {
      const QByteArray blob = q.value(2).toByteArray();
      if (blob.isEmpty()) continue;
      AgMeta meta;
      if (agMetadata(blob, step, &meta)) rows->append({q.value(0).toLongLong(), meta});
    }
  };
  QVector<QPair<qint64, AgMeta>> steps;
  QMap<qint64, AgMeta> generations;
  qint64 trajectoryTs = -1;
  {
    QSqlQuery tables(db);
    QSet<QString> names;
    if (tables.exec(QStringLiteral("SELECT name FROM sqlite_master WHERE type='table'")))
      while (tables.next()) names.insert(tables.value(0).toString());
    if (!names.contains(QStringLiteral("gen_metadata")) && !names.contains(QStringLiteral("steps"))) {
      db.close();
      db = QSqlDatabase(); // release the handle before removing the connection
      QSqlDatabase::removeDatabase(connection);
      return true; // e.g. the summaries index DB: not a conversation store
    }
    static const QSet<int> trajectoryFields{2};
    static const QSet<int> timestampFields{1, 2};
    if (names.contains(QStringLiteral("trajectory_metadata_blob"))) {
      QSqlQuery tq(db);
      if (tq.exec(QStringLiteral("SELECT data FROM trajectory_metadata_blob"))) {
        while (tq.next() && trajectoryTs < 0) {
          PbFields parsed;
          if (parsePbFields(tq.value(0).toByteArray(), &trajectoryFields, &parsed))
            trajectoryTs = pbTimestamp(pbNested(parsed, 2, &timestampFields));
        }
      }
    }
    if (names.contains(QStringLiteral("gen_metadata"))) {
      QVector<QPair<qint64, AgMeta>> rows;
      readMetaRows(QStringLiteral("SELECT idx, idx, data FROM gen_metadata ORDER BY rowid"), false,
                   &rows);
      for (auto &row : rows) generations[row.first] = row.second;
    }
    if (names.contains(QStringLiteral("steps")))
      readMetaRows(QStringLiteral("SELECT idx, idx, metadata FROM steps WHERE metadata IS NOT NULL ORDER BY rowid"),
                   true, &steps);
  }
  db.close();
  db = QSqlDatabase(); // release the handle before removing the connection
  QSqlDatabase::removeDatabase(connection);

  for (const auto &[idx, entry] : steps) {
    Q_UNUSED(idx);
    agRememberModel(learned, conflicted, entry.modelId, entry.model);
  }
  for (auto it = generations.constBegin(); it != generations.constEnd(); ++it)
    agRememberModel(learned, conflicted, it.value().modelId, it.value().model);

  *candidates += agCandidates(sessionId, generations, steps, trajectoryTs, fallbackTs);
  return true;
}

} // namespace

UsageService::SourceInfo UsageService::collectAntigravity(qint64 from, qint64 to,
                                                          QVector<UsageRecord> &records) const
{
  // LAZYCODER_ANTIGRAVITY_ROOTS (colon-separated) overrides the roots —
  // used by tests to isolate the collector from real user data.
  QStringList roots;
  if (qEnvironmentVariableIsSet("LAZYCODER_ANTIGRAVITY_ROOTS")) {
    roots = qEnvironmentVariable("LAZYCODER_ANTIGRAVITY_ROOTS")
                .split(QLatin1Char(':'), Qt::SkipEmptyParts);
  } else {
    roots = {homePath() + QStringLiteral("/.gemini/antigravity"),
             homePath() + QStringLiteral("/.gemini/antigravity-cli"),
             homePath() + QStringLiteral("/.gemini/antigravity-ide"),
             homePath() + QStringLiteral("/.gemini/antigravity-backup"),
             homePath() + QStringLiteral("/.config/antigravity")};
  }
  QStringList discovered;
  bool installed = false;
  for (const QString &root : roots) {
    if (!QFileInfo(root).isDir()) continue;
    installed = true;
    QDirIterator it(root, QStringList{QStringLiteral("*.db")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) discovered.append(it.next());
  }
  if (!installed) {
    return {QStringLiteral("antigravity"), QStringLiteral("Antigravity"), QStringLiteral("missing"), 0,
            QStringLiteral("Antigravity is not installed.")};
  }
  std::sort(discovered.begin(), discovered.end());
  discovered.removeDuplicates();
  if (!QSqlDatabase::drivers().contains(QStringLiteral("QSQLITE"))) {
    return {QStringLiteral("antigravity"), QStringLiteral("Antigravity"), QStringLiteral("partial"), 0,
            QStringLiteral("SQLite driver unavailable to read Antigravity databases.")};
  }

  QVector<AgCandidate> all;
  QHash<qint64, QString> learned;
  QSet<qint64> conflicted;
  int errors = 0;
  for (const QString &path : discovered) {
    const QString sessionId = QFileInfo(path).completeBaseName();
    const qint64 fallback = QFileInfo(path).lastModified().toMSecsSinceEpoch();
    if (!agReadDatabase(path, sessionId, fallback, &all, &learned, &conflicted)) ++errors;
  }

  // Resolve model names (learned > table > own) and merge duplicates that
  // share an identity key (per-field max of the token counters).
  QVector<AgCandidate> merged;
  QHash<QString, int> byKey;
  const auto mergeInto = [&](int targetIndex, const AgCandidate &candidate) {
    AgCandidate &target = merged[targetIndex];
    const auto best = [](qint64 a, qint64 b) { return qMax(a, b); };
    target.record.uncachedInputTokens = best(target.record.uncachedInputTokens, candidate.record.uncachedInputTokens);
    target.record.cachedInputTokens = best(target.record.cachedInputTokens, candidate.record.cachedInputTokens);
    target.record.cacheCreationTokens = best(target.record.cacheCreationTokens, candidate.record.cacheCreationTokens);
    target.record.outputTokens = best(target.record.outputTokens, candidate.record.outputTokens);
    target.record.reasoningTokens = best(target.record.reasoningTokens, candidate.record.reasoningTokens);
    target.record.totalTokens = target.record.uncachedInputTokens + target.record.cachedInputTokens
        + target.record.cacheCreationTokens + target.record.outputTokens;
    if (candidate.modelQuality > target.modelQuality) {
      target.record.model = candidate.record.model;
      target.modelQuality = candidate.modelQuality;
    }
    if (candidate.timestampQuality > target.timestampQuality
        || (candidate.timestampQuality == target.timestampQuality
            && candidate.record.timestampMs < target.record.timestampMs)) {
      target.record.timestampMs = candidate.record.timestampMs;
      target.timestampQuality = candidate.timestampQuality;
    }
  };
  for (AgCandidate candidate : all) {
    QString resolved;
    int quality = candidate.modelQuality;
    if (quality != 4) {
      const QString learnedName = conflicted.contains(candidate.modelId)
          ? QString() : learned.value(candidate.modelId);
      const QString tableName = agModelIdTable().value(candidate.modelId);
      if (!learnedName.isEmpty()) {
        resolved = learnedName;
        quality = 3;
      } else if (!tableName.isEmpty()) {
        resolved = tableName;
        quality = 2;
      } else {
        resolved = candidate.record.model;
        if (resolved.isEmpty())
          resolved = candidate.modelId > 0
              ? QStringLiteral("antigravity-model-%1").arg(candidate.modelId)
              : QStringLiteral("antigravity-unknown");
      }
    } else {
      resolved = candidate.record.model;
    }
    candidate.record.model = resolved;
    candidate.modelQuality = quality;

    int existing = -1;
    for (const QString &key : candidate.keys) {
      const auto it = byKey.constFind(key);
      if (it != byKey.constEnd()) {
        existing = it.value();
        break;
      }
    }
    if (existing < 0) {
      existing = merged.size();
      merged.append(candidate);
    } else {
      mergeInto(existing, candidate);
    }
    for (const QString &key : candidate.keys) byKey.insert(key, existing);
  }

  QSet<QString> sessions;
  for (AgCandidate candidate : merged) {
    const qint64 at = candidate.record.timestampMs;
    if (at < from || at > to) continue;
    applyCost(&candidate.record, false, 0.0);
    records.append(candidate.record);
    sessions.insert(candidate.record.sessionId);
  }
  return {QStringLiteral("antigravity"), QStringLiteral("Antigravity"),
          errors > 0 ? QStringLiteral("partial") : QStringLiteral("ok"), int(sessions.size()),
          errors > 0 ? QStringLiteral("Some Antigravity databases could not be read (%1).").arg(errors)
                     : QString()};
}

UsageService::SourceInfo UsageService::collectCodex(qint64 from, qint64 to,
                                                      QVector<UsageRecord> &records) const
{
  QString codexHome = qEnvironmentVariable("LAZYCODER_CODEX_HOME").trimmed();
  if (codexHome.isEmpty()) codexHome = qEnvironmentVariable("CODEX_HOME").trimmed();
  if (codexHome.isEmpty()) codexHome = homePath() + QStringLiteral("/.codex");
  if (!QFileInfo(codexHome).isDir()) {
    return {QStringLiteral("codex"), QStringLiteral("Codex"), QStringLiteral("missing"), 0,
            QStringLiteral("Codex CLI not found.")};
  }
  QStringList roots;
  for (const QString &name : {QStringLiteral("sessions"), QStringLiteral("archived_sessions")}) {
    const QString path = codexHome + QLatin1Char('/') + name;
    if (QFileInfo(path).isDir()) roots.append(path);
  }
  QSet<QString> sessions;
  int filesScanned = 0;
  int errors = 0;
  for (const QString &root : roots) {
    QDirIterator it(root, QStringList{QStringLiteral("*.jsonl")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext() && filesScanned < 4000) {
      const QString path = it.next();
      const QFileInfo info(path);
      if (info.lastModified().toMSecsSinceEpoch() < from) continue;
      ++filesScanned;
      QFile file(path);
      if (!file.open(QIODevice::ReadOnly)) {
        ++errors;
        continue;
      }
      const QString fallbackId = info.completeBaseName();
      QString sessionId = fallbackId;
      QString currentModel;
      qint64 prevInput = 0, prevCached = 0, prevOutput = 0, prevReasoning = 0;
      bool hasPrev = false;
      while (!file.atEnd()) {
        QByteArray line = file.readLine(4 * 1024 * 1024);
        if (line.isEmpty()) break;
        if (!line.endsWith('\n')) {
          // Skip an oversized line in bounded chunks instead of slurping it.
          while (!file.atEnd()) {
            const QByteArray chunk = file.readLine(4 * 1024 * 1024);
            if (chunk.isEmpty() || chunk.endsWith('\n')) break;
          }
          continue;
        }
        if (!line.contains("\"token_count\"") && !line.contains("\"turn_context\"")
            && !line.contains("\"session_meta\""))
          continue;
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (!doc.isObject()) continue;
        const QJsonObject parsed = doc.object();
        const QString type = parsed.value(QStringLiteral("type")).toString();
        const QJsonObject payload = parsed.value(QStringLiteral("payload")).toObject();
        if (type == QStringLiteral("session_meta")) {
          const QString id = payload.value(QStringLiteral("id")).toString(
              payload.value(QStringLiteral("session_id")).toString());
          if (!id.isEmpty()) sessionId = id;
          const QString model = payload.value(QStringLiteral("model")).toString();
          if (!model.isEmpty()) currentModel = model;
          continue;
        }
        if (type == QStringLiteral("turn_context")) {
          const QString model = payload.value(QStringLiteral("model")).toString();
          if (!model.isEmpty()) currentModel = model;
          continue;
        }
        if (type != QStringLiteral("event_msg")
            || payload.value(QStringLiteral("type")).toString() != QStringLiteral("token_count"))
          continue;
        const QJsonObject usageInfo = payload.value(QStringLiteral("info")).toObject();
        const QJsonObject last = usageInfo.value(QStringLiteral("last_token_usage")).toObject();
        const QJsonObject total = usageInfo.value(QStringLiteral("total_token_usage")).toObject();
        const auto count = [](const QJsonObject &obj, const char *key) -> qint64 {
          const double n = obj.value(QLatin1String(key)).toDouble(0.0);
          return n > 0 ? qint64(std::llround(qMin(n, 9e15))) : 0;
        };
        qint64 input = 0, cached = 0, output = 0, reasoning = 0;
        if (!last.isEmpty()) {
          input = count(last, "input_tokens");
          cached = count(last, "cached_input_tokens");
          output = count(last, "output_tokens");
          reasoning = count(last, "reasoning_output_tokens");
        } else if (!total.isEmpty()) {
          const qint64 ti = count(total, "input_tokens");
          const qint64 tc = count(total, "cached_input_tokens");
          const qint64 to = count(total, "output_tokens");
          const qint64 tr = count(total, "reasoning_output_tokens");
          if (hasPrev) {
            input = qMax<qint64>(0, ti - prevInput);
            cached = qMax<qint64>(0, tc - prevCached);
            output = qMax<qint64>(0, to - prevOutput);
            reasoning = qMax<qint64>(0, tr - prevReasoning);
          } else {
            input = ti;
            cached = tc;
            output = to;
            reasoning = tr;
          }
          prevInput = ti;
          prevCached = tc;
          prevOutput = to;
          prevReasoning = tr;
          hasPrev = true;
        }
        if (input == 0 && output == 0) continue;
        qint64 at = 0;
        const QDateTime stamp = QDateTime::fromString(parsed.value(QStringLiteral("timestamp")).toString(),
                                                      Qt::ISODateWithMs);
        if (stamp.isValid()) at = stamp.toMSecsSinceEpoch();
        else at = info.lastModified().toMSecsSinceEpoch();
        if (at < from || at > to) continue;
        QString model = currentModel;
        if (model.isEmpty()) model = payload.value(QStringLiteral("model")).toString();
        if (model.isEmpty()) model = QStringLiteral("codex");
        UsageRecord record;
        if (makeRecord(&record, QStringLiteral("codex"), model, sessionId, at,
                       qMax<qint64>(0, input - cached), cached, 0, output, reasoning, 0.0)) {
          applyCost(&record, false, 0.0);
          records.append(record);
          sessions.insert(sessionId);
        }
      }
    }
  }
  const QString note = filesScanned == 0
      ? QStringLiteral("No Codex sessions found.")
      : (errors > 0 ? QStringLiteral("Some Codex session files could not be read (%1).").arg(errors)
                    : QString());
  return {QStringLiteral("codex"), QStringLiteral("Codex"),
          errors > 0 ? QStringLiteral("partial") : QStringLiteral("ok"), int(sessions.size()), note};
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
    bool costKnown = false;
    bool costUnknown = false;
  };
  struct ModelAccum {
    QString provider;
    QString model;
    QSet<QString> sessions;
    qint64 tokens = 0;
    double cost = 0;
    bool costKnown = false;
  };
  QHash<QString, ProviderAccum> providers;
  QHash<QString, ModelAccum> models;
  UsageTotals totals;

  for (const UsageRecord &record : records) {
    if (!summary.series.isEmpty()) {
      int index = int((record.timestampMs - start) / bucketMs);
      index = qBound(0, index, summary.series.size() - 1);
      summary.series[index].values[record.provider] += record.totalTokens;
      if (record.costKnown) summary.series[index].costs[record.provider] += record.costUsd;
    }
    ProviderAccum &provider = providers[record.provider];
    if (!record.sessionId.isEmpty()) provider.sessions.insert(record.sessionId);
    provider.tokens += record.totalTokens;
    if (record.costKnown) {
      provider.cost += record.costUsd;
      provider.costKnown = true;
      totals.costKnown = true;
    } else {
      provider.costUnknown = true;
      totals.costUnknown = true;
    }

    const QString modelKey = record.provider + QLatin1Char('\0') + record.model;
    ModelAccum &model = models[modelKey];
    model.provider = record.provider;
    model.model = record.model;
    if (!record.sessionId.isEmpty()) model.sessions.insert(record.sessionId);
    model.tokens += record.totalTokens;
    if (record.costKnown) {
      model.cost += record.costUsd;
      model.costKnown = true;
    }

    totals.input += record.uncachedInputTokens;
    totals.cacheRead += record.cachedInputTokens;
    totals.cacheWrite += record.cacheCreationTokens;
    totals.output += record.outputTokens;
    totals.reasoning += record.reasoningTokens;
    totals.tokens += record.totalTokens;
    if (record.costKnown) totals.costUsd += record.costUsd;
  }

  for (auto it = providers.constBegin(); it != providers.constEnd(); ++it) {
    UsageProviderRow row;
    row.kind = it.key();
    row.sessions = providerSessions.value(it.key(), int(it->sessions.size()));
    row.tokens = it->tokens;
    row.costUsd = it->cost;
    row.share = totals.tokens ? double(it->tokens) / double(totals.tokens) : 0;
    row.costShare = totals.costUsd > 0 ? it->cost / totals.costUsd : 0;
    row.costKnown = it->costKnown;
    row.costUnknown = it->costUnknown;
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
    row.costKnown = it->costKnown;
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
                            source.sessions, source.message, source.pending});
  }
  return summary;
}

} // namespace lazycoder
