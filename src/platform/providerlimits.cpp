#include "platform/providerlimits.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

#include <cmath>

namespace lazycoder {

namespace {

qint64 isoToMs(const QString &text)
{
  if (text.trimmed().isEmpty()) return 0;
  QDateTime dt = QDateTime::fromString(text.trimmed(), Qt::ISODateWithMs);
  if (!dt.isValid()) dt = QDateTime::fromString(text.trimmed(), Qt::ISODate);
  return dt.isValid() ? dt.toMSecsSinceEpoch() : 0;
}

double clampPercent(double value)
{
  if (!std::isfinite(value)) return 0;
  return qBound(0.0, value, 100.0);
}

QString capitalize(const QString &text)
{
  if (text.isEmpty()) return text;
  QString out = text.toLower();
  out[0] = out.at(0).toUpper();
  return out;
}

QString windowLabelForSeconds(qint64 seconds)
{
  if (seconds == 18000 || seconds == 5 * 3600) return QStringLiteral("5-hour limit");
  if (seconds == 604800 || seconds == 7 * 86400) return QStringLiteral("Weekly limit");
  if (seconds == 2592000 || seconds == 30 * 86400) return QStringLiteral("Monthly limit");
  if (seconds > 0 && seconds % 86400 == 0)
    return QStringLiteral("%1-day window").arg(seconds / 86400);
  if (seconds > 0 && seconds % 3600 == 0)
    return QStringLiteral("%1-hour window").arg(seconds / 3600);
  if (seconds > 0 && seconds % 60 == 0)
    return QStringLiteral("%1-minute window").arg(seconds / 60);
  return QStringLiteral("Rate limit");
}

QString windowLabelForMinutes(qint64 minutes)
{
  return windowLabelForSeconds(minutes * 60);
}

QJsonObject readJsonFile(const QString &path)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return {};
  if (file.size() > 2 * 1024 * 1024) return {};
  const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
  return doc.isObject() ? doc.object() : QJsonObject();
}

QByteArray httpGet(const QString &url, const QList<QPair<QByteArray, QByteArray>> &headers,
                   int timeoutMs, int *statusOut, QString *errorOut)
{
  if (statusOut) *statusOut = 0;
  if (errorOut) errorOut->clear();
  QNetworkAccessManager manager;
  QNetworkRequest request{QUrl(url)};
  request.setRawHeader("Accept", "application/json");
  request.setRawHeader("User-Agent", "LazyCoder/1.0");
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::NoLessSafeRedirectPolicy);
  for (const auto &header : headers) request.setRawHeader(header.first, header.second);
  QNetworkReply *reply = manager.get(request);
  QEventLoop loop;
  QTimer timer;
  timer.setSingleShot(true);
  QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
  QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
  timer.start(timeoutMs);
  if (!reply->isFinished()) loop.exec();
  if (!reply->isFinished()) {
    reply->abort();
    reply->deleteLater();
    if (errorOut) *errorOut = QStringLiteral("timed out");
    return {};
  }
  const QVariant code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
  if (statusOut) *statusOut = code.isValid() ? code.toInt() : 0;
  const QByteArray data = reply->readAll();
  if (statusOut && *statusOut == 0 && errorOut) *errorOut = reply->errorString();
  reply->deleteLater();
  return data;
}

ProviderLimitInfo makeBase(const QString &provider, const QString &label)
{
  ProviderLimitInfo info;
  info.provider = provider;
  info.label = label;
  info.fetchedAtMs = QDateTime::currentMSecsSinceEpoch();
  return info;
}

