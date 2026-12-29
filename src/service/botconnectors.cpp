#include "service/botconnectors.h"

#include "core/paths.h"
#include "core/settings.h"

#include <QDateTime>
#include <algorithm>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

namespace lazycoder::service {
namespace {

const char *kSlackTokenKey = "slackBotToken";
const char *kDiscordTokenKey = "discordBotToken";
const char *kArattaiTokenKey = "arattaiAccessToken";
const char *kArattaiClientIdKey = "arattaiClientId";
const char *kArattaiClientSecretKey = "arattaiClientSecret";

QString scopedKey(const char *base, const QString &accountId)
{
  const QString key = QString::fromLatin1(base);
  return accountId.isEmpty() ? key : key + QLatin1Char('_') + accountId;
}

QString scopedMeta(const QString &base, const QString &accountId)
{
  return accountId.isEmpty() ? base : base + QLatin1Char('_') + accountId;
}

QString cursorMeta(const QString &base, const QString &accountId, const QString &channel)
{
  return accountId.isEmpty() ? base + channel : base + accountId + QLatin1Char('_') + channel;
}

QString envBase(const char *name, const QString &fallback)
{
  QString value = QString::fromUtf8(qgetenv(name)).trimmed();
  if (value.isEmpty()) value = fallback;
  while (value.endsWith(QLatin1Char('/'))) value.chop(1);
  return value;
}

QString slackBase()
{
  return envBase("LAZYCODER_SLACK_API_URL", QStringLiteral("https://slack.com/api"));
}

QString discordBase()
{
  return envBase("LAZYCODER_DISCORD_API_URL", QStringLiteral("https://discord.com/api/v10"));
}

QString arattaiBase()
{
  return envBase("LAZYCODER_ARATTAI_API_URL", QStringLiteral("https://api.arattai.in/restapi/v4"));
}

QString arattaiTokenUrl()
{
  return envBase("LAZYCODER_ARATTAI_TOKEN_URL",
                 QStringLiteral("https://accounts.arattai.in/oauth/v2/token"));
}

int pollMs(const char *env, int fallback)
{
  bool ok = false;
  const int value = QString::fromUtf8(qgetenv(env)).toInt(&ok);
  return ok && value >= 20 ? value : fallback;
}

QString stripLeadingMentions(const QString &text, const QString &pattern)
{
  QString out = text.trimmed();
  const QRegularExpression re(pattern);
  for (int i = 0; i < 3; ++i) {
    const QRegularExpressionMatch match = re.match(out);
    if (!match.hasMatch() || match.capturedLength() == 0) break;
    out = out.mid(match.capturedLength()).trimmed();
  }
  return out;
}

int compareDiscordIds(const QString &a, const QString &b)
{
  if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
  return a.compare(b);
}

QString discordError(const QByteArray &data, const QString &fallback)
{
  const QJsonObject obj = QJsonDocument::fromJson(data).object();
  const QString message = obj.value(QStringLiteral("message")).toString();
  if (!message.isEmpty()) return message;
  const QJsonValue errors = obj.value(QStringLiteral("errors"));
  if (!errors.isUndefined() && !errors.isNull())
    return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)).left(240);
  return fallback;
}

} // namespace

QStringList parseChannelIds(const QJsonValue &value)
{
  QStringList out;
  QStringList raw;
  if (value.isArray()) {
    for (const QJsonValue &v : value.toArray()) raw << v.toString();
  } else if (value.isString()) {
    const QString text = value.toString().trimmed();
    if (text.startsWith(QLatin1Char('['))) {
      const QJsonArray arr = QJsonDocument::fromJson(text.toUtf8()).array();
      for (const QJsonValue &v : arr) raw << v.toString();
    }
    if (raw.isEmpty()) raw = text.split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts);
  }
  for (const QString &item : raw) {
    const QString trimmed = item.trimmed();
    if (!trimmed.isEmpty() && !out.contains(trimmed)) out << trimmed;
  }
  return out;
}

QStringList storedChannelIds(ServiceStore *store, const QString &metaKey)
{
  if (!store) return {};
  return parseChannelIds(store->meta(metaKey));
}

