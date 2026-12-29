#include "core/attachmentstore.h"

#include "core/paths.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

namespace lazycoder::attachments {

namespace {

QString extensionFor(const QString &fileNameHint, const QString &mime)
{
  QString suffix = QFileInfo(fileNameHint).suffix().toLower();
  if (suffix.size() >= 1 && suffix.size() <= 8) {
    bool safe = true;
    for (const QChar ch : suffix) {
      if (!ch.isLetterOrNumber()) {
        safe = false;
        break;
      }
    }
    if (safe) return suffix;
  }
  const QString lower = mime.toLower();
  if (lower == QStringLiteral("image/png")) return QStringLiteral("png");
  if (lower == QStringLiteral("image/jpeg")) return QStringLiteral("jpg");
  if (lower == QStringLiteral("image/webp")) return QStringLiteral("webp");
  if (lower == QStringLiteral("image/gif")) return QStringLiteral("gif");
  if (lower == QStringLiteral("image/bmp")) return QStringLiteral("bmp");
  return QStringLiteral("bin");
}

} // namespace

QString directory()
{
  return paths::attachmentsDir();
}

QString storeBytes(const QByteArray &bytes, const QString &fileNameHint, const QString &mime)
{
  if (bytes.isEmpty()) return QString();
  const QString dirPath = directory();
  if (!QDir().mkpath(dirPath)) return QString();
  const QString hash = QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
  const QString fileName = hash + QLatin1Char('.') + extensionFor(fileNameHint, mime);
  const QString path = QDir(dirPath).absoluteFilePath(fileName);
  const QFileInfo info(path);
  if (info.exists() && info.size() == bytes.size()) return path;
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly)) return QString();
  file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
  if (file.write(bytes) != bytes.size() || !file.commit()) return QString();
  return path;
}

QByteArray loadBytes(const QString &path, qint64 maxBytes, QString *error)
{
  if (error) error->clear();
  QFile file(path);
  if (!file.exists()) {
    if (error) *error = QStringLiteral("Attachment file is missing");
    return {};
  }
  if (maxBytes > 0 && file.size() > maxBytes) {
    if (error) *error = QStringLiteral("Attachment is too large to load");
    return {};
  }
  if (!file.open(QIODevice::ReadOnly)) {
    if (error) *error = file.errorString();
    return {};
  }
  const qint64 limit = maxBytes > 0 ? maxBytes : file.size();
  const QByteArray bytes = file.read(limit + 1);
  if (maxBytes > 0 && bytes.size() > maxBytes) {
    if (error) *error = QStringLiteral("Attachment is too large to load");
    return {};
  }
  return bytes;
}

bool isStorePath(const QString &path)
{
  if (path.isEmpty()) return false;
  const QString dir = QDir::cleanPath(QDir(directory()).absolutePath());
  const QString clean = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
  return clean.startsWith(dir + QLatin1Char('/'));
}

} // namespace lazycoder::attachments
