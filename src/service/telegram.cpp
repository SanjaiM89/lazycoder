#include "service/telegram.h"

#include "core/paths.h"
#include "core/settings.h"

#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

namespace lazycoder::service {
namespace {

constexpr qint64 kPairingTtlMs = 10 * 60 * 1000;
const char *kTokenKey = "telegramBotToken";

QString telegramBase()
{
  QString value = QString::fromUtf8(qgetenv("LAZYCODER_TELEGRAM_API_URL")).trimmed();
  if (value.isEmpty()) value = QStringLiteral("https://api.telegram.org");
  while (value.endsWith(QLatin1Char('/'))) value.chop(1);
  return value;
}

int telegramPollMs(int fallback)
{
  bool ok = false;
  const int value = QString::fromUtf8(qgetenv("LAZYCODER_TELEGRAM_POLL_MS")).toInt(&ok);
  return ok && value >= 20 ? value : fallback;
}

QString apiUrl(const QString &token, const QString &method)
{
  return telegramBase() + QStringLiteral("/bot%1/%2").arg(token, method);
}

QJsonObject inlineKeyboard(const QJsonArray &rows)
{
  return QJsonObject{{QStringLiteral("inline_keyboard"), rows}};
}

} // namespace

TelegramConnector::TelegramConnector(ServiceStore *store, QObject *parent)
    : QObject(parent), store_(store), network_(new QNetworkAccessManager(this)),
      pollTimer_(new QTimer(this))
{
  pollTimer_->setSingleShot(true);
  connect(pollTimer_, &QTimer::timeout, this, &TelegramConnector::poll);
  const QString savedOffset = store_ ? store_->meta(scopedMeta(QStringLiteral("telegram_offset"))) : QString();
  offset_ = savedOffset.toLongLong();
}

void TelegramConnector::setAccountId(const QString &accountId)
{
  accountId_ = accountId.trimmed();
  offset_ = store_ ? store_->meta(scopedMeta(QStringLiteral("telegram_offset"))).toLongLong() : 0;
}

QString TelegramConnector::scopedMeta(const QString &base) const
{
  return accountId_.isEmpty() ? base : base + QLatin1Char('_') + accountId_;
}

QString TelegramConnector::token() const
{
  const QString key = accountId_.isEmpty() ? QString::fromLatin1(kTokenKey)
                                           : QString::fromLatin1(kTokenKey) + QLatin1Char('_') + accountId_;
  return SecretStore::get(key, paths::secretsFile());
}

void TelegramConnector::setToken(const QString &token)
{
  const QString key = accountId_.isEmpty() ? QString::fromLatin1(kTokenKey)
                                           : QString::fromLatin1(kTokenKey) + QLatin1Char('_') + accountId_;
  SecretStore::put(key, token.trimmed(), paths::secretsFile());
  if (token.trimmed().isEmpty()) stop();
  emit statusChanged();
}

QVector<QJsonObject> TelegramConnector::chats() const
{
  if (!store_) return {};
  if (accountId_.isEmpty()) return store_->telegramChats();
  const QJsonArray array = QJsonDocument::fromJson(
      store_->meta(scopedMeta(QStringLiteral("telegram_chats"))).toUtf8()).array();
  QVector<QJsonObject> out;
  for (const QJsonValue &value : array) {
    const QJsonObject row = value.toObject();
    if (!row.value(QStringLiteral("chat_id")).toString().isEmpty()) out.append(row);
  }
  return out;
}

bool TelegramConnector::addChat(const QString &chatId, const QString &label)
{
  if (!store_) return false;
  if (accountId_.isEmpty()) return store_->addTelegramChat(chatId, label);
  QJsonArray array;
  for (const QJsonObject &row : chats()) {
    if (row.value(QStringLiteral("chat_id")).toString() == chatId) continue;
    array.append(row);
  }
  array.append(QJsonObject{{QStringLiteral("chat_id"), chatId},
                           {QStringLiteral("label"), label},
                           {QStringLiteral("added_at"), double(QDateTime::currentMSecsSinceEpoch())}});
  store_->setMeta(scopedMeta(QStringLiteral("telegram_chats")),
                  QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact)));
  return true;
}