QString handleBotCommand(const QString &platform, const QString &chatId, const QString &rawText,
                         ServiceStore *store, const BotHooks &hooks)
{
  const QString trimmed = rawText.trimmed();
  if (trimmed.isEmpty()) return QString();
  const QString command = trimmed.section(QLatin1Char(' '), 0, 0).toLower();
  const QString rest = trimmed.mid(command.length()).trimmed();
  if (command == QStringLiteral("/help") || command == QStringLiteral("/start")) {
    return QStringLiteral("/run <prompt> — start a task\n/status — recent tasks\n/stop — stop all tasks\n"
                          "/projects — known projects\n/approve <id> — approve a pending action\n"
                          "/deny <id> — deny a pending action");
  }
  if (command == QStringLiteral("/projects"))
    return hooks.onProjectsText ? hooks.onProjectsText() : QString();
  if (command == QStringLiteral("/status"))
    return hooks.onStatusText ? hooks.onStatusText() : QString();
  if (command == QStringLiteral("/stop"))
    return hooks.onStopAll ? hooks.onStopAll() : QString();
  if (command == QStringLiteral("/approve") || command == QStringLiteral("/deny")) {
    if (rest.isEmpty()) return QStringLiteral("Usage: %1 <approval-id>").arg(command);
    if (hooks.onApproval) hooks.onApproval(rest, command == QStringLiteral("/approve"), platform);
    return command == QStringLiteral("/approve") ? QStringLiteral("Approved.") : QStringLiteral("Denied.");
  }
  QString prompt = rest;
  if (command == QStringLiteral("/run")) {
    if (prompt.isEmpty()) return QStringLiteral("Usage: /run <prompt>");
  } else if (trimmed.startsWith(QLatin1Char('/'))) {
    return QStringLiteral("Unknown command. Send /help.");
  } else {
    prompt = trimmed;
  }
  if (!hooks.onRunTask) return QStringLiteral("Task runner is unavailable.");
  QString project;
  const QString savedProject = store ? store->meta(QStringLiteral("last_project")) : QString();
  const QString first = prompt.section(QLatin1Char(' '), 0, 0);
  if (store) {
    for (const QString &known : store->knownProjects()) {
      if (first == known || first == QFileInfo(known).fileName()) {
        project = known;
        prompt = prompt.mid(first.length()).trimmed();
        break;
      }
    }
  }
  if (project.isEmpty()) project = savedProject;
  if (prompt.isEmpty()) return QStringLiteral("Tell me what to do: /run <prompt>");
  Q_UNUSED(chatId);
  const QJsonObject result = hooks.onRunTask(prompt, project, platform);
  if (!result.value(QStringLiteral("ok")).toBool())
    return QStringLiteral("Could not start: %1")
        .arg(result.value(QStringLiteral("error")).toString(QStringLiteral("unknown error")));
  const QJsonObject task = result.value(QStringLiteral("task")).toObject();
  return QStringLiteral("Task #%1 started.").arg(task.value(QStringLiteral("id")).toString().right(4));
}

// ------------------------------------------------------------- SlackConnector
SlackConnector::SlackConnector(ServiceStore *store, QObject *parent)
    : QObject(parent), store_(store), network_(new QNetworkAccessManager(this)),
      pollTimer_(new QTimer(this))
{
  pollTimer_->setSingleShot(true);
  connect(pollTimer_, &QTimer::timeout, this, &SlackConnector::poll);
}

void SlackConnector::setAccountId(const QString &accountId)
{
  accountId_ = accountId.trimmed();
}

QString SlackConnector::token() const
{
  return SecretStore::get(scopedKey(kSlackTokenKey, accountId_), paths::secretsFile());
}

void SlackConnector::setToken(const QString &token)
{
  SecretStore::put(scopedKey(kSlackTokenKey, accountId_), token.trimmed(), paths::secretsFile());
  emit statusChanged();
}

QStringList SlackConnector::channels() const
{
  return storedChannelIds(store_, scopedMeta(QStringLiteral("slack_channels"), accountId_));
}

void SlackConnector::setChannels(const QStringList &channels)
{
  if (!store_) return;
  const QStringList cleaned = parseChannelIds(QJsonArray::fromStringList(channels));
  store_->setMeta(scopedMeta(QStringLiteral("slack_channels"), accountId_),
                  QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(cleaned)).toJson(QJsonDocument::Compact)));
  emit statusChanged();
}

void SlackConnector::clearConfig()
{
  setToken(QString());
  if (store_) store_->setMeta(scopedMeta(QStringLiteral("slack_channels"), accountId_), QString());
  stop();
  emit statusChanged();
}

bool SlackConnector::configured() const
{
  return !token().isEmpty() && !channels().isEmpty();
}

