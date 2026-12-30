#include "core/conversationstore.h"

#include "core/diff.h"
#include "core/logger.h"
#include "core/paths.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMutex>
#include <QMutexLocker>
#include <QSaveFile>
#include <QSet>
#include <QtConcurrent>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <limits>

namespace lazycoder {

namespace {
bool isSafeSessionId(const QString &id)
{
  if (id.isEmpty() || id == QLatin1String(".") || id == QLatin1String("..")) return false;
  return !id.contains(QLatin1Char('/')) && !id.contains(QLatin1Char('\\'))
      && !id.contains(QStringLiteral(".."));
}

QString changesSidecarPath(const QString &directory, const QString &sessionId)
{
  return directory + QStringLiteral("/changes/") + sessionId + QStringLiteral(".json");
}

QString storeBackupPath(const QString &directory)
{
  return directory + QStringLiteral("/conversations.json.bak");
}

QString corruptStorePath(const QString &directory)
{
  const qint64 stamp = QDateTime::currentMSecsSinceEpoch();
  QString path = directory + QStringLiteral("/conversations.corrupt-%1.json").arg(stamp);
  for (int n = 1; QFileInfo::exists(path); ++n)
    path = directory + QStringLiteral("/conversations.corrupt-%1-%2.json").arg(stamp).arg(n);
  return path;
}

bool parseStoreBytes(const QByteArray &bytes, QJsonDocument *document, QString *error)
{
  QJsonParseError parseError{};
  const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
  if (parseError.error != QJsonParseError::NoError) {
    if (error) *error = parseError.errorString();
    return false;
  }
  if (!doc.isObject()) {
    if (error) *error = QStringLiteral("store root is not an object");
    return false;
  }
  if (!doc.object().value(QStringLiteral("sessions")).isArray()) {
    if (error) *error = QStringLiteral("store has no sessions array");
    return false;
  }
  if (document) *document = doc;
  return true;
}

bool writeStoreBytesAtomically(const QString &path, const QByteArray &bytes, QString *error)
{
  QSaveFile out(path);
  if (!out.open(QIODevice::WriteOnly)) {
    if (error) *error = out.errorString();
    return false;
  }
  out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
  if (out.write(bytes) != bytes.size() || !out.commit()) {
    if (error) *error = out.errorString();
    return false;
  }
  return true;
}

void quarantineCorruptStore(const QString &directory, const QString &primaryPath)
{
  if (!QFileInfo::exists(primaryPath)) return;
  const QString quarantine = corruptStorePath(directory);
  if (QFile::rename(primaryPath, quarantine)) {
    logWarn(QStringLiteral("conversations.json: corrupt store preserved at ") + quarantine);
    return;
  }
  if (QFile::copy(primaryPath, quarantine)) {
    QFile::remove(primaryPath);
    logWarn(QStringLiteral("conversations.json: corrupt store preserved at ") + quarantine);
  } else {
    logWarn(QStringLiteral("conversations.json: could not quarantine corrupt store"));
  }
}

void refreshBackupFile(const QString &backupPath, const QByteArray &bytes)
{
  const QFileInfo backupInfo(backupPath);
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  const bool missing = !backupInfo.exists() || backupInfo.size() <= 0;
  const bool stale = backupInfo.exists()
      && (now - backupInfo.lastModified().toMSecsSinceEpoch()) > 60 * 1000;
  if (!missing && !stale) return;
  QString error;
  if (!writeStoreBytesAtomically(backupPath, bytes, &error))
    logWarn(QStringLiteral("backup save failed for ") + backupPath + QStringLiteral(": ") + error);
}

void refreshStoreBackup(const QString &directory, const QByteArray &bytes)
{
  refreshBackupFile(storeBackupPath(directory), bytes);
}

bool parseChangeArray(const QByteArray &bytes, QVector<Change> *out)
{
  const QJsonDocument doc = QJsonDocument::fromJson(bytes);
  if (!doc.isArray()) return false;
  QVector<Change> changes;
  for (const QJsonValue &cv : doc.array()) {
    if (cv.isObject()) changes.append(Change::fromJson(cv.toObject()));
  }
  if (out) *out = changes;
  return true;
}

void appendMergedPart(QJsonArray &parts, const QString &type, const QString &delta)
{
  if (delta.isEmpty()) return;
  if (!parts.isEmpty()
      && parts.last().toObject().value(QStringLiteral("type")).toString() == type) {
    QJsonObject part = parts.last().toObject();
    part[QStringLiteral("text")] = part.value(QStringLiteral("text")).toString() + delta;
    parts[parts.size() - 1] = part;
  } else {
    parts.append(QJsonObject{{QStringLiteral("type"), type}, {QStringLiteral("text"), delta}});
  }
}
} // namespace

void appendMessageTextPart(QJsonArray &parts, const QString &delta)
{
  appendMergedPart(parts, QStringLiteral("text"), delta);
}

void appendMessageReasoningPart(QJsonArray &parts, const QString &delta)
{
  appendMergedPart(parts, QStringLiteral("reasoning"), delta);
}

void appendMessageToolPart(QJsonArray &parts, const QString &toolId)
{
  parts.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("tool")},
                           {QStringLiteral("id"), toolId}});
}

void appendMessageRetryPart(QJsonArray &parts, int attempt, const QString &message, qint64 delayMs)
{
  QJsonObject part{{QStringLiteral("type"), QStringLiteral("retry")},
                   {QStringLiteral("attempt"), double(attempt)},
                   {QStringLiteral("message"), message}};
  if (delayMs > 0) part[QStringLiteral("delayMs")] = double(delayMs);
  parts.append(part);
}

