#include "core/backgroundstore.h"

#include "core/paths.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QImageWriter>
#include <QPainter>
#include <QRegularExpression>
#include <QSizeF>
#include <QUuid>

namespace lazycoder {

namespace {

constexpr qint64 kMaxSourceBytes = 30LL * 1024 * 1024;
constexpr int kMaxSourceDimension = 12000;
constexpr qint64 kMaxSourcePixels = 60LL * 1000 * 1000;
constexpr int kMaxStoredDimension = 3840;
constexpr int kWebpQuality = 90;

QString normalizedFormat(const QByteArray &format)
{
  const QByteArray lower = format.toLower();
  if (lower == QByteArrayLiteral("jpg")) return QStringLiteral("jpeg");
  return QString::fromLatin1(lower);
}

bool isSupportedFormat(const QString &format)
{
  return format == QStringLiteral("png") || format == QStringLiteral("jpeg")
      || format == QStringLiteral("webp");
}

} // namespace

BackgroundStore &BackgroundStore::instance()
{
  static BackgroundStore store;
  return store;
}

bool BackgroundStore::validManagedName(const QString &name)
{
  static const QRegularExpression pattern(
      QStringLiteral("^bg-[0-9a-f]{24}\\.webp$"));
  return pattern.match(name).hasMatch();
}

bool BackgroundStore::validStagedName(const QString &name)
{
  static const QRegularExpression pattern(
      QStringLiteral("^staged-[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-"
                     "[0-9a-f]{12}\\.webp$"));
  return pattern.match(name).hasMatch();
}

QString BackgroundStore::backgroundsDir() const
{
  return paths::backgroundsDir();
}

QString BackgroundStore::managedPath(const QString &name) const
{
  if (!validManagedName(name)) return {};
  return QDir(backgroundsDir()).filePath(name);
}

QString BackgroundStore::stagedPath(const QString &name) const
{
  if (!validStagedName(name)) return {};
  return QDir(backgroundsDir()).filePath(name);
}

QString BackgroundStore::resolve(const QString &name) const
{
  QString path;
  if (validManagedName(name)) path = managedPath(name);
  else if (validStagedName(name)) path = stagedPath(name);
  if (path.isEmpty() || !QFileInfo(path).isFile()) return {};
  return QDir::cleanPath(path);
}

void BackgroundStore::publish(const QString &path, int dim, bool focused)
{
  dim = qBound(0, dim, 100);
  if (activePath_ == path && dim_ == dim && focused_ == focused) return;
  activePath_ = path;
  dim_ = dim;
  focused_ = focused;
  emit changed();
}

void BackgroundStore::removeManaged(const QString &name)
{
  if (!validManagedName(name)) return;
  const QString path = managedPath(name);
  if (!path.isEmpty()) QFile::remove(path);
}

void BackgroundStore::setFromSettings(const QString &managedName, int dim, bool focused)
{
  QString resolvedName;
  if (validManagedName(managedName) && QFileInfo(managedPath(managedName)).isFile()) {
    resolvedName = managedName;
  }
  if (initialized_ && persistedManaged_ != resolvedName) removeManaged(persistedManaged_);
  persistedManaged_ = resolvedName;
  initialized_ = true;
  publish(resolve(resolvedName), dim, focused);
}

void BackgroundStore::previewPath(const QString &absolutePath, int dim, bool focused)
{
  QString path;
  if (!absolutePath.isEmpty() && QFileInfo(absolutePath).isFile()) {
    path = QDir::cleanPath(absolutePath);
  }
  publish(path, dim, focused);
}

QString BackgroundStore::stageImport(const QString &sourcePath, QString *error)
{
  const auto fail = [error](const QString &message) {
    if (error) *error = message;
    return QString();
  };
  const QFileInfo info(sourcePath);
  if (!info.isFile()) return fail(QStringLiteral("That image file could not be found."));
  if (info.size() <= 0) return fail(QStringLiteral("That image file is empty."));
  if (info.size() > kMaxSourceBytes) {
    return fail(QStringLiteral("That image is larger than 30 MB. Choose a smaller file."));
  }

  QImageReader reader(sourcePath);
  reader.setAutoTransform(true);
  const QString format = normalizedFormat(reader.format());
  if (!isSupportedFormat(format)) {
    return fail(QStringLiteral("Choose a PNG, JPEG, or WebP image."));
  }
  const QSize declared = reader.size();
  if (declared.isValid()) {
    if (declared.width() > kMaxSourceDimension || declared.height() > kMaxSourceDimension
        || qint64(declared.width()) * qint64(declared.height()) > kMaxSourcePixels) {
      return fail(QStringLiteral("That image is too large to use as a background."));
    }
  }
  QImage image = reader.read();
  if (image.isNull()) {
    return fail(QStringLiteral("That image could not be read. It may be damaged."));
  }
  // Readers that do not report a size up front are checked after decode too.
  if (image.width() > kMaxSourceDimension || image.height() > kMaxSourceDimension
      || qint64(image.width()) * qint64(image.height()) > kMaxSourcePixels) {
    return fail(QStringLiteral("That image is too large to use as a background."));
  }
  if (image.width() > kMaxStoredDimension || image.height() > kMaxStoredDimension) {
    image = image.scaled(kMaxStoredDimension, kMaxStoredDimension, Qt::KeepAspectRatio,
                         Qt::SmoothTransformation);
  }
  if (image.isNull()) return fail(QStringLiteral("The image could not be processed."));

  const QString dir = backgroundsDir();
  if (!QDir().mkpath(dir)) {
    return fail(QStringLiteral("LazyCode could not create the backgrounds folder."));
  }
  const QString name = QStringLiteral("staged-")
      + QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".webp");
  const QString path = QDir(dir).filePath(name);
  QImageWriter writer(path, "webp");
  writer.setQuality(kWebpQuality);
  if (!writer.write(image)) {
    QFile::remove(path);
    return fail(QStringLiteral("LazyCode could not save the processed background."));
  }
  if (error) error->clear();
  return name;
}