bool claudeEnvUsesApiKey(const QString &configDir)
{
  const QJsonObject settings = readJsonFile(configDir + QStringLiteral("/settings.json"));
  const QJsonObject env = settings.value(QStringLiteral("env")).toObject();
  if (!env.value(QStringLiteral("ANTHROPIC_API_KEY")).toString().trimmed().isEmpty()) return true;
  if (!env.value(QStringLiteral("ANTHROPIC_AUTH_TOKEN")).toString().trimmed().isEmpty()) return true;
  const QString baseUrl = env.value(QStringLiteral("ANTHROPIC_BASE_URL")).toString().trimmed();
  if (!baseUrl.isEmpty() && !baseUrl.startsWith(QStringLiteral("https://api.anthropic.com"),
                                               Qt::CaseInsensitive))
    return true;
  if (!qEnvironmentVariable("ANTHROPIC_API_KEY").trimmed().isEmpty()) return true;
  if (!qEnvironmentVariable("ANTHROPIC_AUTH_TOKEN").trimmed().isEmpty()) return true;
  return false;
}

QString claudeConfigDir()
{
  const QString dir = qEnvironmentVariable("CLAUDE_CONFIG_DIR").trimmed();
  return dir.isEmpty() ? QDir::homePath() + QStringLiteral("/.claude") : dir;
}

QString codexHomeDir()
{
  QString home = qEnvironmentVariable("LAZYCODER_CODEX_HOME").trimmed();
  if (home.isEmpty()) home = qEnvironmentVariable("CODEX_HOME").trimmed();
  if (home.isEmpty()) home = QDir::homePath() + QStringLiteral("/.codex");
  return home;
}

void appendCodexWindow(ProviderLimitInfo *info, const QJsonObject &window, const QString &prefix,
                       const QString &fallbackId)
{
  if (window.isEmpty()) return;
  const double used = window.value(QStringLiteral("used_percent")).toDouble(-1.0);
  if (used < 0 && !window.value(QStringLiteral("used_percent")).isDouble()) return;
  const qint64 seconds = qint64(window.value(QStringLiteral("limit_window_seconds")).toDouble(0));
  qint64 resetAt = 0;
  const double resetAtSec = window.value(QStringLiteral("reset_at")).toDouble(0);
  if (resetAtSec > 0) resetAt = qint64(resetAtSec * 1000.0);
  else {
    const double after = window.value(QStringLiteral("reset_after_seconds")).toDouble(0);
    if (after > 0)
      resetAt = QDateTime::currentMSecsSinceEpoch() + qint64(after * 1000.0);
  }
  QString label = windowLabelForSeconds(seconds);
  if (!prefix.isEmpty()) label = prefix + QStringLiteral(" \u00b7 ") + label;
  ProviderLimitWindow entry;
  entry.id = fallbackId + QLatin1Char(':') + QString::number(seconds);
  entry.label = label;
  entry.usedPercent = clampPercent(used);
  entry.resetAtMs = resetAt;
  entry.status = entry.usedPercent >= 100.0 ? QStringLiteral("rate-limited")
                                            : QStringLiteral("ok");
  info->windows.append(entry);
}