namespace {

constexpr int kMaxSessions = 200;
constexpr int kMaxMessages = 1000;
constexpr int kMaxTitle = 60;

qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }
QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

QString titleFrom(const QString &content)
{
  const QString clean = content.simplified();
  return clean.left(kMaxTitle);
}

} // namespace

// ----------------------------------------------------------------- ToolCall
QJsonObject ToolCall::toJson() const
{
  QJsonObject obj = extra;
  obj[QStringLiteral("id")] = id;
  obj[QStringLiteral("name")] = name;
  obj[QStringLiteral("input")] = input;
  obj[QStringLiteral("output")] = output;
  obj[QStringLiteral("status")] = status;
  if (startedAt) obj[QStringLiteral("startedAt")] = double(startedAt);
  if (finishedAt) obj[QStringLiteral("finishedAt")] = double(finishedAt);
  return obj;
}

ToolCall ToolCall::fromJson(const QJsonObject &obj)
{
  ToolCall call;
  call.extra = obj;
  call.id = obj.value(QStringLiteral("id")).toString();
  call.name = obj.value(QStringLiteral("name")).toString();
  call.input = obj.value(QStringLiteral("input")).toObject();
  call.output = obj.value(QStringLiteral("output")).toString();
  call.status = obj.value(QStringLiteral("status")).toString(QStringLiteral("running"));
  call.startedAt = qint64(obj.value(QStringLiteral("startedAt")).toDouble());
  call.finishedAt = qint64(obj.value(QStringLiteral("finishedAt")).toDouble());
  call.extra.remove(QStringLiteral("id"));
  call.extra.remove(QStringLiteral("name"));
  call.extra.remove(QStringLiteral("input"));
  call.extra.remove(QStringLiteral("output"));
  call.extra.remove(QStringLiteral("status"));
  call.extra.remove(QStringLiteral("startedAt"));
  call.extra.remove(QStringLiteral("finishedAt"));
  return call;
}

// ------------------------------------------------------------------ Message
QJsonObject Message::toJson() const
{
  QJsonObject obj = extra;
  obj[QStringLiteral("id")] = id;
  obj[QStringLiteral("role")] = role;
  obj[QStringLiteral("content")] = content;
  obj[QStringLiteral("createdAt")] = double(createdAt);
  if (!reasoning.isEmpty()) obj[QStringLiteral("reasoning")] = reasoning;
  if (streaming) obj[QStringLiteral("streaming")] = true;
  if (canContinue) obj[QStringLiteral("canContinue")] = true;
  if (!error.isEmpty()) obj[QStringLiteral("error")] = error;
  if (!toolCalls.isEmpty()) {
    QJsonArray calls;
    for (const ToolCall &call : toolCalls) calls.append(call.toJson());
    obj[QStringLiteral("toolCalls")] = calls;
  }
  if (!parts.isEmpty()) obj[QStringLiteral("parts")] = parts;
  if (!attachments.isEmpty()) obj[QStringLiteral("attachments")] = attachments;
  if (!usage.isEmpty()) obj[QStringLiteral("usage")] = usage;
  return obj;
}

Message Message::fromJson(const QJsonObject &obj)
{
  Message message;
  message.extra = obj;
  message.id = obj.value(QStringLiteral("id")).toString();
  message.role = obj.value(QStringLiteral("role")).toString();
  message.content = obj.value(QStringLiteral("content")).toString();
  message.reasoning = obj.value(QStringLiteral("reasoning")).toString();
  message.createdAt = qint64(obj.value(QStringLiteral("createdAt")).toDouble());
  message.streaming = obj.value(QStringLiteral("streaming")).toBool();
  message.canContinue = obj.value(QStringLiteral("canContinue")).toBool();
  message.error = obj.value(QStringLiteral("error")).toString();
  message.parts = obj.value(QStringLiteral("parts")).toArray();
  message.attachments = obj.value(QStringLiteral("attachments")).toArray();
  message.usage = obj.value(QStringLiteral("usage")).toObject();
  for (const QJsonValue &value : obj.value(QStringLiteral("toolCalls")).toArray()) {
    if (value.isObject()) message.toolCalls.append(ToolCall::fromJson(value.toObject()));
  }
  for (const char *key : {"id", "role", "content", "reasoning", "createdAt", "streaming",
                         "canContinue", "error", "toolCalls", "attachments", "usage", "parts"}) {
    message.extra.remove(QLatin1String(key));
  }
  if (message.id.isEmpty()) message.id = uuid();
  return message;
}

// ------------------------------------------------------------------- Change
QJsonObject Change::toJson() const
{
  QJsonObject obj = extra;
  obj[QStringLiteral("id")] = id;
  obj[QStringLiteral("path")] = path;
  obj[QStringLiteral("before")] = before;
  obj[QStringLiteral("after")] = after;
  obj[QStringLiteral("at")] = double(at);
  if (reverted) obj[QStringLiteral("reverted")] = true;
  return obj;
}

Change Change::fromJson(const QJsonObject &obj)
{
  Change change;
  change.extra = obj;
  change.id = obj.value(QStringLiteral("id")).toString();
  change.path = obj.value(QStringLiteral("path")).toString();
  change.before = obj.value(QStringLiteral("before")).toString();
  change.after = obj.value(QStringLiteral("after")).toString();
  change.at = qint64(obj.value(QStringLiteral("at")).toDouble());
  change.reverted = obj.value(QStringLiteral("reverted")).toBool();
  for (const char *key : {"id", "path", "before", "after", "at", "reverted"}) {
    change.extra.remove(QLatin1String(key));
  }
  return change;
}

