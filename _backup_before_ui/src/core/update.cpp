#include "core/update.h"

#include <QJsonArray>
#include <QRegularExpression>

#include <algorithm>

namespace lazycoder {

Version parseVersion(const QString &value)
{
  static const QRegularExpression expression(
      QStringLiteral("^v?(\\d+)\\.(\\d+)\\.(\\d+)(?:[-+](.+))?$"));
  Version version;
  const QRegularExpressionMatch match = expression.match(value.trimmed());
  if (!match.hasMatch()) return version;
  version.major = match.captured(1).toInt();
  version.minor = match.captured(2).toInt();
  version.patch = match.captured(3).toInt();
  version.suffix = match.captured(4);
  version.valid = true;
  return version;
}

int compareVersions(const QString &a, const QString &b)
{
  const Version left = parseVersion(a);
  const Version right = parseVersion(b);
  if (!left.valid || !right.valid) return 0;
  if (left.major != right.major) return left.major > right.major ? 1 : -1;
  if (left.minor != right.minor) return left.minor > right.minor ? 1 : -1;
  if (left.patch != right.patch) return left.patch > right.patch ? 1 : -1;
  if (left.suffix == right.suffix) return 0;
  if (left.suffix.isEmpty()) return 1;
  if (right.suffix.isEmpty()) return -1;
  return QString::compare(left.suffix, right.suffix, Qt::CaseInsensitive) > 0 ? 1 : -1;
}

bool UpdateFile::usable() const
{
  return !url.isEmpty() || !parts.isEmpty();
}

UpdateFile UpdateFile::fromJson(const QJsonObject &object)
{
  UpdateFile file;
  file.raw = object;
  file.format = object.value(QStringLiteral("format")).toString();
  file.arch = object.value(QStringLiteral("arch")).toString();
  file.variant = object.value(QStringLiteral("variant")).toString();
  file.url = object.value(QStringLiteral("url")).toString();
  file.sha256 = object.value(QStringLiteral("sha256")).toString();
  file.size = qint64(object.value(QStringLiteral("size")).toDouble());
  file.protectedDownload = object.value(QStringLiteral("protected")).toBool();
  for (const QJsonValue &value : object.value(QStringLiteral("parts")).toArray()) {
    if (value.isString()) file.parts << value.toString();
    else if (value.isObject()) file.parts << value.toObject().value(QStringLiteral("url")).toString();
  }
  return file;
}

UpdateManifest UpdateManifest::fromJson(const QJsonObject &object)
{
  UpdateManifest manifest;
  manifest.version = object.value(QStringLiteral("version")).toString();
  manifest.severity = object.value(QStringLiteral("severity")).toString(QStringLiteral("normal"));
  manifest.minSupportedVersion = object.value(QStringLiteral("minSupportedVersion")).toString();
  manifest.notes = object.value(QStringLiteral("notes")).toString();
  manifest.publishedAt = qint64(object.value(QStringLiteral("publishedAt")).toDouble());
  manifest.platforms = object.value(QStringLiteral("platforms")).toObject();
  manifest.tokenUrl = object.value(QStringLiteral("tokenUrl")).toString();
  return manifest;
}

QVector<UpdateFile> UpdateManifest::filesFor(const QString &platform) const
{
  QVector<UpdateFile> files;
  for (const QJsonValue &value : platforms.value(platform).toArray()) {
    if (value.isObject()) files.append(UpdateFile::fromJson(value.toObject()));
  }
  return files;
}

namespace {

QString normalizeArch(QString arch)
{
  arch = arch.toLower();
  if (arch == QStringLiteral("x64") || arch == QStringLiteral("x86_64")) return QStringLiteral("amd64");
  if (arch == QStringLiteral("aarch64")) return QStringLiteral("arm64");
  if (arch == QStringLiteral("ia32") || arch == QStringLiteral("x86")) return QStringLiteral("386");
  return arch;
}

} // namespace

UpdateFile selectUpdateFile(const UpdateManifest &manifest, const QString &platform,
                            const QString &arch, const QString &preferredFormat)
{
  const QString key = platform == QStringLiteral("win32") ? QStringLiteral("windows")
      : platform == QStringLiteral("darwin") ? QStringLiteral("macos") : QStringLiteral("linux");
  QVector<UpdateFile> usable;
  for (const UpdateFile &file : manifest.filesFor(key)) {
    if (file.usable()) usable.append(file);
  }
  if (usable.isEmpty()) return {};

  const QString wanted = normalizeArch(arch);
  QVector<UpdateFile> byArch;
  for (const UpdateFile &file : usable) {
    if (file.arch.isEmpty() || normalizeArch(file.arch) == wanted) byArch.append(file);
  }
  const QVector<UpdateFile> pool = byArch.isEmpty() ? usable : byArch;

  if (key == QStringLiteral("linux")) {
    QStringList formats{QStringLiteral("deb"), QStringLiteral("appimage"),
                        QStringLiteral("rpm"), QStringLiteral("tar.gz")};
    if (!preferredFormat.isEmpty()) {
      formats.removeAll(preferredFormat);
      formats.prepend(preferredFormat);
    }
    for (const QString &format : formats) {
      for (const UpdateFile &file : pool) {
        if (file.format == format) return file;
      }
    }
    return pool.first();
  }
  if (key == QStringLiteral("windows")) {
    for (const QString &variant : {QStringLiteral("win11"), QStringLiteral("win10"),
                                   QStringLiteral("win7")}) {
      for (const UpdateFile &file : pool) {
        const QString value = file.variant.isEmpty() ? QStringLiteral("win11") : file.variant;
        if (value == variant) return file;
      }
    }
    return pool.first();
  }
  return pool.first();
}

UpdateDecision updatePolicy(const UpdateManifest &manifest, const QString &currentVersion,
                            qint64 firstSeenAt, qint64 postponedUntil, qint64 now)
{
  UpdateDecision decision;
  if (!parseVersion(manifest.version).valid || !parseVersion(currentVersion).valid) return decision;
  if (compareVersions(manifest.version, currentVersion) <= 0) return decision;

  const QString severity = manifest.severity == QStringLiteral("critical")
      ? QStringLiteral("critical") : QStringLiteral("normal");
  const bool unsupported = !manifest.minSupportedVersion.isEmpty()
      && compareVersions(currentVersion, manifest.minSupportedVersion) < 0;
  const bool ignored = firstSeenAt >= 0 && now - firstSeenAt >= kUpdateForceAfterMs;
  decision.available = true;
  decision.severity = severity;
  decision.forced = severity == QStringLiteral("critical") || unsupported || ignored;
  decision.reason = severity == QStringLiteral("critical") ? QStringLiteral("critical")
      : unsupported ? QStringLiteral("unsupported")
      : ignored ? QStringLiteral("ignored-too-long")
      : QStringLiteral("update");
  decision.postponed = !decision.forced && postponedUntil >= 0 && now < postponedUntil;
  return decision;
}

} // namespace lazycoder