void TelegramConnector::clearConfig()
{
  setToken(QString());
  clearPairing();
  if (store_ && !accountId_.isEmpty())
    store_->setMeta(scopedMeta(QStringLiteral("telegram_chats")), QString());
  stop();
  emit statusChanged();
}

QString TelegramConnector::generatePairingCode()
{
  const int code = QRandomGenerator::global()->bounded(100000, 1000000);
  const QString text = QString::number(code);
  store_->setMeta(scopedMeta(QStringLiteral("telegram_pair_code")), text);
  store_->setMeta(scopedMeta(QStringLiteral("telegram_pair_expires")),
                  QString::number(QDateTime::currentMSecsSinceEpoch() + kPairingTtlMs));
  emit statusChanged();
  return text;
}

void TelegramConnector::clearPairing()
{
  if (!store_) return;
  store_->setMeta(scopedMeta(QStringLiteral("telegram_pair_code")), QString());
  store_->setMeta(scopedMeta(QStringLiteral("telegram_pair_expires")), QString());
  emit statusChanged();
}

bool TelegramConnector::pairWithCode(const QString &code, const QString &chatId, const QString &label)
{
  const QString expected = store_->meta(scopedMeta(QStringLiteral("telegram_pair_code")));
  const qint64 expires = store_->meta(scopedMeta(QStringLiteral("telegram_pair_expires"))).toLongLong();
  if (expected.isEmpty() || code.trimmed() != expected) return false;
  if (expires > 0 && QDateTime::currentMSecsSinceEpoch() > expires) {
    clearPairing();
    return false;
  }
  const bool ok = addChat(chatId, label);
  if (ok) clearPairing();
  return ok;
}

bool TelegramConnector::removeChat(const QString &chatId)
{
  if (!store_) return false;
  bool ok = false;
  if (accountId_.isEmpty()) {
    ok = store_->removeTelegramChat(chatId);
  } else {
    QJsonArray array;
    for (const QJsonObject &row : chats()) {
      if (row.value(QStringLiteral("chat_id")).toString() == chatId) {
        ok = true;
        continue;
      }
      array.append(row);
    }
    if (ok)
      store_->setMeta(scopedMeta(QStringLiteral("telegram_chats")),
                      QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact)));
  }
  emit statusChanged();
  return ok;
}

bool TelegramConnector::chatAllowed(const QString &chatId) const
{
  for (const QJsonObject &row : chats())
    if (row.value(QStringLiteral("chat_id")).toString() == chatId) return true;
  return false;
}

QJsonObject TelegramConnector::status() const
{
  QJsonArray chatsArray;
  for (const QJsonObject &row : chats()) chatsArray.append(row);
  const QString code = store_ ? store_->meta(scopedMeta(QStringLiteral("telegram_pair_code"))) : QString();
  const qint64 expires = store_ ? store_->meta(scopedMeta(QStringLiteral("telegram_pair_expires"))).toLongLong() : 0;
  const bool codeValid = !code.isEmpty() &&
                         (expires <= 0 || QDateTime::currentMSecsSinceEpoch() <= expires);
  return QJsonObject{{QStringLiteral("id"), accountId_},
                     {QStringLiteral("name"), displayName_},
                     {QStringLiteral("platform"), QStringLiteral("telegram")},
                     {QStringLiteral("configured"), configured()},
                     {QStringLiteral("polling"), polling_},
                     {QStringLiteral("chats"), chatsArray},
                     {QStringLiteral("pairing_code"), codeValid ? code : QString()},
                     {QStringLiteral("pairing_expires"), codeValid ? double(expires) : 0}};
}

void TelegramConnector::sendMessage(const QString &chatId, const QString &text,
                                    const QJsonArray &keyboard)
{
  const QString tok = token();
  if (tok.isEmpty() || chatId.isEmpty()) return;
  QJsonObject body{{QStringLiteral("chat_id"), chatId},
                   {QStringLiteral("text"), text.left(3900)},
                   {QStringLiteral("disable_web_page_preview"), true}};
  if (!keyboard.isEmpty()) body[QStringLiteral("reply_markup")] = inlineKeyboard(keyboard);
  QNetworkRequest request{QUrl(apiUrl(tok, QStringLiteral("sendMessage")))};
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
  QNetworkReply *reply = network_->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
  connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
}