QJsonObject SlackConnector::status() const
{
  return QJsonObject{{QStringLiteral("id"), accountId_},
                     {QStringLiteral("name"), displayName_},
                     {QStringLiteral("platform"), QStringLiteral("slack")},
                     {QStringLiteral("configured"), configured()},
                     {QStringLiteral("running"), running_},
                     {QStringLiteral("polling"), polling_},
                     {QStringLiteral("channels"), QJsonArray::fromStringList(channels())},
                     {QStringLiteral("has_token"), !token().isEmpty()},
                     {QStringLiteral("last_error"), lastError_},
                     {QStringLiteral("last_send_ok"), lastSendOk_},
                     {QStringLiteral("last_activity_at"), double(lastActivityAt_)}};
}

void SlackConnector::start()
{
  if (running_) return;
  if (!configured()) {
    emit statusChanged();
    return;
  }
  running_ = true;
  emit statusChanged();
  schedulePoll(80);
}

void SlackConnector::stop()
{
  if (!running_) return;
  running_ = false;
  polling_ = false;
  pendingPolls_ = 0;
  if (pollTimer_) pollTimer_->stop();
  emit statusChanged();
}

void SlackConnector::schedulePoll(int ms)
{
  if (!running_ || !pollTimer_) return;
  pollTimer_->start(ms);
}

void SlackConnector::poll()
{
  if (!running_ || !configured() || polling_) return;
  polling_ = true;
  const QStringList ids = channels();
  pendingPolls_ = ids.size();
  for (const QString &channel : ids) pollChannel(channel);
}

void SlackConnector::pollChannel(const QString &channel)
{
  QUrl url(slackBase() + QStringLiteral("/conversations.history"));
  QUrlQuery query;
  query.addQueryItem(QStringLiteral("channel"), channel);
  query.addQueryItem(QStringLiteral("limit"), QStringLiteral("50"));
  url.setQuery(query);
  QNetworkRequest request(url);
  request.setRawHeader("Authorization", QByteArray("Bearer ") + token().toUtf8());
  request.setTransferTimeout(15000);
  QNetworkReply *reply = network_->get(request);
  connect(reply, &QNetworkReply::finished, this, [this, reply, channel] {
    const QByteArray data = reply->readAll();
    const QString netError = reply->error() == QNetworkReply::NoError ? QString() : reply->errorString();
    reply->deleteLater();
    if (!netError.isEmpty()) {
      lastError_ = netError;
    } else {
      const QJsonObject root = QJsonDocument::fromJson(data).object();
      if (!root.value(QStringLiteral("ok")).toBool(true)) {
        lastError_ = root.value(QStringLiteral("error")).toString(QStringLiteral("Slack API error"));
      } else {
        lastError_.clear();
        processHistory(channel, root);
      }
    }
    if (pendingPolls_ > 0) --pendingPolls_;
    if (pendingPolls_ <= 0) {
      polling_ = false;
      if (running_) schedulePoll(pollMs("LAZYCODER_SLACK_POLL_MS", 5000));
      emit statusChanged();
    }
  });
}

void SlackConnector::processHistory(const QString &channel, const QJsonObject &root)
{
  if (!store_) return;
  const QJsonArray messages = root.value(QStringLiteral("messages")).toArray();
  if (messages.isEmpty()) return;
  const QString metaKey = cursorMeta(QStringLiteral("slack_last_"), accountId_, channel);
  const QString cursor = store_->meta(metaKey);
  QString newest;
  QVector<QJsonObject> fresh;
  for (const QJsonValue &value : messages) {
    const QJsonObject msg = value.toObject();
    const QString ts = msg.value(QStringLiteral("ts")).toString();
    if (ts.isEmpty()) continue;
    if (newest.isEmpty() || ts.toDouble() > newest.toDouble()) newest = ts;
    if (cursor.isEmpty()) continue;
    if (ts.toDouble() <= cursor.toDouble()) continue;
    if (!msg.value(QStringLiteral("bot_id")).toString().isEmpty()
        || msg.value(QStringLiteral("subtype")).toString() == QStringLiteral("bot_message"))
      continue;
    if (msg.value(QStringLiteral("text")).toString().trimmed().isEmpty()) continue;
    fresh.append(msg);
  }
  if (cursor.isEmpty()) {
    if (!newest.isEmpty()) store_->setMeta(metaKey, newest);
    return;
  }
  std::sort(fresh.begin(), fresh.end(), [](const QJsonObject &a, const QJsonObject &b) {
    return a.value(QStringLiteral("ts")).toString().toDouble()
        < b.value(QStringLiteral("ts")).toString().toDouble();
  });
  for (const QJsonObject &msg : fresh) {
    const QString text = stripLeadingMentions(msg.value(QStringLiteral("text")).toString(),
                                              QStringLiteral("^(?:<@[^>]+>\\s*)+"));
    if (text.isEmpty()) continue;
    lastActivityAt_ = QDateTime::currentMSecsSinceEpoch();
    const QString reply = handleMessage(channel, text);
    if (!reply.isEmpty()) postMessage(channel, reply);
  }
  if (!newest.isEmpty() && newest.toDouble() > cursor.toDouble())
    store_->setMeta(metaKey, newest);
}