QString BackgroundStore::stageImage(const QByteArray &bytes, QString *error)
{
  const auto fail = [error](const QString &message) {
    if (error) *error = message;
    return QString();
  };
  if (bytes.isEmpty()) return fail(QStringLiteral("The generated image was empty."));
  if (bytes.size() > kMaxSourceBytes) {
    return fail(QStringLiteral("The generated image is larger than 30 MB."));
  }

  QBuffer buffer;
  buffer.setData(bytes);
  if (!buffer.open(QIODevice::ReadOnly)) {
    return fail(QStringLiteral("The generated image could not be read."));
  }
  QImageReader reader(&buffer);
  reader.setAutoTransform(true);
  const QString format = normalizedFormat(reader.format());
  if (!isSupportedFormat(format)) {
    return fail(QStringLiteral("The image API did not return a PNG, JPEG, or WebP image."));
  }
  const QSize declared = reader.size();
  if (declared.isValid()) {
    if (declared.width() > kMaxSourceDimension || declared.height() > kMaxSourceDimension
        || qint64(declared.width()) * qint64(declared.height()) > kMaxSourcePixels) {
      return fail(QStringLiteral("The generated image is too large to use as a background."));
    }
  }
  QImage image = reader.read();
  if (image.isNull()) {
    return fail(QStringLiteral("The generated image could not be read. It may be damaged."));
  }
  if (image.width() > kMaxSourceDimension || image.height() > kMaxSourceDimension
      || qint64(image.width()) * qint64(image.height()) > kMaxSourcePixels) {
    return fail(QStringLiteral("The generated image is too large to use as a background."));
  }
  if (image.width() > kMaxStoredDimension || image.height() > kMaxStoredDimension) {
    image = image.scaled(kMaxStoredDimension, kMaxStoredDimension, Qt::KeepAspectRatio,
                         Qt::SmoothTransformation);
  }
  if (image.isNull()) return fail(QStringLiteral("The generated image could not be processed."));

  const QString dir = backgroundsDir();
  if (!QDir().mkpath(dir)) {
    return fail(QStringLiteral("LazyCode could not create the backgrounds folder."));
  }
  const QString name = QStringLiteral("staged-")
      + QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".webp");
  const QString path = QDir(dir).filePath(name);
  QImageWriter writer(path, "webp");
  writer.setQuality(kWebpQuality);
  if (!writer.write(image)) {
    QFile::remove(path);
    return fail(QStringLiteral("LazyCode could not save the processed background."));
  }
  if (error) error->clear();
  return name;
}