void TelegramConnector::broadcast(const QString &text, const QJsonArray &keyboard)
{
  if (!configured()) return;
  for (const QJsonObject &row : chats())
    sendMessage(row.value(QStringLiteral("chat_id")).toString(), text, keyboard);
}

bool TelegramConnector::sendTestMessage(QString *error)
{
  if (!configured()) {
    if (error) *error = QStringLiteral("No Telegram bot token saved");
    return false;
  }
  if (chats().isEmpty()) {
    if (error) *error = QStringLiteral("No paired chats yet — pair with the code first");
    return false;
  }
  broadcast(QStringLiteral("LazyCoder service is connected."));
  return true;
}

void TelegramConnector::start()
{
  if (polling_) return;
  if (!configured()) {
    emit statusChanged();
    return;
  }
  polling_ = true;
  emit statusChanged();
  pollTimer_->start(telegramPollMs(100));
}

void TelegramConnector::stop()
{
  if (!polling_) return;
  polling_ = false;
  pollTimer_->stop();
  emit statusChanged();
}

void TelegramConnector::poll()
{
  if (!polling_ || !configured()) return;
  QUrl url(apiUrl(token(), QStringLiteral("getUpdates")));
  QUrlQuery query;
  query.addQueryItem(QStringLiteral("timeout"), QStringLiteral("20"));
  if (offset_ > 0) query.addQueryItem(QStringLiteral("offset"), QString::number(offset_));
  url.setQuery(query);
  QNetworkRequest request(url);
  request.setTransferTimeout(35000);
  QNetworkReply *reply = network_->get(request);
  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    const QByteArray data = reply->readAll();
    reply->deleteLater();
    onPollFinished(data);
  });
}

void TelegramConnector::onPollFinished(const QByteArray &data)
{
  if (!polling_) return;
  const QJsonObject root = QJsonDocument::fromJson(data).object();
  if (root.value(QStringLiteral("ok")).toBool()) {
    for (const QJsonValue &value : root.value(QStringLiteral("result")).toArray()) {
      const QJsonObject update = value.toObject();
      const qint64 id = qint64(update.value(QStringLiteral("update_id")).toDouble());
      if (id >= offset_) offset_ = id + 1;
      processUpdate(update);
    }
    if (offset_ > 0) store_->setMeta(scopedMeta(QStringLiteral("telegram_offset")), QString::number(offset_));
    pollTimer_->start(telegramPollMs(200));
  } else {
    pollTimer_->start(telegramPollMs(5000));
  }
}

