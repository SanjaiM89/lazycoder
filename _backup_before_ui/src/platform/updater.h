// Update transport: fetch the manifest, download the selected installer
// (optionally token-protected, in parts), verify its SHA-256, and install the
// .deb through pkexec. Meta (first-seen, postponedUntil, lastCheck) persists
// in update-state.json like the Electron updater service.
#pragma once

#include "core/update.h"

#include <QCryptographicHash>
#include <QHash>
#include <QNetworkAccessManager>
#include <QObject>
#include <QSaveFile>

#include <memory>

class QNetworkReply;

namespace lazycoder {

class Updater : public QObject {
  Q_OBJECT
public:
  explicit Updater(QObject *parent = nullptr);

  void check(const QString &manifestUrl);
  // update-state.json meta: first-seen timestamps per version drive the
  // 7-day forced-update rule; postponement lasts 24h.
  qint64 firstSeenFor(const QString &version);
  qint64 postponedUntil() const { return postponedUntil_; }
  void postpone();

  void download(const UpdateFile &file, const QString &manifestUrl, const QString &destination);
  void install(const QString &packagePath);
  void abort();

  // How this build is installed: "appimage" when running from an AppImage
  // (the image is replaced in place - no desktop installer), "deb" for a
  // system-installed build, empty for an unpackaged dev build.
  static QString preferredUpdateFormat();

signals:
  void checked(const UpdateManifest &manifest);
  void checkFailed(const QString &message);
  void progress(qint64 received, qint64 total);
  void downloaded(const QString &path);
  void downloadFailed(const QString &message);
  void installed();
  // Non-.deb / unpackaged installs are handed to the desktop to open
  // (legacy shell.openPath); no relaunch follows.
  void installOpened(const QString &path);
  void installFailed(const QString &message);

private:
  void loadMeta();
  void saveMeta();
  void fetchToken(const QString &manifestUrl);
  void fetchNextPart();
  void finishDownload();

  QNetworkAccessManager nam_;
  QNetworkReply *reply_ = nullptr;
  UpdateFile file_;
  QString manifestUrl_;
  QString destination_;
  QStringList pendingParts_;
  QByteArray token_;
  std::unique_ptr<QSaveFile> output_;
  QCryptographicHash hasher_{QCryptographicHash::Sha256};
  qint64 received_ = 0;
  qint64 total_ = 0;
  bool active_ = false;
  QString tokenUrl_;
  QHash<QString, qint64> versions_;
  qint64 postponedUntil_ = -1;
  qint64 lastCheck_ = 0;
};

} // namespace lazycoder