QVector<ProviderLimitWindow> codexSessionRateWindows(const QString &codexHome)
{
  QVector<ProviderLimitWindow> windows;
  const QString sessionsRoot = codexHome + QStringLiteral("/sessions");
  if (!QFileInfo(sessionsRoot).isDir()) return windows;
  QString newest;
  qint64 newestMs = -1;
  QDirIterator it(sessionsRoot, QStringList{QStringLiteral("*.jsonl")}, QDir::Files,
                  QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString path = it.next();
    const QFileInfo info(path);
    const qint64 modified = info.lastModified().toMSecsSinceEpoch();
    if (modified > newestMs) {
      newestMs = modified;
      newest = path;
    }
  }
  if (newest.isEmpty()) return windows;
  QFile file(newest);
  if (!file.open(QIODevice::ReadOnly)) return windows;
  const qint64 start = qMax<qint64>(0, file.size() - 512 * 1024);
  file.seek(start);
  QByteArray data = file.readAll();
  if (start > 0) {
    const int newline = data.indexOf('\n');
    if (newline >= 0) data = data.mid(newline + 1);
  }
  QJsonObject rateLimits;
  for (const QByteArray &line : data.split('\n')) {
    if (!line.contains("\"rate_limits\"")) continue;
    const QJsonDocument doc = QJsonDocument::fromJson(line);
    if (!doc.isObject()) continue;
    const QJsonObject payload = doc.object().value(QStringLiteral("payload")).toObject();
    const QJsonObject limits = payload.value(QStringLiteral("rate_limits")).toObject();
    if (!limits.isEmpty()) rateLimits = limits;
  }
  if (rateLimits.isEmpty()) return windows;
  const auto addSnapshot = [&windows](const QJsonObject &obj, const QString &id, const QString &prefix) {
    if (obj.isEmpty()) return;
    const double used = obj.value(QStringLiteral("used_percent")).toDouble(-1.0);
    if (used < 0 && !obj.value(QStringLiteral("used_percent")).isDouble()) return;
    const qint64 minutes = qint64(obj.value(QStringLiteral("window_minutes")).toDouble(0));
    const double resetSec = obj.value(QStringLiteral("resets_at")).toDouble(0);
    ProviderLimitWindow entry;
    entry.id = id + QLatin1Char(':') + QString::number(minutes);
    QString label = windowLabelForMinutes(minutes);
    if (!prefix.isEmpty()) label = prefix + QStringLiteral(" \u00b7 ") + label;
    entry.label = label;
    entry.usedPercent = clampPercent(used);
    entry.resetAtMs = resetSec > 0 ? qint64(resetSec * 1000.0) : 0;
    entry.status = entry.usedPercent >= 100.0 ? QStringLiteral("rate-limited")
                                              : QStringLiteral("ok");
    windows.append(entry);
  };
  addSnapshot(rateLimits.value(QStringLiteral("primary")).toObject(), QStringLiteral("primary"),
              QString());
  addSnapshot(rateLimits.value(QStringLiteral("secondary")).toObject(), QStringLiteral("secondary"),
              QString());
  return windows;
}

} // namespace

ProviderLimitInfo parseClaudeUsageJson(const QByteArray &json)
{
  ProviderLimitInfo info = makeBase(QStringLiteral("claude"), QStringLiteral("Claude Code"));
  info.billing = QStringLiteral("subscription");
  const QJsonDocument doc = QJsonDocument::fromJson(json);
  if (!doc.isObject()) return info;
  const QJsonObject root = doc.object();
  const auto addWindow = [&info](const QJsonObject &obj, const QString &id, const QString &label) {
    if (obj.isEmpty()) return;
    const QJsonValue utilization = obj.value(QStringLiteral("utilization"));
    if (!utilization.isDouble()) return;
    ProviderLimitWindow window;
    window.id = id;
    window.label = label;
    window.usedPercent = clampPercent(utilization.toDouble());
    window.resetAtMs = isoToMs(obj.value(QStringLiteral("resets_at")).toString());
    window.status = window.usedPercent >= 100.0 ? QStringLiteral("rate-limited")
                                                : QStringLiteral("ok");
    info.windows.append(window);
  };
  addWindow(root.value(QStringLiteral("five_hour")).toObject(), QStringLiteral("five_hour"),
            QStringLiteral("5-hour limit"));
  addWindow(root.value(QStringLiteral("seven_day")).toObject(), QStringLiteral("seven_day"),
            QStringLiteral("Weekly limit"));
  addWindow(root.value(QStringLiteral("seven_day_sonnet")).toObject(),
            QStringLiteral("seven_day_sonnet"), QStringLiteral("Weekly \u00b7 Sonnet"));
  addWindow(root.value(QStringLiteral("seven_day_opus")).toObject(),
            QStringLiteral("seven_day_opus"), QStringLiteral("Weekly \u00b7 Opus"));
  addWindow(root.value(QStringLiteral("monthly")).toObject(), QStringLiteral("monthly"),
            QStringLiteral("Monthly limit"));
  const QJsonObject extra = root.value(QStringLiteral("extra_usage")).toObject();
  if (!extra.isEmpty()) {
    const bool enabled = extra.value(QStringLiteral("is_enabled")).toBool(false);
    const QJsonValue utilization = extra.value(QStringLiteral("utilization"));
    const QJsonValue monthlyLimit = extra.value(QStringLiteral("monthly_limit"));
    const QJsonValue usedCredits = extra.value(QStringLiteral("used_credits"));
    double usedPercent = -1;
    if (utilization.isDouble()) usedPercent = utilization.toDouble();
    else if (monthlyLimit.isDouble() && monthlyLimit.toDouble() > 0 && usedCredits.isDouble())
      usedPercent = usedCredits.toDouble() / monthlyLimit.toDouble() * 100.0;
    if (enabled || usedPercent >= 0) {
      ProviderLimitWindow window;
      window.id = QStringLiteral("monthly");
      window.label = QStringLiteral("Monthly credits");
      window.usedPercent = clampPercent(qMax(0.0, usedPercent));
      window.status = window.usedPercent >= 100.0 ? QStringLiteral("rate-limited")
                                                  : QStringLiteral("ok");
      info.windows.append(window);
    }
  }
  if (info.windows.isEmpty()) info.note = QStringLiteral("No subscription windows returned.");
  return info;
}

