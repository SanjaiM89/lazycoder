// Update policy shared by the updater UI and the network service: version
// comparison, per-platform installer selection and the forced-update rules
// (critical severity, unsupported old versions, updates ignored for a week).
#pragma once

#include <QJsonObject>
#include <QString>
#include <QVector>

namespace lazycoder {

struct Version {
  int major = 0;
  int minor = 0;
  int patch = 0;
  QString suffix;
  bool valid = false;
};

Version parseVersion(const QString &value);

// -1 when a < b, 0 when equal, 1 when a > b. A prerelease sorts before its release.
int compareVersions(const QString &a, const QString &b);

struct UpdateFile {
  QString format;
  QString arch;
  QString variant;
  QString url;
  QString sha256;
  qint64 size = 0;
  QStringList parts;
  bool protectedDownload = false;
  QJsonObject raw;

  static UpdateFile fromJson(const QJsonObject &object);
  bool usable() const;
};

struct UpdateManifest {
  QString version;
  QString severity = QStringLiteral("normal");
  QString minSupportedVersion;
  QString notes;
  qint64 publishedAt = 0;
  QJsonObject platforms;
  QString tokenUrl;

  static UpdateManifest fromJson(const QJsonObject &object);
  QVector<UpdateFile> filesFor(const QString &platform) const;
  bool isValid() const { return !version.isEmpty(); }
};

// `preferredFormat` (e.g. "appimage" when running from one, "deb" for a
// system-installed build) is tried before the default deb > appimage > rpm >
// tar.gz order, so the updater installs the artifact matching this install.
UpdateFile selectUpdateFile(const UpdateManifest &manifest, const QString &platform,
                            const QString &arch, const QString &preferredFormat = {});

struct UpdateDecision {
  bool available = false;
  bool forced = false;
  bool postponed = false;
  QString severity = QStringLiteral("normal");
  QString reason; // critical | unsupported | ignored-too-long | update | null
};

UpdateDecision updatePolicy(const UpdateManifest &manifest, const QString &currentVersion,
                            qint64 firstSeenAt = -1, qint64 postponedUntil = -1, qint64 now = 0);

constexpr qint64 kUpdatePostponeMs = 24LL * 60 * 60 * 1000;
constexpr qint64 kUpdateForceAfterMs = 7LL * 24 * 60 * 60 * 1000;

} // namespace lazycoder
