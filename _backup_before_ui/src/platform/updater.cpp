#include "platform/updater.h"

#include "core/logger.h"
#include "core/paths.h"
#include "core/paths.h"
#include "core/update.h"
#include "core/paths.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QUrl>
#include <QUrlQuery>

namespace lazycoder {

namespace {
QNetworkRequest makeRequest(const QUrl &url)
{
  QNetworkRequest request(url);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::NoLessSafeRedirectPolicy);
  request.setTransferTimeout(60000);
  return request;
}
} // namespace

Updater::Updater(QObject *parent) : QObject(parent)
{
  loadMeta();
}

void Updater::loadMeta()
{
  QFile file(paths::updateStateFile());
  if (!file.open(QIODevice::ReadOnly)) return;
  const QJsonObject raw = QJsonDocument::fromJson(file.readAll()).object();
  const QJsonObject versions = raw.value(QStringLiteral("versions")).toObject();
  for (auto it = versions.constBegin(); it != versions.constEnd(); ++it) {
    versions_[it.key()] = qint64(it.value().toDouble());
  }
  postponedUntil_ = qint64(raw.value(QStringLiteral("postponedUntil")).toDouble(-1));
  lastCheck_ = qint64(raw.value(QStringLiteral("lastCheck")).toDouble());
}

void Updater::saveMeta()
{
  const QString filePath = paths::updateStateFile();
  QDir().mkpath(QFileInfo(filePath).absolutePath());
  QJsonObject versions;
  for (auto it = versions_.constBegin(); it != versions_.constEnd(); ++it) versions[it.key()] = double(it.value());
  const QJsonObject meta{{QStringLiteral("versions"), versions},
                         {QStringLiteral("postponedUntil"),
                          postponedUntil_ > 0 ? QJsonValue(double(postponedUntil_)) : QJsonValue::Null},
                         {QStringLiteral("lastCheck"),
                          lastCheck_ > 0 ? QJsonValue(double(lastCheck_)) : QJsonValue::Null}};
  QSaveFile file(filePath);
  if (file.open(QIODevice::WriteOnly)) {
    file.write(QJsonDocument(meta).toJson(QJsonDocument::Indented));
    file.commit();
  }
}

qint64 Updater::firstSeenFor(const QString &version)
{
  const auto it = versions_.constFind(version);
  if (it != versions_.constEnd()) return it.value();
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  versions_[version] = now;
  saveMeta();
  return now;
}

void Updater::postpone()
{
  postponedUntil_ = QDateTime::currentMSecsSinceEpoch() + kUpdatePostponeMs;
  saveMeta();
}

void Updater::check(const QString &manifestUrl)
{
  if (reply_ && !active_) {
    reply_->abort();
    reply_->deleteLater();
    reply_ = nullptr;
  }
  QUrl url(manifestUrl);
  {
    QUrlQuery query(url);
    query.addQueryItem(QStringLiteral("t"), QString::number(QDateTime::currentMSecsSinceEpoch()));
    url.setQuery(query);
  }
  auto *reply = nam_.get(makeRequest(url));
  reply_ = reply;
  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    // Capture-guarded: abort() nulls reply_ before finished arrives, and a
    // superseding request overwrites it — a stale handler must neither
    // deref the (null) member nor act on its result.
    const bool current = reply_ == reply;
    if (current) reply_ = nullptr;
    reply->deleteLater();
    if (!current) return;
    if (reply->error() != QNetworkReply::NoError) {
      const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      emit checkFailed(status > 0 ? QStringLiteral("Update server returned %1").arg(status)
                                  : reply->errorString());
      return;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
    if (!doc.isObject()) {
      emit checkFailed(QStringLiteral("The update manifest is not valid JSON"));
      return;
    }
    const UpdateManifest manifest = UpdateManifest::fromJson(doc.object());
    if (!manifest.isValid()) {
      emit checkFailed(QStringLiteral("The update manifest has no version"));
      return;
    }
    tokenUrl_ = manifest.tokenUrl;
    firstSeenFor(manifest.version);
    lastCheck_ = QDateTime::currentMSecsSinceEpoch();
    saveMeta();
    emit checked(manifest);
  });
}

void Updater::abort()
{
  if (!active_) return;
  active_ = false;
  if (reply_) {
    reply_->abort();
    reply_ = nullptr;
  }
  if (output_) {
    output_->cancelWriting();
    output_.reset();
  }
  pendingParts_.clear();
}