ProviderLimitInfo parseOpenCodeUsageJson(const QByteArray &json, int httpStatus)
{
  ProviderLimitInfo info = makeBase(QStringLiteral("opencode"), QStringLiteral("OpenCode"));
  if (httpStatus == 403) {
    info.billing = QStringLiteral("api-key");
    info.note = QStringLiteral("API key \u00b7 pay-as-you-go credits");
    return info;
  }
  if (httpStatus == 401) {
    info.billing = QStringLiteral("api-key");
    info.note = QStringLiteral("API key not recognized by OpenCode");
    return info;
  }
  const QJsonDocument doc = QJsonDocument::fromJson(json);
  if (!doc.isObject()) {
    info.billing = QStringLiteral("api-key");
    info.note = httpStatus == 200 ? QStringLiteral("Invalid OpenCode usage response")
                                  : QStringLiteral("OpenCode Go usage unavailable");
    return info;
  }
  const QJsonObject usage = doc.object().value(QStringLiteral("usage")).toObject();
  if (usage.isEmpty()) {
    info.billing = QStringLiteral("api-key");
    info.note = QStringLiteral("API key \u00b7 pay-as-you-go credits");
    return info;
  }
  info.billing = QStringLiteral("subscription");
  info.plan = QStringLiteral("Go");
  const struct {
    const char *key;
    const char *label;
  } meters[] = {{"rolling", "5-hour limit"}, {"weekly", "Weekly limit"}, {"monthly", "Monthly limit"}};
  for (const auto &meter : meters) {
    const QJsonObject obj = usage.value(QLatin1String(meter.key)).toObject();
    if (obj.isEmpty()) continue;
    ProviderLimitWindow window;
    window.id = QLatin1String(meter.key);
    window.label = QString::fromLatin1(meter.label);
    window.usedPercent = clampPercent(obj.value(QStringLiteral("percent")).toDouble(0));
    window.resetAtMs = isoToMs(obj.value(QStringLiteral("resetsAt")).toString());
    window.status = obj.value(QStringLiteral("status")).toString(QStringLiteral("ok"));
    if (window.status.isEmpty()) window.status = QStringLiteral("ok");
    info.windows.append(window);
  }
  return info;
}