QString SlackConnector::handleMessage(const QString &channel, const QString &text)
{
  return handleBotCommand(QStringLiteral("slack"), channel, text, store_, hooks);
}

void SlackConnector::sendMessage(const QString &channel, const QString &text)
{
  if (channel.isEmpty() || text.trimmed().isEmpty()) return;
  postMessage(channel, text);
}

void SlackConnector::broadcast(const QString &text)
{
  if (!configured()) return;
  for (const QString &channel : channels()) postMessage(channel, text);
}

bool SlackConnector::sendTestMessage(QString *error)
{
  if (token().isEmpty()) {
    if (error) *error = QStringLiteral("Add a Slack bot token first");
    return false;
  }
  if (channels().isEmpty()) {
    if (error) *error = QStringLiteral("Add at least one Slack channel ID");
    return false;
  }
  broadcast(QStringLiteral("LazyCoder is connected to Slack."));
  return true;
}

void SlackConnector::postMessage(const QString &channel, const QString &text)
{
  if (token().isEmpty()) return;
  QNetworkRequest request{QUrl(slackBase() + QStringLiteral("/chat.postMessage"))};
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json; charset=utf-8"));
  request.setRawHeader("Authorization", QByteArray("Bearer ") + token().toUtf8());
  request.setTransferTimeout(15000);
  const QJsonObject body{{QStringLiteral("channel"), channel},
                         {QStringLiteral("text"), text.left(3900)}};
  QNetworkReply *reply = network_->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    const QByteArray data = reply->readAll();
    const QString netError = reply->error() == QNetworkReply::NoError ? QString() : reply->errorString();
    reply->deleteLater();
    if (!netError.isEmpty()) {
      lastSendOk_ = false;
      lastError_ = netError;
    } else {
      const QJsonObject root = QJsonDocument::fromJson(data).object();
      const bool ok = root.value(QStringLiteral("ok")).toBool(false);
      lastSendOk_ = ok;
      lastError_ = ok ? QString() : root.value(QStringLiteral("error")).toString(QStringLiteral("Slack send failed"));
    }
    lastActivityAt_ = QDateTime::currentMSecsSinceEpoch();
    emit statusChanged();
  });
}

// ----------------------------------------------------------- DiscordConnector
DiscordConnector::DiscordConnector(ServiceStore *store, QObject *parent)
    : QObject(parent), store_(store), network_(new QNetworkAccessManager(this)),
      pollTimer_(new QTimer(this))
{
  pollTimer_->setSingleShot(true);
  connect(pollTimer_, &QTimer::timeout, this, &DiscordConnector::poll);
}

void DiscordConnector::setAccountId(const QString &accountId)
{
  accountId_ = accountId.trimmed();
}

QString DiscordConnector::token() const
{
  return SecretStore::get(scopedKey(kDiscordTokenKey, accountId_), paths::secretsFile());
}

void DiscordConnector::setToken(const QString &token)
{
  SecretStore::put(scopedKey(kDiscordTokenKey, accountId_), token.trimmed(), paths::secretsFile());
  emit statusChanged();
}

QStringList DiscordConnector::channels() const
{
  return storedChannelIds(store_, scopedMeta(QStringLiteral("discord_channels"), accountId_));
}

void DiscordConnector::setChannels(const QStringList &channels)
{
  if (!store_) return;
  const QStringList cleaned = parseChannelIds(QJsonArray::fromStringList(channels));
  store_->setMeta(scopedMeta(QStringLiteral("discord_channels"), accountId_),
                  QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(cleaned)).toJson(QJsonDocument::Compact)));
  emit statusChanged();
}