// --------------------------------------------------------------------- Goal
QJsonObject Goal::toJson() const
{
  return QJsonObject{
      {QStringLiteral("id"), id},
      {QStringLiteral("revision"), revision},
      {QStringLiteral("objective"), objective},
      {QStringLiteral("phase"), phase},
      {QStringLiteral("blockedCode"), blockedCode},
      {QStringLiteral("blockedReason"), blockedReason.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(blockedReason)},
      {QStringLiteral("completionSummary"), completionSummary},
      {QStringLiteral("maxRounds"), maxRounds},
      {QStringLiteral("roundsStarted"), roundsStarted},
      {QStringLiteral("createdAt"), double(createdAt)},
      {QStringLiteral("updatedAt"), double(updatedAt)},
  };
}

Goal Goal::fromJson(const QJsonObject &obj)
{
  Goal goal;
  goal.id = obj.value(QStringLiteral("id")).toString(uuid());
  goal.revision = qMax(1, obj.value(QStringLiteral("revision")).toInt(1));
  goal.blockedCode = obj.value(QStringLiteral("blockedCode")).toString();
  goal.objective = obj.value(QStringLiteral("objective")).toString().left(4000);
  const QString phase = obj.value(QStringLiteral("phase")).toString();
  goal.phase = (phase == QStringLiteral("paused") || phase == QStringLiteral("blocked")
                || phase == QStringLiteral("complete") || phase == QStringLiteral("waiting"))
                   ? phase
                   : QStringLiteral("active");
  goal.blockedReason = obj.value(QStringLiteral("blockedReason")).toString();
  goal.completionSummary = obj.value(QStringLiteral("completionSummary")).toString();
  goal.maxRounds = qBound(1, obj.value(QStringLiteral("maxRounds")).toInt(8), 100000);
  goal.roundsStarted = qMax(0, obj.value(QStringLiteral("roundsStarted")).toInt());
  goal.createdAt = qint64(obj.value(QStringLiteral("createdAt")).toDouble());
  goal.updatedAt = qint64(obj.value(QStringLiteral("updatedAt")).toDouble());
  return goal;
}

// ------------------------------------------------------------------ Session
QJsonObject Session::toJson() const
{
  QJsonObject obj = extra;
  obj[QStringLiteral("id")] = id;
  obj[QStringLiteral("title")] = title;
  obj[QStringLiteral("workspace")] = workspace.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(workspace);
  obj[QStringLiteral("mode")] = mode;
  obj[QStringLiteral("model")] = model;
  obj[QStringLiteral("createdAt")] = double(createdAt);
  obj[QStringLiteral("updatedAt")] = double(updatedAt);
  obj[QStringLiteral("pinned")] = pinned;
  obj[QStringLiteral("archived")] = archived;
  obj[QStringLiteral("draft")] = draft;
  obj[QStringLiteral("attachments")] = attachments;
  QJsonArray messageArray;
  for (const Message &message : messages) messageArray.append(message.toJson());
  obj[QStringLiteral("messages")] = messageArray;
  QJsonArray changeArray;
  for (const Change &change : changes) changeArray.append(change.toJson());
  obj[QStringLiteral("changes")] = changeArray;
  obj[QStringLiteral("goal")] = hasGoal ? QJsonValue(goal.toJson()) : QJsonValue(QJsonValue::Null);
  return obj;
}

Session Session::fromJson(const QJsonObject &obj)
{
  Session session;
  session.extra = obj;
  session.id = obj.value(QStringLiteral("id")).toString(uuid());
  session.title = obj.value(QStringLiteral("title")).toString(QStringLiteral("New task")).left(kMaxTitle);
  if (session.title.isEmpty()) session.title = QStringLiteral("New task");
  session.workspace = obj.value(QStringLiteral("workspace")).toString();
  {
    const QString mode = obj.value(QStringLiteral("mode")).toString();
    session.mode = (mode == QStringLiteral("plan") || mode == QStringLiteral("ask")
                    || mode == QStringLiteral("debug"))
        ? mode : QStringLiteral("agent");
  }
  session.model = obj.value(QStringLiteral("model")).toString();
  session.createdAt = qint64(obj.value(QStringLiteral("createdAt")).toDouble());
  session.updatedAt = qint64(obj.value(QStringLiteral("updatedAt")).toDouble());
  session.pinned = obj.value(QStringLiteral("pinned")).toBool();
  session.archived = obj.value(QStringLiteral("archived")).toBool();
  session.draft = obj.value(QStringLiteral("draft")).toString();
  session.attachments = obj.value(QStringLiteral("attachments")).toArray();
  for (const QJsonValue &value : obj.value(QStringLiteral("messages")).toArray()) {
    if (value.isObject()) session.messages.append(Message::fromJson(value.toObject()));
  }
  for (const QJsonValue &value : obj.value(QStringLiteral("changes")).toArray()) {
    if (value.isObject()) session.changes.append(Change::fromJson(value.toObject()));
  }
  const QJsonValue goalValue = obj.value(QStringLiteral("goal"));
  if (goalValue.isObject()) {
    session.goal = Goal::fromJson(goalValue.toObject());
    session.hasGoal = true;
  }
  for (const char *key : {"id", "title", "workspace", "mode", "model", "createdAt", "updatedAt",
                         "pinned", "archived", "draft", "attachments", "messages", "changes", "goal"}) {
    session.extra.remove(QLatin1String(key));
  }
  if (!session.createdAt) session.createdAt = nowMs();
  if (!session.updatedAt) session.updatedAt = session.createdAt;

  // Repair turns interrupted by an unclean shutdown: a streaming assistant
  // message becomes continuable, and running tool calls become failed.
  for (Message &message : session.messages) {
    if (!message.isAssistant()) continue;
    if (message.streaming) {
      message.streaming = false;
      if (message.error.isEmpty()) message.error = QStringLiteral("Interrupted when the application closed.");
      message.canContinue = true;
    }
    for (ToolCall &call : message.toolCalls) {
      if (call.status == QStringLiteral("running")) {
        call.status = QStringLiteral("failed");
        if (call.output.isEmpty()) {
          // DSH repair semantics: read-only calls may have run harmlessly;
          // mutating calls have unknown outcome - verify before retrying.
          static const QSet<QString> readOnlyTools{
              QStringLiteral("read_file"), QStringLiteral("read"), QStringLiteral("list_files"),
              QStringLiteral("list_directory"), QStringLiteral("glob_files"), QStringLiteral("glob"),
              QStringLiteral("search_files"), QStringLiteral("grep")};
          call.output = readOnlyTools.contains(call.name)
              ? QStringLiteral("Tool call was interrupted when the application closed. "
                               "It only read data, so it is safe to retry.")
              : QStringLiteral("Tool outcome unknown: the application closed while this call may "
                               "have run. Verify the current state before retrying side effects.");
        }
        if (!call.finishedAt) call.finishedAt = nowMs();
      }
    }
  }
  return session;
}