void Updater::download(const UpdateFile &file, const QString &manifestUrl, const QString &destination)
{
  abort();
  file_ = file;
  manifestUrl_ = manifestUrl;
  destination_ = destination;
  token_.clear();
  received_ = 0;
  total_ = file.size;
  hasher_ = QCryptographicHash(QCryptographicHash::Sha256);
  pendingParts_.clear();

  const QUrl base(manifestUrl);
  if (!file.parts.isEmpty()) {
    for (const QString &part : file.parts) pendingParts_ << base.resolved(QUrl(part)).toString();
  } else {
    pendingParts_ << base.resolved(QUrl(file.url)).toString();
  }
  if (pendingParts_.isEmpty()) {
    emit downloadFailed(QStringLiteral("The manifest has no download URL"));
    return;
  }

  output_ = std::make_unique<QSaveFile>(destination);
  if (!output_->open(QIODevice::WriteOnly)) {
    const QString error = output_->errorString();
    output_.reset();
    emit downloadFailed(error);
    return;
  }
  active_ = true;
  // Legacy: whenever the manifest publishes a tokenUrl the host may require
  // the short-lived token; the per-file protected flag also forces the try.
  if (file.protectedDownload || !tokenUrl_.isEmpty()) fetchToken(manifestUrl);
  else fetchNextPart();
}

void Updater::fetchToken(const QString &manifestUrl)
{
  QUrl tokenUrl = tokenUrl_.isEmpty() ? QUrl(manifestUrl) : QUrl(tokenUrl_);
  if (tokenUrl_.isEmpty()) {
    tokenUrl.setPath(QStringLiteral("/api/download-token"));
    tokenUrl.setQuery(QString());
  }
  QNetworkRequest request = makeRequest(tokenUrl);
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
  auto *reply = nam_.post(request, QByteArrayLiteral("{}"));
  reply_ = reply;
  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    const bool current = reply_ == reply;
    if (current) reply_ = nullptr;
    reply->deleteLater();
    if (!current) return;
    if (reply->error() == QNetworkReply::NoError) {
      token_ = QJsonDocument::fromJson(reply->readAll()).object()
                   .value(QStringLiteral("token")).toString().toLatin1();
    } else {
      // Electron: only the host can say whether a token is required.
      logWarn(QStringLiteral("update token fetch failed: ") + reply->errorString());
      token_.clear();
    }
    fetchNextPart();
  });
}

void Updater::fetchNextPart()
{
  if (!active_) return;
  if (pendingParts_.isEmpty()) {
    finishDownload();
    return;
  }
  QUrl target(pendingParts_.takeFirst());
  if (!token_.isEmpty()) {
    QUrlQuery query(target);
    query.addQueryItem(QStringLiteral("token"), QString::fromLatin1(token_));
    target.setQuery(query);
  }
  auto *reply = nam_.get(makeRequest(target));
  reply_ = reply;
  connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
    if (reply_ != reply || !output_) return;
    const QByteArray chunk = reply->readAll();
    hasher_.addData(chunk);
    output_->write(chunk);
    received_ += chunk.size();
    emit progress(received_, total_);
  });
  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    const bool current = reply_ == reply;
    if (current) reply_ = nullptr;
    reply->deleteLater();
    if (!current) return;
    if (reply->error() != QNetworkReply::NoError) {
      const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      const QString error = status > 0 ? QStringLiteral("Download failed (%1)").arg(status)
                                       : reply->errorString();
      abort();
      emit downloadFailed(error);
      return;
    }
    const QByteArray rest = reply->readAll();
    if (!rest.isEmpty() && output_) {
      hasher_.addData(rest);
      output_->write(rest);
      received_ += rest.size();
      emit progress(received_, total_);
    }
    fetchNextPart();
  });
}

void Updater::finishDownload()
{
  if (!output_) return;
  const QString digest = QString::fromLatin1(hasher_.result().toHex());
  if (!file_.sha256.isEmpty() && digest.compare(file_.sha256, Qt::CaseInsensitive) != 0) {
    output_->cancelWriting();
    output_.reset();
    active_ = false;
    logWarn(QStringLiteral("update checksum mismatch: got %1 expected %2").arg(digest, file_.sha256));
    emit downloadFailed(QStringLiteral("The installer failed its integrity check."));
    return;
  }
  if (!output_->commit()) {
    const QString error = output_->errorString();
    output_.reset();
    active_ = false;
    emit downloadFailed(error);
    return;
  }
  output_.reset();
  active_ = false;
  emit downloaded(destination_);
}

