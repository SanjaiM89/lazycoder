#include "core/editorrecovery.h"

#include "core/logger.h"
#include "core/paths.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>

#include <algorithm>

namespace lazycoder {

namespace {
constexpr qint64 kMaxSnapshotBytes = 4LL * 1024 * 1024;
constexpr int kSnapshotVersion = 1;

QString absolutePath(const QString &filePath)
{
  return QFileInfo(filePath).absoluteFilePath();
}
} // namespace

QString EditorRecovery::directory()
{
  return paths::userDataDir() + QStringLiteral("/recovery/editors");
}

QString EditorRecovery::snapshotPath(const QString &dir, const QString &filePath)
{
  const QByteArray digest = QCryptographicHash::hash(absolutePath(filePath).toUtf8(),
                                                    QCryptographicHash::Sha1).toHex();
  return dir + QLatin1Char('/') + QString::fromLatin1(digest) + QStringLiteral(".json");
}

bool EditorRecovery::write(const QString &dir, const EditorSnapshot &snapshot)
{
  if (snapshot.filePath.trimmed().isEmpty()) return false;
  const QString path = absolutePath(snapshot.filePath);
  if (snapshot.text.size() > kMaxSnapshotBytes) {
    logWarn(QStringLiteral("editor recovery: skipped oversized buffer ") + path);
    return false;
  }
  if (!QDir().mkpath(dir)) return false;
  const QJsonObject obj{
      {QStringLiteral("version"), kSnapshotVersion},
      {QStringLiteral("path"), path},
      {QStringLiteral("text"), snapshot.text},
      {QStringLiteral("line"), qMax(1, snapshot.line)},
      {QStringLiteral("column"), qMax(1, snapshot.column)},
      {QStringLiteral("savedAt"), double(snapshot.savedAt > 0 ? snapshot.savedAt
                                                              : QDateTime::currentMSecsSinceEpoch())},
  };
  const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
  if (bytes.size() > kMaxSnapshotBytes) {
    logWarn(QStringLiteral("editor recovery: skipped oversized snapshot ") + path);
    return false;
  }
  QSaveFile out(snapshotPath(dir, path));
  if (!out.open(QIODevice::WriteOnly)) return false;
  out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
  if (out.write(bytes) != bytes.size() || !out.commit()) return false;
  return true;
}

void EditorRecovery::remove(const QString &dir, const QString &filePath)
{
  if (filePath.trimmed().isEmpty()) return;
  QFile::remove(snapshotPath(dir, filePath));
}

QVector<EditorSnapshot> EditorRecovery::loadAll(const QString &dir)
{
  QVector<EditorSnapshot> snapshots;
  QDir root(dir);
  if (!root.exists()) return snapshots;
  const QStringList files = root.entryList(QStringList{QStringLiteral("*.json")}, QDir::Files);
  for (const QString &name : files) {
    const QString path = root.filePath(name);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) continue;
    const QByteArray bytes = file.readAll();
    if (bytes.size() > kMaxSnapshotBytes) continue;
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) {
      logWarn(QStringLiteral("editor recovery: skipping corrupt snapshot ") + path);
      QFile::remove(path);
      continue;
    }
    const QJsonObject obj = doc.object();
    if (obj.value(QStringLiteral("version")).toInt() != kSnapshotVersion) continue;
    EditorSnapshot snapshot;
    snapshot.filePath = obj.value(QStringLiteral("path")).toString();
    snapshot.text = obj.value(QStringLiteral("text")).toString();
    snapshot.line = qMax(1, obj.value(QStringLiteral("line")).toInt(1));
    snapshot.column = qMax(1, obj.value(QStringLiteral("column")).toInt(1));
    snapshot.savedAt = qint64(obj.value(QStringLiteral("savedAt")).toDouble());
    if (snapshot.filePath.trimmed().isEmpty()) continue;
    snapshots.append(std::move(snapshot));
  }
  std::sort(snapshots.begin(), snapshots.end(), [](const EditorSnapshot &a, const EditorSnapshot &b) {
    return a.savedAt > b.savedAt;
  });
  return snapshots;
}

void EditorRecovery::prune(const QString &dir, int maxFiles, qint64 maxAgeMs)
{
  QDir root(dir);
  if (!root.exists()) return;
  const qint64 cutoff = QDateTime::currentMSecsSinceEpoch() - qMax<qint64>(0, maxAgeMs);
  const QStringList files = root.entryList(QStringList{QStringLiteral("*.json")}, QDir::Files);
  struct Entry {
    QString path;
    qint64 savedAt = 0;
  };
  QVector<Entry> entries;
  for (const QString &name : files) {
    const QString path = root.filePath(name);
    QFile file(path);
    qint64 savedAt = 0;
    if (file.open(QIODevice::ReadOnly)) {
      const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
      if (doc.isObject())
        savedAt = qint64(doc.object().value(QStringLiteral("savedAt")).toDouble());
    }
    if (savedAt <= 0) savedAt = QFileInfo(path).lastModified().toMSecsSinceEpoch();
    if (savedAt < cutoff) {
      QFile::remove(path);
      continue;
    }
    entries.append({path, savedAt});
  }
  std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
    return a.savedAt > b.savedAt;
  });
  for (int i = qMax(0, maxFiles); i < entries.size(); ++i) QFile::remove(entries.at(i).path);
}

} // namespace lazycoder