ProviderLimitInfo parseAntigravityUsageJson(const QByteArray &json)
{
  ProviderLimitInfo info = makeBase(QStringLiteral("antigravity"), QStringLiteral("Antigravity"));
  const QJsonDocument doc = QJsonDocument::fromJson(json);
  if (!doc.isObject()) {
    info.billing = QStringLiteral("unavailable");
    info.note = QStringLiteral("Antigravity quota response was invalid.");
    return info;
  }
  const QJsonObject root = doc.object();
  const QJsonObject command = root.value(QStringLiteral("command")).toObject();
  const QJsonObject data = command.value(QStringLiteral("data")).toObject();
  const QJsonArray groups = data.value(QStringLiteral("groups")).toArray();
  const bool multiGroup = groups.size() > 1;
  for (const QJsonValue &groupValue : groups) {
    const QJsonObject group = groupValue.toObject();
    const QString groupName = group.value(QStringLiteral("name")).toString();
    const QJsonArray buckets = group.value(QStringLiteral("buckets")).toArray();
    for (const QJsonValue &bucketValue : buckets) {
      const QJsonObject bucket = bucketValue.toObject();
      const QJsonValue remainingValue = bucket.value(QStringLiteral("remaining_fraction"));
      if (!remainingValue.isDouble()) continue;
      const double remaining = qBound(0.0, remainingValue.toDouble(), 1.0);
      const QString window = bucket.value(QStringLiteral("window")).toString().toLower();
      QString label;
      if (window == QStringLiteral("5h") || window == QStringLiteral("5-hour")
          || window.contains(QStringLiteral("5 hour")))
        label = QStringLiteral("5-hour limit");
      else if (window == QStringLiteral("weekly") || window.contains(QStringLiteral("week")))
        label = QStringLiteral("Weekly limit");
      else if (window == QStringLiteral("monthly") || window.contains(QStringLiteral("month")))
        label = QStringLiteral("Monthly limit");
      else
        label = bucket.value(QStringLiteral("name")).toString(window);
      if (multiGroup && !groupName.isEmpty())
        label = groupName + QStringLiteral(" \u00b7 ") + label;
      ProviderLimitWindow entry;
      entry.id = bucket.value(QStringLiteral("id")).toString(window + QLatin1Char(':') + label);
      entry.label = label;
      entry.usedPercent = clampPercent((1.0 - remaining) * 100.0);
      entry.resetAtMs = isoToMs(bucket.value(QStringLiteral("reset_time")).toString());
      entry.status = remaining <= 0.0 ? QStringLiteral("rate-limited") : QStringLiteral("ok");
      info.windows.append(entry);
    }
  }
  if (info.windows.isEmpty()) {
    // Text fallback: "<Group>\t<Limit Name>\t<remaining>%\t<reset ISO>".
    const QString response = root.value(QStringLiteral("response")).toString();
    const QStringList lines = response.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QSet<QString> seen;
    for (const QString &line : lines) {
      const QStringList cols = line.split(QLatin1Char('\t'));
      if (cols.size() < 3) continue;
      QString percentText = cols.at(2).trimmed();
      percentText.remove(QLatin1Char('%'));
      bool ok = false;
      double remainingPercent = percentText.toDouble(&ok);
      if (!ok) continue;
      const double remaining = qBound(0.0, remainingPercent / 100.0, 1.0);
      const QString name = cols.at(1).toLower();
      QString label;
      if (name.contains(QStringLiteral("five hour")) || name.contains(QStringLiteral("5 hour")))
        label = QStringLiteral("5-hour limit");
      else if (name.contains(QStringLiteral("week")))
        label = QStringLiteral("Weekly limit");
      else if (name.contains(QStringLiteral("month")))
        label = QStringLiteral("Monthly limit");
      else
        label = cols.at(1).trimmed();
      if (seen.contains(label)) continue;
      seen.insert(label);
      ProviderLimitWindow entry;
      entry.id = label.toLower().replace(QLatin1Char(' '), QLatin1Char('-'));
      entry.label = label;
      entry.usedPercent = clampPercent((1.0 - remaining) * 100.0);
      entry.resetAtMs = cols.size() > 3 ? isoToMs(cols.at(3)) : 0;
      entry.status = remaining <= 0.0 ? QStringLiteral("rate-limited") : QStringLiteral("ok");
      info.windows.append(entry);
    }
  }
  if (!groups.isEmpty()) {
    const QString groupName = groups.first().toObject().value(QStringLiteral("name")).toString();
    info.plan = groups.size() == 1 ? groupName : QStringLiteral("Antigravity");
  }
  if (info.windows.isEmpty()) {
    info.billing = QStringLiteral("unavailable");
    info.note = QStringLiteral("Antigravity returned no quota windows.");
  } else {
    info.billing = QStringLiteral("subscription");
  }
  return info;
}