QString TelegramConnector::handleMessage(const QString &chatId, const QString &text)
{
  const QString trimmed = text.trimmed();
  const QString command = trimmed.section(QLatin1Char(' '), 0, 0).toLower();
  const QString rest = trimmed.mid(command.length()).trimmed();
  if (command == QStringLiteral("/help") || command == QStringLiteral("/start")) {
    return QStringLiteral("/run <prompt> — start a task\n/status — recent tasks\n/stop — stop all tasks\n"
                          "/projects — known projects\n/pair <code> — link this chat");
  }
  if (command == QStringLiteral("/projects")) return onProjectsText ? onProjectsText() : QString();
  if (command == QStringLiteral("/status")) return onStatusText ? onStatusText() : QString();
  if (command == QStringLiteral("/stop")) return onStopAll ? onStopAll() : QString();
  if (command == QStringLiteral("/approve") || command == QStringLiteral("/deny")) {
    if (rest.isEmpty()) return QStringLiteral("Usage: %1 <approval-id>").arg(command);
    if (onApproval) onApproval(rest, command == QStringLiteral("/approve"), QStringLiteral("telegram"));
    return command == QStringLiteral("/approve") ? QStringLiteral("Approved.") : QStringLiteral("Denied.");
  }
  if (command == QStringLiteral("/pair")) {
    return pairWithCode(rest, chatId, chatId) ? QStringLiteral("Paired. Send /help for commands.")
                                              : QStringLiteral("That pairing code is not valid.");
  }
  QString prompt = rest;
  if (command == QStringLiteral("/run")) {
    if (prompt.isEmpty()) return QStringLiteral("Usage: /run <prompt>");
  } else if (trimmed.startsWith(QLatin1Char('/'))) {
    return QStringLiteral("Unknown command. Send /help.");
  } else {
    prompt = trimmed;
  }
  if (!onRunTask) return QStringLiteral("Task runner is unavailable.");
  // Optional leading project name: "/run app Fix the login test".
  QString project;
  const QString savedProject = store_->meta(QStringLiteral("last_project"));
  const QString first = prompt.section(QLatin1Char(' '), 0, 0);
  for (const QString &known : store_->knownProjects()) {
    if (first == known || first == QFileInfo(known).fileName()) {
      project = known;
      prompt = prompt.mid(first.length()).trimmed();
      break;
    }
  }
  if (project.isEmpty()) project = savedProject;
  if (prompt.isEmpty()) return QStringLiteral("Tell me what to do: /run <prompt>");
  const QJsonObject result = onRunTask(prompt, project, QStringLiteral("telegram"));
  if (!result.value(QStringLiteral("ok")).toBool())
    return QStringLiteral("Could not start: %1")
        .arg(result.value(QStringLiteral("error")).toString(QStringLiteral("unknown error")));
  const QJsonObject task = result.value(QStringLiteral("task")).toObject();
  return QStringLiteral("Task #%1 started.").arg(task.value(QStringLiteral("id")).toString().right(4));
}

void TelegramConnector::processUpdate(const QJsonObject &update)
{
  if (update.contains(QStringLiteral("callback_query"))) {
    handleCallback(update.value(QStringLiteral("callback_query")).toObject());
    return;
  }
  const QJsonObject message = update.value(QStringLiteral("message")).toObject();
  if (message.isEmpty()) return;
  const QJsonObject chat = message.value(QStringLiteral("chat")).toObject();
  const QString chatId = QString::number(qint64(chat.value(QStringLiteral("id")).toDouble()));
  const QString text = message.value(QStringLiteral("text")).toString();
  if (chatId.isEmpty() || text.isEmpty()) return;
  const QJsonObject from = message.value(QStringLiteral("from")).toObject();
  const QString label = from.value(QStringLiteral("username")).toString().isEmpty()
      ? from.value(QStringLiteral("first_name")).toString(chatId)
      : QStringLiteral("@") + from.value(QStringLiteral("username")).toString();
  if (!chatAllowed(chatId)) {
    // Unpaired accounts are ignored except for the one-time pairing command.
    if (text.trimmed().startsWith(QStringLiteral("/pair "))) {
      const bool ok = pairWithCode(text.trimmed().mid(6), chatId, label);
      if (ok) {
        sendMessage(chatId, QStringLiteral("Paired. Send /help for commands."));
        emit statusChanged();
      }
    }
    return;
  }
  const QString reply = handleMessage(chatId, text);
  if (!reply.isEmpty()) sendMessage(chatId, reply);
}

void TelegramConnector::handleCallback(const QJsonObject &callback)
{
  const QJsonObject message = callback.value(QStringLiteral("message")).toObject();
  const QJsonObject chat = message.value(QStringLiteral("chat")).toObject();
  const QString chatId = QString::number(qint64(chat.value(QStringLiteral("id")).toDouble()));
  if (!chatAllowed(chatId)) return;
  const QString data = callback.value(QStringLiteral("data")).toString();
  const int colon = data.indexOf(QLatin1Char(':'));
  if (colon <= 0) return;
  const QString action = data.left(colon);
  const QString id = data.mid(colon + 1);
  if ((action == QStringLiteral("approve") || action == QStringLiteral("deny")) && onApproval) {
    onApproval(id, action == QStringLiteral("approve"), QStringLiteral("telegram"));
    sendMessage(chatId, action == QStringLiteral("approve") ? QStringLiteral("Approved.")
                                                            : QStringLiteral("Denied."));
  }
}

} // namespace lazycoder::service