void DiscordConnector::clearConfig()
{
  setToken(QString());
  if (store_) store_->setMeta(scopedMeta(QStringLiteral("discord_channels"), accountId_), QString());
  stop();
  emit statusChanged();
}

bool DiscordConnector::configured() const
{
  return !token().isEmpty() && !channels().isEmpty();
}

QJsonObject DiscordConnector::status() const
{
  return QJsonObject{{QStringLiteral("id"), accountId_},
                     {QStringLiteral("name"), displayName_},
                     {QStringLiteral("platform"), QStringLiteral("discord")},
                     {QStringLiteral("configured"), configured()},
                     {QStringLiteral("running"), running_},
                     {QStringLiteral("polling"), polling_},
                     {QStringLiteral("channels"), QJsonArray::fromStringList(channels())},
                     {QStringLiteral("has_token"), !token().isEmpty()},
                     {QStringLiteral("last_error"), lastError_},
                     {QStringLiteral("last_send_ok"), lastSendOk_},
                     {QStringLiteral("last_activity_at"), double(lastActivityAt_)}};
}

void DiscordConnector::start()
{
  if (running_) return;
  if (!configured()) {
    emit statusChanged();
    return;
  }
  running_ = true;
  emit statusChanged();
  schedulePoll(80);
}

void DiscordConnector::stop()
{
  if (!running_) return;
  running_ = false;
  polling_ = false;
  pendingPolls_ = 0;
  if (pollTimer_) pollTimer_->stop();
  emit statusChanged();
}

void DiscordConnector::schedulePoll(int ms)
{
  if (!running_ || !pollTimer_) return;
  pollTimer_->start(ms);
}

void DiscordConnector::poll()
{
  if (!running_ || !configured() || polling_) return;
  polling_ = true;
  const QStringList ids = channels();
  pendingPolls_ = ids.size();
  for (const QString &channel : ids) pollChannel(channel);
}

void DiscordConnector::pollChannel(const QString &channel)
{
  QUrl url(discordBase() + QStringLiteral("/channels/") + QString::fromLatin1(QUrl::toPercentEncoding(channel)) + QStringLiteral("/messages"));
  QUrlQuery query;
  query.addQueryItem(QStringLiteral("limit"), QStringLiteral("50"));
  const QString cursor = store_ ? store_->meta(cursorMeta(QStringLiteral("discord_last_"), accountId_, channel)) : QString();
  if (!cursor.isEmpty()) query.addQueryItem(QStringLiteral("after"), cursor);
  url.setQuery(query);
  QNetworkRequest request(url);
  request.setRawHeader("Authorization", QByteArray("Bot ") + token().toUtf8());
  request.setTransferTimeout(15000);
  QNetworkReply *reply = network_->get(request);
  connect(reply, &QNetworkReply::finished, this, [this, reply, channel] {
    const QByteArray data = reply->readAll();
    const QString netError = reply->error() == QNetworkReply::NoError ? QString() : reply->errorString();
    reply->deleteLater();
    if (!netError.isEmpty()) {
      lastError_ = netError;
    } else {
      const QJsonDocument doc = QJsonDocument::fromJson(data);
      if (!doc.isArray()) {
        lastError_ = discordError(data, QStringLiteral("Discord API error"));
      } else {
        lastError_.clear();
        processMessages(channel, doc.array());
      }
    }
    if (pendingPolls_ > 0) --pendingPolls_;
    if (pendingPolls_ <= 0) {
      polling_ = false;
      if (running_) schedulePoll(pollMs("LAZYCODER_DISCORD_POLL_MS", 4000));
      emit statusChanged();
    }
  });
}