ProviderLimitInfo parseCodexUsageJson(const QByteArray &json)
{
  ProviderLimitInfo info = makeBase(QStringLiteral("codex"), QStringLiteral("Codex"));
  const QJsonDocument doc = QJsonDocument::fromJson(json);
  if (!doc.isObject()) {
    info.billing = QStringLiteral("subscription");
    info.note = QStringLiteral("Codex usage response was invalid.");
    return info;
  }
  const QJsonObject root = doc.object();
  info.billing = QStringLiteral("subscription");
  const QString plan = root.value(QStringLiteral("plan_type")).toString();
  if (!plan.isEmpty()) info.plan = capitalize(plan);
  const QJsonObject rateLimit = root.value(QStringLiteral("rate_limit")).toObject();
  const bool limitReached = rateLimit.value(QStringLiteral("limit_reached")).toBool(false);
  const bool allowed = rateLimit.value(QStringLiteral("allowed")).toBool(true);
  appendCodexWindow(&info, rateLimit.value(QStringLiteral("primary_window")).toObject(),
                    QString(), QStringLiteral("primary"));
  appendCodexWindow(&info, rateLimit.value(QStringLiteral("secondary_window")).toObject(),
                    QString(), QStringLiteral("secondary"));
  const QJsonArray additional = root.value(QStringLiteral("additional_rate_limits")).toArray();
  for (const QJsonValue &value : additional) {
    const QJsonObject entry = value.toObject();
    const QString title = entry.value(QStringLiteral("title")).toString();
    const QString id = entry.value(QStringLiteral("id")).toString(title);
    appendCodexWindow(&info, entry.value(QStringLiteral("primary_window")).toObject(), title,
                      id + QStringLiteral("-primary"));
    appendCodexWindow(&info, entry.value(QStringLiteral("secondary_window")).toObject(), title,
                      id + QStringLiteral("-secondary"));
  }
  if (!allowed) info.note = QStringLiteral("Account blocked by OpenAI.");
  else if (limitReached) info.note = QStringLiteral("Usage limit reached.");
  const QJsonObject credits = root.value(QStringLiteral("credits")).toObject();
  if (credits.value(QStringLiteral("unlimited")).toBool(false))
    info.note = info.note.isEmpty() ? QStringLiteral("Unlimited credits")
                                    : info.note + QStringLiteral(" \u00b7 Unlimited credits");
  if (info.windows.isEmpty())
    info.note = info.note.isEmpty() ? QStringLiteral("No rate-limit windows returned.")
                                    : info.note;
  return info;
}

ProviderLimitInfo collectClaudeLimits(const QString &claudeApiKey)
{
  ProviderLimitInfo info = makeBase(QStringLiteral("claude"), QStringLiteral("Claude Code"));
  const QString configDir = claudeConfigDir();
  const QJsonObject credentials = readJsonFile(configDir + QStringLiteral("/.credentials.json"));
  const QJsonObject oauth = credentials.value(QStringLiteral("claudeAiOauth")).toObject();
  const QString accessToken = oauth.value(QStringLiteral("accessToken")).toString();
  const QString subscription = oauth.value(QStringLiteral("subscriptionType")).toString();
  if (accessToken.isEmpty()) {
    if (!claudeApiKey.trimmed().isEmpty() || claudeEnvUsesApiKey(configDir)) {
      info.billing = QStringLiteral("api-key");
      info.note = QStringLiteral("API key / proxy \u00b7 credits estimated from token pricing");
      return info;
    }
    info.billing = QStringLiteral("unavailable");
    info.note = QStringLiteral("Claude Code subscription not detected.");
    return info;
  }
  double expiresAt = oauth.value(QStringLiteral("expiresAt")).toDouble(0);
  if (expiresAt > 0 && expiresAt < 1e11) expiresAt *= 1000.0;
  if (expiresAt > 0 && expiresAt < double(QDateTime::currentMSecsSinceEpoch())) {
    info.billing = QStringLiteral("subscription");
    info.note = QStringLiteral("Claude Code session expired \u00b7 sign in again to view limits.");
    return info;
  }
  QString url = qEnvironmentVariable("LAZYCODER_CLAUDE_USAGE_URL").trimmed();
  if (url.isEmpty()) url = QStringLiteral("https://api.anthropic.com/api/oauth/usage");
  int status = 0;
  QString error;
  const QByteArray body = httpGet(
      url,
      {{"Authorization", "Bearer " + accessToken.toUtf8()},
       {"anthropic-beta", "oauth-2025-04-20"},
       {"User-Agent", "claude-code/2.0.55"},
       {"Content-Type", "application/json"}},
      10000, &status, &error);
  if (status == 200) {
    info = parseClaudeUsageJson(body);
    if (!subscription.isEmpty()) info.plan = capitalize(subscription);
    info.fetchedAtMs = QDateTime::currentMSecsSinceEpoch();
    return info;
  }
  info.billing = QStringLiteral("subscription");
  if (!subscription.isEmpty()) info.plan = capitalize(subscription);
  if (status == 429)
    info.note = QStringLiteral("Anthropic rate-limited the usage check \u00b7 try refresh later.");
  else if (status > 0)
    info.note = QStringLiteral("Claude Code usage unavailable (HTTP %1).").arg(status);
  else
    info.note = QStringLiteral("Claude Code usage unavailable (%1).")
                    .arg(error.isEmpty() ? QStringLiteral("network error") : error);
  return info;
}