QString Session::displayWorkspace() const
{
  if (workspace.isEmpty()) return QStringLiteral("No project");
  return QFileInfo(workspace).fileName();
}

// -------------------------------------------------------------------- Store
ConversationStore::ConversationStore(QString directory) : directory_(std::move(directory))
{
  saveTimer_ = new QTimer;
  saveTimer_->setSingleShot(true);
  saveTimer_->setInterval(400);
  QObject::connect(saveTimer_, &QTimer::timeout, [this] { flushAsync(); });
  QObject::connect(&saveWatcher_, &QFutureWatcher<void>::finished, &saveWatcher_, [this] {
    if (!saveInFlight_) return; // stale finished signal after synchronous save()
    saveInFlight_ = false;
    if (saveAgain_) {
      saveAgain_ = false;
      flushAsync();
    }
  });
  load();
}

ConversationStore::~ConversationStore()
{
  if (saveTimer_) saveTimer_->stop();
  QObject::disconnect(&saveWatcher_, &QFutureWatcher<void>::finished, &saveWatcher_, nullptr);
  if (saveInFlight_) saveFuture_.waitForFinished();
  if (savePending_ || saveAgain_) save();
  delete saveTimer_;
}

void ConversationStore::saveSoon()
{
  savePending_ = true;
  if (saveTimer_) saveTimer_->start();
}

void ConversationStore::flushAsync()
{
  savePending_ = false;
  if (saveInFlight_) {
    saveAgain_ = true;
    return;
  }
  saveInFlight_ = true;
  saveAgain_ = false;
  // Refcounted snapshot: copying the session vector is pointer copies,
  // while toJson+write (the expensive part) runs on a worker thread.
  // Qt implicit sharing detaches on mutation, so the snapshot is stable.
  const QVector<Session> snapshot = sessions_;
  const QString directory = directory_;
  saveFuture_ = QtConcurrent::run([directory, snapshot] { writeStoreFile(directory, snapshot); });
  saveWatcher_.setFuture(saveFuture_);
}