void DiscordConnector::processMessages(const QString &channel, const QJsonArray &messages)
{
  if (!store_) return;
  if (messages.isEmpty()) return;
  const QString metaKey = cursorMeta(QStringLiteral("discord_last_"), accountId_, channel);
  QString cursor = store_->meta(metaKey);
  QVector<QJsonObject> fresh;
  QString newest = cursor;
  for (const QJsonValue &value : messages) {
    const QJsonObject msg = value.toObject();
    const QString id = msg.value(QStringLiteral("id")).toString();
    if (id.isEmpty()) continue;
    if (newest.isEmpty() || compareDiscordIds(id, newest) > 0) newest = id;
    if (cursor.isEmpty()) continue;
    if (compareDiscordIds(id, cursor) <= 0) continue;
    const QJsonObject author = msg.value(QStringLiteral("author")).toObject();
    if (author.value(QStringLiteral("bot")).toBool(false)) continue;
    if (msg.value(QStringLiteral("webhook_id")).toString().isEmpty() == false) continue;
    if (msg.value(QStringLiteral("content")).toString().trimmed().isEmpty()) continue;
    fresh.append(msg);
  }
  if (cursor.isEmpty()) {
    if (!newest.isEmpty()) store_->setMeta(metaKey, newest);
    return;
  }
  std::sort(fresh.begin(), fresh.end(), [](const QJsonObject &a, const QJsonObject &b) {
    return compareDiscordIds(a.value(QStringLiteral("id")).toString(),
                             b.value(QStringLiteral("id")).toString()) < 0;
  });
  for (const QJsonObject &msg : fresh) {
    const QString text = stripLeadingMentions(msg.value(QStringLiteral("content")).toString(),
                                              QStringLiteral("^(?:<@!?\\d+>\\s*)+"));
    if (text.isEmpty()) continue;
    lastActivityAt_ = QDateTime::currentMSecsSinceEpoch();
    const QString reply = handleMessage(channel, text);
    if (!reply.isEmpty()) postMessage(channel, reply);
  }
  if (!newest.isEmpty() && (cursor.isEmpty() || compareDiscordIds(newest, cursor) > 0))
    store_->setMeta(metaKey, newest);
}

QString DiscordConnector::handleMessage(const QString &channel, const QString &text)
{
  return handleBotCommand(QStringLiteral("discord"), channel, text, store_, hooks);
}

void DiscordConnector::sendMessage(const QString &channel, const QString &text)
{
  if (channel.isEmpty() || text.trimmed().isEmpty()) return;
  postMessage(channel, text);
}

void DiscordConnector::broadcast(const QString &text)
{
  if (!configured()) return;
  for (const QString &channel : channels()) postMessage(channel, text);
}

bool DiscordConnector::sendTestMessage(QString *error)
{
  if (token().isEmpty()) {
    if (error) *error = QStringLiteral("Add a Discord bot token first");
    return false;
  }
  if (channels().isEmpty()) {
    if (error) *error = QStringLiteral("Add at least one Discord channel ID");
    return false;
  }
  broadcast(QStringLiteral("LazyCoder is connected to Discord."));
  return true;
}

void DiscordConnector::postMessage(const QString &channel, const QString &text)
{
  if (token().isEmpty()) return;
  QNetworkRequest request{QUrl(discordBase() + QStringLiteral("/channels/")
                               + QString::fromLatin1(QUrl::toPercentEncoding(channel))
                               + QStringLiteral("/messages"))};
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json; charset=utf-8"));
  request.setRawHeader("Authorization", QByteArray("Bot ") + token().toUtf8());
  request.setTransferTimeout(15000);
  const QJsonObject body{{QStringLiteral("content"), text.left(2000)}};
  QNetworkReply *reply = network_->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    const QByteArray data = reply->readAll();
    const QString netError = reply->error() == QNetworkReply::NoError ? QString() : reply->errorString();
    reply->deleteLater();
    if (!netError.isEmpty()) {
      lastSendOk_ = false;
      lastError_ = netError;
    } else {
      const QJsonObject root = QJsonDocument::fromJson(data).object();
      const bool ok = !root.value(QStringLiteral("id")).toString().isEmpty();
      lastSendOk_ = ok;
      lastError_ = ok ? QString() : discordError(data, QStringLiteral("Discord send failed"));
    }
    lastActivityAt_ = QDateTime::currentMSecsSinceEpoch();
    emit statusChanged();
  });
}

// ----------------------------------------------------------- ArattaiConnector
ArattaiConnector::ArattaiConnector(ServiceStore *store, QObject *parent)
    : QObject(parent), store_(store), network_(new QNetworkAccessManager(this))
{
}

void ArattaiConnector::setAccountId(const QString &accountId)
{
  accountId_ = accountId.trimmed();
}

QString ArattaiConnector::accessToken() const
{
  return SecretStore::get(scopedKey(kArattaiTokenKey, accountId_), paths::secretsFile());
}

QString ArattaiConnector::clientId() const
{
  return SecretStore::get(scopedKey(kArattaiClientIdKey, accountId_), paths::secretsFile());
}

QString ArattaiConnector::clientSecret() const
{
  return SecretStore::get(scopedKey(kArattaiClientSecretKey, accountId_), paths::secretsFile());
}

void ArattaiConnector::setAccessToken(const QString &token)
{
  SecretStore::put(scopedKey(kArattaiTokenKey, accountId_), token.trimmed(), paths::secretsFile());
  emit statusChanged();
}