ProviderLimitInfo collectOpenCodeLimits(const QString &opencodeApiKey)
{
  ProviderLimitInfo info = makeBase(QStringLiteral("opencode"), QStringLiteral("OpenCode"));
  const QString key = opencodeApiKey.trimmed();
  if (key.isEmpty()) {
    info.billing = QStringLiteral("free");
    info.note = QStringLiteral("No OpenCode API key configured.");
    return info;
  }
  QString url = qEnvironmentVariable("LAZYCODER_OPENCODE_USAGE_URL").trimmed();
  if (url.isEmpty()) url = QStringLiteral("https://opencode.ai/inference/go/v1/usage");
  int status = 0;
  QString error;
  const QByteArray body = httpGet(url,
                                  {{"Authorization", "Bearer " + key.toUtf8()},
                                   {"User-Agent", "LazyCoder/1.0"}},
                                  10000, &status, &error);
  if (status == 200) {
    info = parseOpenCodeUsageJson(body, status);
    info.fetchedAtMs = QDateTime::currentMSecsSinceEpoch();
    return info;
  }
  if (status == 403) return parseOpenCodeUsageJson(body, 403);
  if (status == 401) return parseOpenCodeUsageJson(body, 401);
  info.billing = QStringLiteral("api-key");
  if (status > 0)
    info.note = QStringLiteral("API key \u00b7 Go usage unavailable (HTTP %1)").arg(status);
  else
    info.note = QStringLiteral("API key \u00b7 Go usage unavailable (%1)")
                    .arg(error.isEmpty() ? QStringLiteral("network error") : error);
  return info;
}

ProviderLimitInfo collectAntigravityLimits(const QString &agyPath)
{
  ProviderLimitInfo info = makeBase(QStringLiteral("antigravity"), QStringLiteral("Antigravity"));
  QString binary = qEnvironmentVariable("LAZYCODER_AGY_BIN").trimmed();
  if (binary.isEmpty()) binary = agyPath.trimmed();
  if (binary.isEmpty()) binary = qEnvironmentVariable("ANTIGRAVITY_BIN").trimmed();
  if (binary.isEmpty()) {
    const QString candidate = QDir::homePath() + QStringLiteral("/.gemini/bin/agy");
    if (QFileInfo(candidate).isExecutable()) binary = candidate;
  }
  if (binary.isEmpty()) binary = QStandardPaths::findExecutable(QStringLiteral("agy"));
  if (binary.isEmpty() || !QFileInfo(binary).isExecutable()) {
    info.billing = QStringLiteral("unavailable");
    info.note = QStringLiteral("Antigravity CLI not found.");
    return info;
  }
  QProcess process;
  process.setProgram(binary);
  process.setArguments({QStringLiteral("--no-server"), QStringLiteral("usage"),
                        QStringLiteral("--json")});
  process.start();
  if (!process.waitForFinished(30000)) {
    process.kill();
    process.waitForFinished(1000);
    info.billing = QStringLiteral("unavailable");
    info.note = QStringLiteral("Antigravity quota check timed out.");
    return info;
  }
  const QByteArray output = process.readAllStandardOutput();
  if (output.trimmed().isEmpty()) {
    info.billing = QStringLiteral("unavailable");
    info.note = QStringLiteral("Antigravity quota check failed.");
    return info;
  }
  info = parseAntigravityUsageJson(output);
  info.fetchedAtMs = QDateTime::currentMSecsSinceEpoch();
  return info;
}