void ConversationStore::load()
{
  sessions_.clear();
  const QString primaryPath = directory_ + QStringLiteral("/conversations.json");
  const QString backupPath = storeBackupPath(directory_);
  QJsonDocument doc;
  const bool hadPrimary = QFileInfo::exists(primaryPath);
  bool primaryValid = false;
  QString primaryError;
  if (hadPrimary) {
    QFile handle(primaryPath);
    if (handle.open(QIODevice::ReadOnly)) {
      const QByteArray bytes = handle.readAll();
      primaryValid = parseStoreBytes(bytes, &doc, &primaryError);
      if (primaryValid) {
        bool backupValid = false;
        QFile backup(backupPath);
        if (backup.open(QIODevice::ReadOnly))
          backupValid = parseStoreBytes(backup.readAll(), nullptr, nullptr);
        if (!backupValid) {
          QString error;
          if (!writeStoreBytesAtomically(backupPath, bytes, &error))
            logWarn(QStringLiteral("conversations.json: backup repair failed: ") + error);
        }
      }
    } else {
      primaryError = handle.errorString();
    }
  }
  if (!primaryValid) {
    if (hadPrimary)
      logWarn(QStringLiteral("conversations.json: unreadable store: ") + primaryError);
    QByteArray backupBytes;
    QJsonDocument backupDoc;
    bool backupValid = false;
    QFile backup(backupPath);
    if (backup.open(QIODevice::ReadOnly)) {
      backupBytes = backup.readAll();
      backupValid = parseStoreBytes(backupBytes, &backupDoc, nullptr);
    }
    if (backupValid) {
      if (hadPrimary) quarantineCorruptStore(directory_, primaryPath);
      QString restoreError;
      if (!writeStoreBytesAtomically(primaryPath, backupBytes, &restoreError))
        logWarn(QStringLiteral("conversations.json: could not restore backup: ") + restoreError);
      else
        logInfo(QStringLiteral("conversations.json: recovered from backup"));
      doc = backupDoc;
    } else {
      if (hadPrimary) quarantineCorruptStore(directory_, primaryPath);
      if (hadPrimary || QFileInfo::exists(backupPath))
        logWarn(QStringLiteral("conversations.json: no valid backup available; starting with an empty store"));
      return;
    }
  }
  for (const QJsonValue &value : doc.object().value(QStringLiteral("sessions")).toArray()) {
    if (!value.isObject()) continue;
    // Bound startup work/memory against a bloated or crafted store file:
    // the runtime caps are enforced in create()/append(), mirror them here.
    if (sessions_.size() >= kMaxSessions) break;
    Session session = Session::fromJson(value.toObject());
    const bool useSidecar = session.extra.take(QStringLiteral("changesSidecar")).toBool();
    if (useSidecar && isSafeSessionId(session.id)) {
      const QString sidecarPath = changesSidecarPath(directory_, session.id);
      bool sidecarValid = false;
      QFile sidecar(sidecarPath);
      if (sidecar.open(QIODevice::ReadOnly)) {
        QVector<Change> loadedChanges;
        sidecarValid = parseChangeArray(sidecar.readAll(), &loadedChanges);
        if (sidecarValid) session.changes = loadedChanges;
      }
      if (!sidecarValid) {
        QFile backup(sidecarPath + QStringLiteral(".bak"));
        QByteArray backupBytes;
        QVector<Change> recoveredChanges;
        if (backup.open(QIODevice::ReadOnly)) {
          backupBytes = backup.readAll();
          if (parseChangeArray(backupBytes, &recoveredChanges)) {
            session.changes = recoveredChanges;
            QString error;
            if (writeStoreBytesAtomically(sidecarPath, backupBytes, &error))
              logInfo(QStringLiteral("changes sidecar recovered from backup for ") + session.id);
            else
              logWarn(QStringLiteral("changes sidecar restore failed for ") + session.id + QStringLiteral(": ") + error);
          }
        }
      }
    }
    if (session.messages.size() > kMaxMessages)
      session.messages = trimmed(session.messages, kMaxMessages);
    if (session.changes.size() > 200)
      session.changes = session.changes.mid(session.changes.size() - 200);
    qint64 contentChars = 0;
    for (const Change &c : session.changes)
      contentChars += c.before.size() + c.after.size();
    while (session.changes.size() > 1 && contentChars > 8000000) {
      const Change &oldest = session.changes.first();
      contentChars -= oldest.before.size() + oldest.after.size();
      session.changes.removeFirst();
    }
    // Slim duplicated before/after snapshots from message.extra["changes"]
    // (authoritative copies stay in session.changes[]) while preserving diff stats.
    for (Message &msg : session.messages) {
      if (!msg.extra.contains(QStringLiteral("changes"))) continue;
      QJsonArray arr = msg.extra.value(QStringLiteral("changes")).toArray();
      bool changed = false;
      for (int i = 0; i < arr.size(); ++i) {
        if (!arr[i].isObject()) continue;
        QJsonObject obj = arr[i].toObject();
        if (obj.contains(QStringLiteral("before")) || obj.contains(QStringLiteral("after"))) {
          if (!obj.contains(QStringLiteral("additions")) && !obj.contains(QStringLiteral("deletions"))) {
            const QPair<int, int> stats = diffStats(obj.value(QStringLiteral("before")).toString(),
                                                    obj.value(QStringLiteral("after")).toString());
            obj[QStringLiteral("additions")] = stats.first;
            obj[QStringLiteral("deletions")] = stats.second;
          }
          obj.remove(QStringLiteral("before"));
          obj.remove(QStringLiteral("after"));
          arr[i] = obj;
          changed = true;
        }
      }
      if (changed) msg.extra[QStringLiteral("changes")] = arr;
    }
    // Strip heavy duplicated changes/attachments from compaction undo archives.
    const auto stripArchive = [](QJsonObject &archive) {
      for (const QString &listKey : {QStringLiteral("messages"), QStringLiteral("keepMessages")}) {
        if (!archive.contains(listKey)) continue;
        QJsonArray msgs = archive.value(listKey).toArray();
        for (int i = 0; i < msgs.size(); ++i) {
          if (!msgs[i].isObject()) continue;
          QJsonObject m = msgs[i].toObject();
          m.remove(QStringLiteral("changes"));
          m.remove(QStringLiteral("attachments"));
          msgs[i] = m;
        }
        archive[listKey] = msgs;
      }
    };
    if (session.extra.contains(QStringLiteral("compactedArchive"))) {
      QJsonObject archive = session.extra.value(QStringLiteral("compactedArchive")).toObject();
      stripArchive(archive);
      session.extra[QStringLiteral("compactedArchive")] = archive;
    }
    if (session.extra.contains(QStringLiteral("compactionArchiveStack"))) {
      QJsonArray stack = session.extra.value(QStringLiteral("compactionArchiveStack")).toArray();
      for (int i = 0; i < stack.size(); ++i) {
        if (!stack[i].isObject()) continue;
        QJsonObject archive = stack[i].toObject();
        stripArchive(archive);
        stack[i] = archive;
      }
      session.extra[QStringLiteral("compactionArchiveStack")] = stack;
    }
    sessions_.append(std::move(session));
  }
}