void ArattaiConnector::setClientCredentials(const QString &id, const QString &secret)
{
  SecretStore::put(scopedKey(kArattaiClientIdKey, accountId_), id.trimmed(), paths::secretsFile());
  SecretStore::put(scopedKey(kArattaiClientSecretKey, accountId_), secret.trimmed(), paths::secretsFile());
  emit statusChanged();
}

QStringList ArattaiConnector::channels() const
{
  return storedChannelIds(store_, scopedMeta(QStringLiteral("arattai_channels"), accountId_));
}

void ArattaiConnector::setChannels(const QStringList &channels)
{
  if (!store_) return;
  const QStringList cleaned = parseChannelIds(QJsonArray::fromStringList(channels));
  store_->setMeta(scopedMeta(QStringLiteral("arattai_channels"), accountId_),
                  QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(cleaned)).toJson(QJsonDocument::Compact)));
  emit statusChanged();
}

void ArattaiConnector::clearConfig()
{
  setAccessToken(QString());
  setClientCredentials(QString(), QString());
  if (store_) {
    store_->setMeta(scopedMeta(QStringLiteral("arattai_channels"), accountId_), QString());
    store_->setMeta(scopedMeta(QStringLiteral("arattai_token_expires"), accountId_), QString());
  }
  stop();
  emit statusChanged();
}

bool ArattaiConnector::configured() const
{
  const bool hasAuth = !accessToken().isEmpty()
      || (!clientId().isEmpty() && !clientSecret().isEmpty());
  return hasAuth && !channels().isEmpty();
}

QJsonObject ArattaiConnector::status() const
{
  return QJsonObject{{QStringLiteral("id"), accountId_},
                     {QStringLiteral("name"), displayName_},
                     {QStringLiteral("platform"), QStringLiteral("arattai")},
                     {QStringLiteral("configured"), configured()},
                     {QStringLiteral("running"), running_},
                     {QStringLiteral("polling"), false},
                     {QStringLiteral("channels"), QJsonArray::fromStringList(channels())},
                     {QStringLiteral("has_token"), !accessToken().isEmpty()},
                     {QStringLiteral("has_client_credentials"), !clientId().isEmpty() && !clientSecret().isEmpty()},
                     {QStringLiteral("last_error"), lastError_},
                     {QStringLiteral("last_send_ok"), lastSendOk_},
                     {QStringLiteral("last_activity_at"), double(lastActivityAt_)},
                     {QStringLiteral("mode"), QStringLiteral("broadcast")}};
}

void ArattaiConnector::start()
{
  if (running_) return;
  if (!configured()) {
    emit statusChanged();
    return;
  }
  running_ = true;
  emit statusChanged();
}

void ArattaiConnector::stop()
{
  if (!running_) return;
  running_ = false;
  pending_.clear();
  emit statusChanged();
}

void ArattaiConnector::setError(const QString &error, bool sendOk)
{
  lastError_ = error;
  lastSendOk_ = sendOk;
  lastActivityAt_ = QDateTime::currentMSecsSinceEpoch();
  emit statusChanged();
}

void ArattaiConnector::ensureToken(std::function<void(bool)> done)
{
  const QString token = accessToken();
  const qint64 expires = store_ ? store_->meta(scopedMeta(QStringLiteral("arattai_token_expires"), accountId_)).toLongLong() : 0;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (!token.isEmpty() && (expires <= 0 || expires > now + 60000)) {
    if (done) done(true);
    return;
  }
  if (clientId().isEmpty() || clientSecret().isEmpty()) {
    if (!token.isEmpty() && expires > 0 && expires <= now) {
      setError(QStringLiteral("Arattai access token expired; add client credentials or a fresh token"), false);
    }
    if (done) done(!token.isEmpty());
    return;
  }
  if (done) tokenWaiters_.append(done);
  if (refreshing_) return;
  requestToken([this](bool ok) {
    const auto waiters = tokenWaiters_;
    tokenWaiters_.clear();
    for (const auto &waiter : waiters)
      if (waiter) waiter(ok);
  });
}