void BackgroundStore::discardStaged(const QString &name)
{
  if (!validStagedName(name)) return;
  QFile::remove(stagedPath(name));
}

QString BackgroundStore::commitSelection(const QString &choice, QString *error)
{
  const auto fail = [error](const QString &message) {
    if (error) *error = message;
    return QString();
  };
  if (error) error->clear();
  if (choice.isEmpty()) {
    const QString old = persistedManaged_;
    persistedManaged_.clear();
    initialized_ = true;
    removeManaged(old);
    publish(QString(), dim_, focused_);
    return QString();
  }

  QString finalName;
  if (validStagedName(choice)) {
    const QString staged = stagedPath(choice);
    if (!QFileInfo(staged).isFile()) {
      return fail(QStringLiteral("The background draft is no longer available."));
    }
    QFile handle(staged);
    if (!handle.open(QIODevice::ReadOnly)) {
      return fail(QStringLiteral("The background draft could not be read."));
    }
    const QByteArray digest =
        QCryptographicHash::hash(handle.readAll(), QCryptographicHash::Sha1).toHex().left(24);
    handle.close();
    finalName = QStringLiteral("bg-") + QString::fromLatin1(digest) + QStringLiteral(".webp");
    const QString finalPath = managedPath(finalName);
    if (QFileInfo::exists(finalPath)) {
      QFile::remove(staged); // same content-addressed file already exists
    } else if (!QFile::rename(staged, finalPath)) {
      // A rename can fail across mount points or on unusual filesystems; a
      // copy into a unique temp then rename keeps the published file whole.
      const QString temp = finalPath + QStringLiteral(".tmp");
      QFile::remove(temp);
      if (!QFile::copy(staged, temp) || !QFile::rename(temp, finalPath)) {
        QFile::remove(temp);
        return fail(QStringLiteral("The background could not be saved."));
      }
      QFile::remove(staged);
    }
  } else if (validManagedName(choice) && QFileInfo(managedPath(choice)).isFile()) {
    finalName = choice;
  } else {
    return fail(QStringLiteral("The selected background is no longer available."));
  }

  const QString old = persistedManaged_;
  persistedManaged_ = finalName;
  initialized_ = true;
  if (old != finalName) removeManaged(old);
  publish(resolve(finalName), dim_, focused_);
  return finalName;
}

void paintImageCover(QPainter &painter, const QRectF &target, const QImage &source)
{
  if (target.isEmpty() || source.isNull()) return;
  const qreal sourceAspect = qreal(source.width()) / qreal(source.height());
  const qreal targetAspect = target.width() / target.height();
  QRectF sourceRect(0, 0, source.width(), source.height());
  if (sourceAspect > targetAspect) {
    const qreal visibleWidth = source.height() * targetAspect;
    sourceRect.setLeft((source.width() - visibleWidth) / 2.0);
    sourceRect.setWidth(visibleWidth);
  } else if (sourceAspect < targetAspect) {
    const qreal visibleHeight = source.width() / targetAspect;
    sourceRect.setTop((source.height() - visibleHeight) / 2.0);
    sourceRect.setHeight(visibleHeight);
  }
  painter.save();
  painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
  painter.drawImage(target, source, sourceRect);
  painter.restore();
}

} // namespace lazycoder