void ConversationStore::writeStoreFile(const QString &directory, const QVector<Session> &snapshot)
{
  // Serialize concurrent saves (e.g. a stale finished() signal letting a new
  // flushAsync() overlap with synchronous save()).
  static QMutex writeMutex;
  QMutexLocker lock(&writeMutex);
  static QHash<QString, QByteArray> sidecarHashes;
  QDir().mkpath(directory);
  QJsonArray array;
  for (const Session &session : snapshot) {
    QJsonObject obj = session.toJson();
    if (isSafeSessionId(session.id)) {
      const QString sidecarPath = changesSidecarPath(directory, session.id);
      if (!session.changes.isEmpty()) {
        const QByteArray changeBytes =
            QJsonDocument(obj.value(QStringLiteral("changes")).toArray()).toJson(QJsonDocument::Compact);
        const QByteArray hash = QCryptographicHash::hash(changeBytes, QCryptographicHash::Sha256);
        if (sidecarHashes.value(sidecarPath) != hash || !QFileInfo::exists(sidecarPath)) {
          QDir().mkpath(directory + QStringLiteral("/changes"));
          QSaveFile sc(sidecarPath);
          if (sc.open(QIODevice::WriteOnly)) {
            sc.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
            if (sc.write(changeBytes) == changeBytes.size() && sc.commit()) {
              sidecarHashes.insert(sidecarPath, hash);
              refreshBackupFile(sidecarPath + QStringLiteral(".bak"), changeBytes);
              obj[QStringLiteral("changes")] = QJsonArray();
              obj[QStringLiteral("changesSidecar")] = true;
            } else {
              logWarn(QStringLiteral("changes sidecar save failed for ") + session.id + QStringLiteral(": ") + sc.errorString());
            }
          } else {
            logWarn(QStringLiteral("changes sidecar open failed for ") + session.id + QStringLiteral(": ") + sc.errorString());
          }
        } else {
          obj[QStringLiteral("changes")] = QJsonArray();
          obj[QStringLiteral("changesSidecar")] = true;
        }
      } else {
        if (QFileInfo::exists(sidecarPath)) QFile::remove(sidecarPath);
        if (QFileInfo::exists(sidecarPath + QStringLiteral(".bak")))
          QFile::remove(sidecarPath + QStringLiteral(".bak"));
        sidecarHashes.remove(sidecarPath);
        obj.remove(QStringLiteral("changesSidecar"));
      }
    }
    array.append(obj);
  }
  const QJsonObject root{{QStringLiteral("sessions"), array}};

  const QString file = directory + QStringLiteral("/conversations.json");
  QSaveFile out(file);
  if (!out.open(QIODevice::WriteOnly)) {
    logWarn(QStringLiteral("conversations.json: cannot open for save: ") + out.errorString());
    return;
  }
  out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner); // transcripts stay private
  // Compact (not Indented): this file is rewritten on every coalesced
  // flush; indentation only bloats long-running stores.
  const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
  if (out.write(bytes) != bytes.size() || !out.commit()) {
    logWarn(QStringLiteral("conversations.json: save failed: ") + out.errorString());
  } else {
    refreshStoreBackup(directory, bytes);
  }
}

void ConversationStore::save()
{
  if (saveTimer_) saveTimer_->stop();
  savePending_ = false;
  saveAgain_ = false;
  if (saveInFlight_) {
    saveWatcher_.blockSignals(true);
    saveFuture_.waitForFinished();
    saveWatcher_.blockSignals(false);
    saveInFlight_ = false;
  }
  writeStoreFile(directory_, sessions_);
}

int ConversationStore::indexOf(const QString &id) const
{
  for (int i = 0; i < sessions_.size(); ++i) {
    if (sessions_[i].id == id) return i;
  }
  return -1;
}

Session *ConversationStore::find(const QString &id)
{
  const int index = indexOf(id);
  return index < 0 ? nullptr : &sessions_[index];
}

const Session *ConversationStore::find(const QString &id) const
{
  const int index = indexOf(id);
  return index < 0 ? nullptr : &sessions_[index];
}

Session &ConversationStore::create(const QString &title, const QString &workspace,
                                   const QString &mode, const QString &model)
{
  const qint64 now = nowMs();
  Session session;
  session.id = uuid();
  session.title = title.isEmpty() ? QStringLiteral("New task") : title.left(kMaxTitle);
  session.workspace = workspace;
  session.mode = (mode == QStringLiteral("plan") || mode == QStringLiteral("ask")
                  || mode == QStringLiteral("debug"))
      ? mode : QStringLiteral("agent");
  session.model = model;
  session.createdAt = now;
  session.updatedAt = now;
  sessions_.prepend(session);

  if (sessions_.size() > kMaxSessions) {
    int oldest = -1;
    for (int i = 0; i < sessions_.size(); ++i) {
      if (sessions_[i].pinned) continue;
      if (sessions_[i].id == session.id) continue; // never evict the new session
      if (oldest < 0 || sessions_[i].updatedAt < sessions_[oldest].updatedAt) oldest = i;
    }
    if (oldest >= 0) {
      evictedIds_.append(sessions_[oldest].id);
      sessions_.remove(oldest);
    }
    if (sessions_.size() > kMaxSessions) {
      // All remaining sessions are pinned: drop from the tail (newest-first
      // order keeps the new session at the front, out of reach).
      while (sessions_.size() > kMaxSessions) {
        evictedIds_.append(sessions_.last().id);
        sessions_.removeLast();
      }
    }
  }
  saveSoon();
  const int createdIndex = indexOf(session.id);
  return createdIndex >= 0 ? sessions_[createdIndex] : sessions_.first();
}

void ConversationStore::remove(const QString &id)
{
  const int index = indexOf(id);
  if (index < 0) return;
  sessions_.remove(index);
  if (isSafeSessionId(id)) {
    QFile::remove(changesSidecarPath(directory_, id));
  }
  saveSoon();
}