void ArattaiConnector::requestToken(std::function<void(bool)> done)
{
  refreshing_ = true;
  QUrl url(arattaiTokenUrl());
  QUrlQuery query;
  query.addQueryItem(QStringLiteral("client_id"), clientId());
  query.addQueryItem(QStringLiteral("client_secret"), clientSecret());
  query.addQueryItem(QStringLiteral("grant_type"), QStringLiteral("client_credentials"));
  query.addQueryItem(QStringLiteral("scope"), QStringLiteral("Arattai.Channels.READ,Arattai.Messages.CREATE"));
  url.setQuery(query);
  QNetworkRequest request(url);
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
  request.setTransferTimeout(15000);
  QNetworkReply *reply = network_->post(request, QByteArray());
  connect(reply, &QNetworkReply::finished, this, [this, reply, done] {
    const QByteArray data = reply->readAll();
    const QString netError = reply->error() == QNetworkReply::NoError ? QString() : reply->errorString();
    reply->deleteLater();
    refreshing_ = false;
    bool ok = false;
    if (!netError.isEmpty()) {
      setError(netError, false);
    } else {
      const QJsonObject root = QJsonDocument::fromJson(data).object();
      const QString token = root.value(QStringLiteral("access_token")).toString();
      if (token.isEmpty()) {
        setError(root.value(QStringLiteral("error")).toString(
                     root.value(QStringLiteral("message")).toString(QStringLiteral("Arattai token request failed"))),
                 false);
      } else {
        SecretStore::put(scopedKey(kArattaiTokenKey, accountId_), token, paths::secretsFile());
        const int expiresIn = root.value(QStringLiteral("expires_in")).toInt(3600);
        if (store_) {
          store_->setMeta(scopedMeta(QStringLiteral("arattai_token_expires"), accountId_),
                          QString::number(QDateTime::currentMSecsSinceEpoch() + qint64(qMax(60, expiresIn)) * 1000));
        }
        lastError_.clear();
        ok = true;
      }
    }
    if (done) done(ok);
  });
}

void ArattaiConnector::sendMessage(const QString &channel, const QString &text)
{
  if (channel.isEmpty() || text.trimmed().isEmpty() || !configured()) return;
  pending_.enqueue({channel, text.left(1000000)});
  ensureToken([this](bool ok) {
    if (!ok) {
      pending_.clear();
      emit statusChanged();
      return;
    }
    flushQueue();
  });
}

void ArattaiConnector::flushQueue()
{
  while (!pending_.isEmpty()) {
    const auto item = pending_.dequeue();
    postMessage(item.first, item.second);
  }
}

void ArattaiConnector::broadcast(const QString &text)
{
  if (!configured()) return;
  for (const QString &channel : channels()) sendMessage(channel, text);
}

bool ArattaiConnector::sendTestMessage(QString *error)
{
  const bool hasAuth = !accessToken().isEmpty()
      || (!clientId().isEmpty() && !clientSecret().isEmpty());
  if (!hasAuth) {
    if (error) *error = QStringLiteral("Add an Arattai access token or client credentials first");
    return false;
  }
  if (channels().isEmpty()) {
    if (error) *error = QStringLiteral("Add at least one Arattai channel ID or username");
    return false;
  }
  broadcast(QStringLiteral("LazyCoder is connected to Arattai."));
  return true;
}

void ArattaiConnector::postMessage(const QString &channel, const QString &text)
{
  const QString token = accessToken();
  if (token.isEmpty()) {
    setError(QStringLiteral("Arattai access token unavailable"), false);
    return;
  }
  const QString encoded = QString::fromLatin1(QUrl::toPercentEncoding(channel));
  QNetworkRequest request{QUrl(arattaiBase() + QStringLiteral("/channels/") + encoded + QStringLiteral("/messages"))};
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json; charset=utf-8"));
  request.setRawHeader("Authorization", QByteArray("Bearer ") + token.toUtf8());
  request.setTransferTimeout(15000);
  const QJsonObject body{{QStringLiteral("text"), text.left(1000000)}};
  QNetworkReply *reply = network_->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    const QByteArray data = reply->readAll();
    const QString netError = reply->error() == QNetworkReply::NoError ? QString() : reply->errorString();
    const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    reply->deleteLater();
    if (!netError.isEmpty()) {
      setError(netError, false);
      return;
    }
    const QJsonObject root = QJsonDocument::fromJson(data).object();
    if (httpStatus >= 400 || root.contains(QStringLiteral("error"))) {
      const QString error = root.value(QStringLiteral("error")).toString(
          root.value(QStringLiteral("message")).toString(QStringLiteral("Arattai send failed")));
      setError(error, false);
      return;
    }
    setError(QString(), true);
  });
}

} // namespace lazycoder::service