namespace {

// Legacy app.isPackaged equivalent: system-installed builds live under
// /usr or /opt (dev builds sit in a build/ tree). Env override for devs.
bool isPackagedBuild()
{
  const QString override = qEnvironmentVariable("LAZYCODER_PACKAGED");
  if (override == QStringLiteral("1")) return true;
  if (override == QStringLiteral("0")) return false;
  const QString dir = QCoreApplication::applicationDirPath();
  return (dir.startsWith(QStringLiteral("/usr/")) || dir.startsWith(QStringLiteral("/opt/")))
      && !dir.contains(QStringLiteral("/build/"));
}

QString installFormat(const UpdateFile &file, const QString &packagePath)
{
  if (!file.format.isEmpty()) return file.format.toLower();
  const QString name = QFileInfo(packagePath).fileName();
  if (name.endsWith(QStringLiteral(".tar.gz"), Qt::CaseInsensitive)) return QStringLiteral("tar.gz");
  const QString suffix = QFileInfo(packagePath).suffix().toLower();
  return suffix.isEmpty() ? QStringLiteral("bin") : suffix;
}

bool runningFromAppImage()
{
  const QString image = qEnvironmentVariable("APPIMAGE");
  return !image.isEmpty() && QFileInfo::exists(image);
}

} // namespace

QString Updater::preferredUpdateFormat()
{
  if (runningFromAppImage()) return QStringLiteral("appimage");
  if (isPackagedBuild()) return QStringLiteral("deb");
  return {};
}

void Updater::install(const QString &packagePath)
{
  if (packagePath.isEmpty() || !QFileInfo::exists(packagePath)) {
    emit installFailed(QStringLiteral("The installer file is missing."));
    return;
  }
  const QString format = installFormat(file_, packagePath);
  // Running from an AppImage: replace the image itself. Opening the .deb in
  // the desktop installer for an AppImage user updated nothing they ran.
  if (format == QStringLiteral("appimage") && runningFromAppImage()) {
    const QString target = qEnvironmentVariable("APPIMAGE");
    const QFileInfo targetInfo(target);
    if (!targetInfo.isWritable()) {
      emit installFailed(QStringLiteral("The AppImage at %1 is not writable. Install the .deb instead.").arg(target));
      return;
    }
    QFile source(packagePath);
    if (!source.open(QIODevice::ReadOnly)) {
      emit installFailed(source.errorString());
      return;
    }
    QSaveFile output(target); // temp file in the same dir, atomic rename on commit
    if (!output.open(QIODevice::WriteOnly)) {
      emit installFailed(output.errorString());
      return;
    }
    while (!source.atEnd()) {
      const QByteArray chunk = source.read(1 << 20);
      if (output.write(chunk) != chunk.size()) {
        const QString error = output.errorString();
        output.cancelWriting();
        emit installFailed(error);
        return;
      }
    }
    if (!output.commit()) {
      emit installFailed(output.errorString());
      return;
    }
    QFile::setPermissions(target, targetInfo.permissions() | QFileDevice::ExeOwner);
    logInfo(QStringLiteral("update: replaced AppImage %1 with %2").arg(target, packagePath));
    emit installed();
    return;
  }
  // Legacy installUpdate: packaged .deb installs via pkexec + relaunch;
  // everything else is handed to the desktop to open.
  if (format != QStringLiteral("deb") || !isPackagedBuild()) {
    if (QDesktopServices::openUrl(QUrl::fromLocalFile(packagePath)))
      emit installOpened(packagePath);
    else
      emit installFailed(QStringLiteral("Could not open the installer."));
    return;
  }
  auto *process = new QProcess(this);
  connect(process, &QProcess::finished, this, [this, process](int exitCode, QProcess::ExitStatus status) {
    process->deleteLater();
    if (status == QProcess::NormalExit && exitCode == 0) {
      emit installed();
    } else {
      emit installFailed(QStringLiteral("The package installer did not finish (code %1).").arg(exitCode));
    }
  });
  connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart) {
      process->deleteLater();
      emit installFailed(QStringLiteral("Could not start the package installer."));
    }
  });
  process->start(QStringLiteral("pkexec"),
                 {QStringLiteral("dpkg"), QStringLiteral("-i"), packagePath});
}

} // namespace lazycoder