Session *ConversationStore::forkSession(const QString &sessionId)
{
  Session *source = find(sessionId);
  if (!source) return nullptr;
  // Copy everything needed by value first: create() prepends to the
  // sessions vector, which may invalidate `source`.
  const QString title = source->title;
  const QString workspace = source->workspace;
  const QString mode = source->mode;
  const QString model = source->model;
  const Goal goal = source->goal;
  const bool hasGoal = source->hasGoal;
  QJsonObject extra = source->extra;
  int cut = -1;
  for (int i = 0; i < source->messages.size(); ++i) {
    const Message &message = source->messages[i];
    if (message.isAssistant() && !message.streaming && !message.canContinue) cut = i;
  }
  QVector<Message> messages = source->messages.mid(0, cut + 1);
  for (Message &message : messages) {
    message.streaming = false;
    message.canContinue = false;
  }
  const qint64 changeBoundary =
      (cut + 1 < source->messages.size()) ? source->messages.at(cut + 1).createdAt
                                          : std::numeric_limits<qint64>::max();
  QVector<Change> changes;
  for (const Change &change : source->changes) {
    if (change.at < changeBoundary) changes.append(change);
  }

  Session &fork = create(title + QStringLiteral(" (fork)"), workspace, mode, model);
  fork.mode = mode; // create() only distinguishes ask/agent
  fork.messages = messages;
  fork.changes = changes;
  fork.goal = goal;
  fork.hasGoal = hasGoal;
  // Fresh engine session and no compaction archive (see header note).
  static const QStringList droppedExtra{
      QStringLiteral("claudeSessionId"), QStringLiteral("opencodeSessionId"),
      QStringLiteral("antigravitySessionId"), QStringLiteral("opencodeAcpSessionId"),
      QStringLiteral("antigravityAcpSessionId"),
      QStringLiteral("compactedArchive"), QStringLiteral("compactionArchiveStack")};
  for (const QString &field : droppedExtra) extra.remove(field);
  extra[QStringLiteral("forkedFrom")] = sessionId;
  extra[QStringLiteral("forkBoundaryMessages")] = cut + 1;
  fork.extra = extra;
  saveSoon();
  return &fork;
}

Message *ConversationStore::append(const QString &sessionId, const Message &message)
{
  Session *session = find(sessionId);
  if (!session) return nullptr;
  Message stored = message;
  if (stored.id.isEmpty()) stored.id = uuid();
  if (!stored.createdAt) stored.createdAt = nowMs();
  session->messages.append(stored);
  session->messages = trimmed(session->messages, kMaxMessages);
  session->updatedAt = nowMs();
  if (stored.isUser()
      && (session->title == QStringLiteral("New task") || session->title == QStringLiteral("New chat"))) {
    const QString title = titleFrom(stored.content);
    if (!title.isEmpty()) session->title = title;
  }
  saveSoon();
  return findMessage(sessionId, stored.id);
}

Message *ConversationStore::findMessage(const QString &sessionId, const QString &messageId)
{
  Session *session = find(sessionId);
  if (!session) return nullptr;
  for (Message &message : session->messages) {
    if (message.id == messageId) return &message;
  }
  return nullptr;
}

void ConversationStore::updateMessage(const QString &sessionId, const QString &messageId,
                                      const Message &message)
{
  Message *target = findMessage(sessionId, messageId);
  if (!target) return;
  *target = message;
  if (Session *session = find(sessionId)) session->updatedAt = nowMs();
  saveSoon();
}

Change ConversationStore::addChange(const QString &sessionId, const QString &path,
                                    const QString &before, const QString &after, const QJsonObject &extra)
{
  Session *session = find(sessionId);
  if (!session) return {};
  for (const Change &existing : session->changes) {
    if (existing.path == path && !existing.reverted && existing.before == before && existing.after == after) {
      return existing;
    }
  }
  session->changes.erase(std::remove_if(session->changes.begin(), session->changes.end(),
                                       [&](const Change &c) { return c.path == path; }),
                         session->changes.end());
  Change change;
  change.extra = extra;
  change.id = uuid();
  change.path = path;
  change.before = before;
  change.after = after;
  change.at = nowMs();
  session->changes.append(change);
  // Bound stored change history: before/after hold full file contents,
  // so long sessions editing many files would grow without limit.
  while (session->changes.size() > 200)
    session->changes.removeFirst();
  qint64 contentChars = 0;
  for (const Change &c : session->changes)
    contentChars += c.before.size() + c.after.size();
  while (session->changes.size() > 1 && contentChars > 8000000) {
    const Change &oldest = session->changes.first();
    contentChars -= oldest.before.size() + oldest.after.size();
    session->changes.removeFirst();
  }
  session->updatedAt = nowMs();
  saveSoon();
  return change;
}

namespace {
// Restores one change's before-state on disk. Files the change created
// (extra.created) are removed — writing the empty before-content would
// strand an empty file. Returns false only on a real I/O failure.
// Resolves a recorded change path inside the session workspace (or the
// current directory for workspace-less sessions). Refuses symlink final
// components and anything escaping the canonical base, so a crafted or
// imported change record cannot make Undo write/delete arbitrary files.
bool containedRestoreTarget(const Session &session, const QString &rawPath, QString *out)
{
  const QString base = !session.workspace.isEmpty() ? session.workspace : QDir::currentPath();
  QString target = rawPath;
  if (QFileInfo(target).isRelative()) target = base + QLatin1Char('/') + target;
  const QString clean = QDir::cleanPath(target);
  if (QFileInfo(clean).isSymLink()) return false;
  const QString canonBase = QFileInfo(base).canonicalFilePath();
  const QString canonParent = QFileInfo(QFileInfo(clean).absolutePath()).canonicalFilePath();
  if (canonBase.isEmpty() || canonParent.isEmpty()) return false;
  const QString canonTarget = canonParent + QLatin1Char('/') + QFileInfo(clean).fileName();
  const QString prefix = canonBase.endsWith(QLatin1Char('/')) ? canonBase : canonBase + QLatin1Char('/');
  if (canonTarget != canonBase && !canonTarget.startsWith(prefix)) return false;
  *out = canonTarget;
  return true;
}

bool restoreChangeFile(const Session &session, const Change &change)
{
  QString target;
  if (!containedRestoreTarget(session, change.path, &target)) return false;
  if (change.extra.value(QStringLiteral("created")).toBool(false)) {
    return !QFileInfo::exists(target) || QFile::remove(target);
  }
  QSaveFile file(target);
  if (!file.open(QIODevice::WriteOnly)) return false;
  const QByteArray bytes = change.before.toUtf8();
  if (file.write(bytes) != bytes.size() || !file.commit()) return false;
  return true;
}
} // namespace