ProviderLimitInfo collectCodexLimits()
{
  ProviderLimitInfo info = makeBase(QStringLiteral("codex"), QStringLiteral("Codex"));
  const QString codexHome = codexHomeDir();
  if (!QFileInfo(codexHome).isDir()) {
    info.billing = QStringLiteral("unavailable");
    info.note = QStringLiteral("Codex CLI not found.");
    return info;
  }
  const QJsonObject auth = readJsonFile(codexHome + QStringLiteral("/auth.json"));
  const QJsonObject tokens = auth.value(QStringLiteral("tokens")).toObject();
  const QString accessToken = tokens.value(QStringLiteral("access_token")).toString();
  const QString accountId = tokens.value(QStringLiteral("account_id")).toString();
  QString apiKey = auth.value(QStringLiteral("OPENAI_API_KEY")).toString().trimmed();
  if (apiKey.isEmpty()) apiKey = qEnvironmentVariable("OPENAI_API_KEY").trimmed();
  if (!accessToken.isEmpty()) {
    QString url = qEnvironmentVariable("LAZYCODER_CODEX_USAGE_URL").trimmed();
    if (url.isEmpty()) url = QStringLiteral("https://chatgpt.com/backend-api/wham/usage");
    QList<QPair<QByteArray, QByteArray>> headers{
        {"Authorization", "Bearer " + accessToken.toUtf8()},
        {"User-Agent", "codex_cli_rs/0.0.0 (LazyCoder)"}};
    if (!accountId.isEmpty()) headers.append({"ChatGPT-Account-Id", accountId.toUtf8()});
    int status = 0;
    QString error;
    const QByteArray body = httpGet(url, headers, 10000, &status, &error);
    if (status == 200) {
      info = parseCodexUsageJson(body);
      info.fetchedAtMs = QDateTime::currentMSecsSinceEpoch();
      return info;
    }
    const QVector<ProviderLimitWindow> snapshot = codexSessionRateWindows(codexHome);
    info.billing = QStringLiteral("subscription");
    if (!snapshot.isEmpty()) {
      info.windows = snapshot;
      info.note = QStringLiteral("Last Codex session snapshot");
    } else if (status > 0) {
      info.note = QStringLiteral("Codex usage unavailable (HTTP %1).").arg(status);
    } else {
      info.note = QStringLiteral("Codex usage unavailable (%1).")
                      .arg(error.isEmpty() ? QStringLiteral("network error") : error);
    }
    return info;
  }
  if (!apiKey.isEmpty()) {
    info.billing = QStringLiteral("api-key");
    info.note = QStringLiteral("OpenAI API key \u00b7 credits estimated from token pricing");
    return info;
  }
  const QVector<ProviderLimitWindow> snapshot = codexSessionRateWindows(codexHome);
  if (!snapshot.isEmpty()) {
    info.billing = QStringLiteral("subscription");
    info.windows = snapshot;
    info.note = QStringLiteral("Last Codex session snapshot");
    return info;
  }
  info.billing = QStringLiteral("unavailable");
  info.note = QStringLiteral("Codex is not signed in.");
  return info;
}

} // namespace lazycoder