void ConversationStore::revertChange(const QString &sessionId, const QString &changeId)
{
  Session *session = find(sessionId);
  if (!session) return;
  for (Change &change : session->changes) {
    if (change.id != changeId || change.reverted) continue;
    if (restoreChangeFile(*session, change)) {
      change.reverted = true;
      session->updatedAt = nowMs();
      saveSoon();
    }
    return;
  }
}

int ConversationStore::revertLastExchange(const QString &sessionId)
{
  Session *session = find(sessionId);
  if (!session) return 0;
  int lastUser = -1;
  for (int i = session->messages.size() - 1; i >= 0; --i) {
    if (session->messages[i].isUser()) {
      lastUser = i;
      break;
    }
  }
  if (lastUser < 0 || lastUser == session->messages.size() - 1) return 0;
  const qint64 since = session->messages[lastUser].createdAt;
  // Newest first, so per-path before-contents chain back correctly.
  for (int i = session->changes.size() - 1; i >= 0; --i) {
    Change &change = session->changes[i];
    if (change.reverted || change.at < since) continue;
    if (restoreChangeFile(*session, change)) change.reverted = true;
  }
  const int removed = session->messages.size() - (lastUser + 1);
  session->messages.resize(lastUser + 1);
  session->updatedAt = nowMs();
  saveSoon();
  return removed;
}

Goal ConversationStore::setGoal(const QString &sessionId, const QString &objective, int maxRounds)
{
  Session *session = find(sessionId);
  if (!session) return {};
  const qint64 now = nowMs();
  Goal goal;
  goal.id = uuid();
  goal.objective = objective.trimmed().left(4000);
  goal.maxRounds = qBound(1, maxRounds, 100000);
  goal.phase = QStringLiteral("active");
  goal.createdAt = now;
  goal.updatedAt = now;
  session->goal = goal;
  session->hasGoal = true;
  session->updatedAt = now;
  saveSoon();
  return goal;
}

void ConversationStore::updateGoal(const QString &sessionId, const Goal &goal)
{
  Session *session = find(sessionId);
  if (!session || !session->hasGoal) return;
  // The store owns the revision: every durable mutation bumps it, whatever
  // stale copy the caller mutated. Callers must re-read to learn the new one.
  const int nextRevision = session->goal.revision + 1;
  session->goal = goal;
  session->goal.revision = nextRevision;
  session->goal.updatedAt = nowMs();
  session->updatedAt = session->goal.updatedAt;
  saveSoon();
}

void ConversationStore::clearGoal(const QString &sessionId)
{
  Session *session = find(sessionId);
  if (!session) return;
  session->hasGoal = false;
  session->goal = Goal();
  session->updatedAt = nowMs();
  saveSoon();
}

Session *ConversationStore::resumeCandidate()
{
  Session *best = nullptr;
  for (Session &session : sessions_) {
    if (session.archived || !session.hasGoal) continue;
    if (session.goal.phase != QStringLiteral("active")) continue;
    if (session.goal.roundsStarted >= session.goal.maxRounds) continue;
    if (session.messages.isEmpty()) continue;
    if (!best || session.goal.updatedAt > best->goal.updatedAt) best = &session;
  }
  return best;
}

QVector<Session *> ConversationStore::ordered()
{
  QVector<Session *> result;
  for (Session &session : sessions_) {
    if (!session.archived) result.append(&session);
  }
  std::sort(result.begin(), result.end(), [](const Session *a, const Session *b) {
    if (a->pinned != b->pinned) return a->pinned;
    return a->updatedAt > b->updatedAt;
  });
  return result;
}

QVector<Session *> ConversationStore::orderedForWorkspace(const QString &workspace)
{
  QVector<Session *> result;
  for (Session *session : ordered()) {
    if (workspace.isEmpty() || session->workspace == workspace) result.append(session);
  }
  return result;
}

QVector<Message> ConversationStore::trimmed(const QVector<Message> &messages, int maxMessages)
{
  if (messages.size() <= maxMessages) return messages;
  const bool hasNote = !messages.isEmpty() && messages.first().extra.value(QStringLiteral("trimNote")).toBool();
  int cut = hasNote ? 1 : 0;
  while (messages.size() - cut > maxMessages) {
    int end = cut + 1;
    while (end < messages.size() && messages[end].role != QStringLiteral("user")) ++end;
    if (end >= messages.size()) break;
    cut = end;
  }
  if (cut <= (hasNote ? 1 : 0)) return messages;

  Message note;
  note.id = QStringLiteral("trim-note");
  note.role = QStringLiteral("user");
  note.content = QStringLiteral("[Earlier messages in this task were trimmed to keep its history within the limit.]");
  note.createdAt = nowMs();
  note.extra[QStringLiteral("trimNote")] = true;

  QVector<Message> result{note};
  for (int i = cut; i < messages.size(); ++i) result.append(messages[i]);
  return result;
}

} // namespace lazycoder
