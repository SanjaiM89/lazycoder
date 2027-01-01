#include "audio/audiomanager.h"

#include "audio/audiomodels.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QTimer>
#include <QUrl>

#ifdef LAZYCODER_ZIP_SUPPORT
#include <zlib.h>
#endif

namespace lazycoder::audio {

TinyAsrModelManager::TinyAsrModelManager(QObject *parent)
    : QObject(parent), network_(new QNetworkAccessManager(this))
{
}

TinyAsrModelManager::~TinyAsrModelManager()
{
  if (isBusy()) cancel();
  cleanupCurrent();
}

void TinyAsrModelManager::setState(State state, const QString &message)
{
  state_ = state;
  emit stateChanged(state, message);
}

void TinyAsrModelManager::install(const QString &packId)
{
  if (!findTinyAsrPack(packId)) {
    if (isBusy()) return;
    errorString_ = QStringLiteral("Unknown TinyASR model pack: %1").arg(packId);
    setState(State::Failed, errorString_);
    emit failed(errorString_);
    return;
  }
  installPacks({packId});
}

void TinyAsrModelManager::installPacks(const QStringList &packIds)
{
  if (isBusy()) return;
  QStringList validIds;
  for (const QString &raw : packIds) {
    const QString id = raw.trimmed();
    if (id.isEmpty()) continue;
    if (!findTinyAsrPack(id)) {
      errorString_ = QStringLiteral("Unknown TinyASR model pack: %1").arg(id);
      setState(State::Failed, errorString_);
      emit failed(errorString_);
      return;
    }
    if (!validIds.contains(id)) validIds.append(id);
  }
  if (validIds.isEmpty()) {
    errorString_ = QStringLiteral("Select at least one TinyASR language pack");
    setState(State::Failed, errorString_);
    emit failed(errorString_);
    return;
  }

  jobs_.clear();
  int packJobCount = 0;
  for (const QString &id : validIds) {
    const TinyAsrPack *pack = findTinyAsrPack(id);
    if (!pack) continue;
    const QFileInfo modelInfo(audioModelPath(id));
    if (!modelInfo.isFile() || modelInfo.size() <= 1024 * 1024) {
      Job job;
      job.fileName = id + QStringLiteral(".tzf");
      job.remoteFile = pack->remoteFile;
      job.finalPath = audioModelPath(id);
      job.compressedBytes = pack->compressedBytes;
      jobs_.append(job);
      ++packJobCount;
    }
  }
  for (const SupportModelFile &file : tinyAsrSupportFiles()) {
    const QString finalPath = audioSupportPath(file.fileName);
    const QFileInfo info(finalPath);
    if (info.isFile() && info.size() > 64 * 1024) continue;
    Job job;
    job.fileName = file.fileName;
    job.remoteFile = file.remoteFile;
    job.finalPath = finalPath;
    job.compressedBytes = file.compressedBytes;
    jobs_.append(job);
  }
  packIds_ = validIds;
  packId_ = validIds.first();
  cancelled_ = false;
  writingFailed_ = false;
  errorString_.clear();
  currentFile_.clear();
  currentTempPath_.clear();
  jobIndex_ = -1;
  retryCount_ = 0;
  completedBytes_ = 0;
  currentWritten_ = 0;
  receivedBytes_ = 0;
  totalBytes_ = 0;
  for (const Job &job : jobs_) totalBytes_ += job.compressedBytes;
  if (jobs_.isEmpty()) {
    receivedBytes_ = 0;
    totalBytes_ = 0;
    setState(State::Installed, QStringLiteral("TinyASR is already installed"));
    emit installed(packId_);
    return;
  }
  if (!QDir().mkpath(audioDataDir())) {
    errorString_ = QStringLiteral("Could not create the TinyASR data directory");
    setState(State::Failed, errorString_);
    emit failed(errorString_);
    return;
  }
  const QString msg = packJobCount > 1
      ? QStringLiteral("Downloading %1 TinyASR language packs…").arg(packJobCount)
      : QStringLiteral("Downloading TinyASR model…");
  setState(State::Downloading, msg);
  emit progressChanged(0, totalBytes_, QString());
  startNextJob();
}

void TinyAsrModelManager::cancel()
{
  if (!isBusy() && !reply_ && !output_) return;
  cancelled_ = true;
  if (reply_) {
    QNetworkReply *reply = reply_;
    reply_ = nullptr;
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
  }
  cleanupCurrent();
  currentFile_.clear();
  receivedBytes_ = completedBytes_;
  setState(State::Cancelled, QStringLiteral("TinyASR download cancelled"));
  emit cancelled();
}

void TinyAsrModelManager::cleanupCurrent()
{
  if (output_) {
    output_->close();
    delete output_;
    output_ = nullptr;
  }
  if (!currentTempPath_.isEmpty()) {
    QFile::remove(currentTempPath_);
    currentTempPath_.clear();
  }
}

void TinyAsrModelManager::startNextJob()
{
  ++jobIndex_;
  if (jobIndex_ >= jobs_.size()) {
    currentFile_.clear();
    receivedBytes_ = totalBytes_;
    emit progressChanged(receivedBytes_, totalBytes_, QString());
    setState(State::Installed, QStringLiteral("TinyASR installed — voice input is ready"));
    emit installed(packId_);
    return;
  }
  currentJob_ = jobs_.at(jobIndex_);
  retryCount_ = 0;
  beginCurrentJob();
}

void TinyAsrModelManager::beginCurrentJob()
{
  if (cancelled_) return;
  currentFile_ = currentJob_.fileName;
  const QString downloads = audioDataDir() + QStringLiteral("/.downloads");
  if (!QDir().mkpath(downloads)) {
    fail(QStringLiteral("Could not create the download directory"));
    return;
  }
  cleanupCurrent();
  currentTempPath_ = downloads + QLatin1Char('/') + currentJob_.fileName + QStringLiteral(".part");
  QFile::remove(currentTempPath_);
  output_ = new QFile(currentTempPath_);
  if (!output_->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    const QString error = QStringLiteral("Could not open %1 for writing").arg(currentTempPath_);
    cleanupCurrent();
    fail(error);
    return;
  }
  currentWritten_ = 0;
  writingFailed_ = false;
  QNetworkRequest request(QUrl(tinyAsrFileUrl(currentJob_.remoteFile)));
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
  request.setRawHeader("User-Agent", "LazyCoder/" LAZYCODER_VERSION);
  request.setRawHeader("Accept-Encoding", "identity");
  reply_ = network_->get(request);
  connect(reply_, &QNetworkReply::readyRead, this, [this] {
    if (!reply_ || !output_) return;
    const QByteArray bytes = reply_->readAll();
    if (bytes.isEmpty()) return;
    if (output_->write(bytes) != bytes.size()) {
      writingFailed_ = true;
      reply_->abort();
      return;
    }
    currentWritten_ += bytes.size();
    receivedBytes_ = qMin(totalBytes_, completedBytes_ + currentWritten_);
    emit progressChanged(receivedBytes_, totalBytes_, currentFile_);
  });
  connect(reply_, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64) {
    if (!reply_) return;
    if (received > currentWritten_) currentWritten_ = received;
    receivedBytes_ = qMin(totalBytes_, completedBytes_ + currentWritten_);
    emit progressChanged(receivedBytes_, totalBytes_, currentFile_);
  });
  connect(reply_, &QNetworkReply::finished, this, [this] {
    if (cancelled_ || !reply_) return;
    finishCurrentReply();
  });
  emit progressChanged(receivedBytes_, totalBytes_, currentFile_);
}

void TinyAsrModelManager::finishCurrentReply()
{
  if (!reply_) return;
  QNetworkReply *reply = reply_;
  reply_ = nullptr;
  const QNetworkReply::NetworkError error = reply->error();
  const QString errorText = reply->errorString();
  const QVariant statusAttr = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
  reply->deleteLater();
  if (output_) {
    output_->flush();
    output_->close();
    delete output_;
    output_ = nullptr;
  }
  if (writingFailed_) {
    fail(QStringLiteral("Could not write the downloaded TinyASR file to disk"));
    return;
  }
  if (error != QNetworkReply::NoError
      || (statusAttr.isValid() && statusAttr.toInt() != 200)) {
    const QString detail = error != QNetworkReply::NoError
        ? errorText
        : QStringLiteral("HTTP %1").arg(statusAttr.toInt());
    if (retryCount_ < 2 && !cancelled_) {
      ++retryCount_;
      cleanupCurrent();
      setState(State::Downloading,
               QStringLiteral("Retrying %1 (%2/2)…").arg(currentJob_.fileName).arg(retryCount_));
      QTimer::singleShot(900 * retryCount_, this, [this] {
        if (!cancelled_ && isBusy()) beginCurrentJob();
      });
      return;
    }
    fail(QStringLiteral("Download failed: %1").arg(detail));
    return;
  }
  setState(State::Extracting, QStringLiteral("Installing %1…").arg(currentJob_.fileName));
  QString errorOut;
  if (!decompressCurrent(&errorOut)) {
    fail(errorOut);
    return;
  }
  QFile::remove(currentTempPath_);
  currentTempPath_.clear();
  completedBytes_ += currentJob_.compressedBytes;
  receivedBytes_ = qMin(totalBytes_, completedBytes_);
  emit progressChanged(receivedBytes_, totalBytes_, currentJob_.fileName);
  startNextJob();
}

bool TinyAsrModelManager::decompressCurrent(QString *errorOut)
{
  if (currentTempPath_.isEmpty()) {
    if (errorOut) *errorOut = QStringLiteral("Missing downloaded TinyASR archive");
    return false;
  }
#ifdef LAZYCODER_ZIP_SUPPORT
  gzFile gz = gzopen(currentTempPath_.toLocal8Bit().constData(), "rb");
  if (!gz) {
    if (errorOut) *errorOut = QStringLiteral("Could not read the downloaded TinyASR archive");
    return false;
  }
  QDir().mkpath(audioDataDir());
  QSaveFile out(currentJob_.finalPath);
  if (!out.open(QIODevice::WriteOnly)) {
    gzclose(gz);
    if (errorOut) *errorOut = QStringLiteral("Could not write %1").arg(currentJob_.finalPath);
    return false;
  }
  out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
  QByteArray buffer(64 * 1024, '\0');
  bool ok = true;
  while (true) {
    const int n = gzread(gz, buffer.data(), buffer.size());
    if (n < 0) {
      int errnum = 0;
      const char *message = gzerror(gz, &errnum);
      if (errorOut) *errorOut = QStringLiteral("Could not unpack TinyASR archive: %1")
                                    .arg(QString::fromLocal8Bit(message ? message : "gzip error"));
      ok = false;
      break;
    }
    if (n == 0) break;
    if (out.write(buffer.constData(), n) != n) {
      if (errorOut) *errorOut = QStringLiteral("Could not write %1").arg(currentJob_.finalPath);
      ok = false;
      break;
    }
  }
  gzclose(gz);
  if (!ok) {
    out.cancelWriting();
    return false;
  }
  if (!out.commit()) {
    if (errorOut) *errorOut = QStringLiteral("Could not install %1").arg(currentJob_.finalPath);
    return false;
  }
  return true;
#else
  Q_UNUSED(errorOut);
  return false;
#endif
}

void TinyAsrModelManager::fail(const QString &error)
{
  cleanupCurrent();
  errorString_ = error;
  currentFile_.clear();
  setState(State::Failed, error);
  emit failed(error);
}

} // namespace lazycoder::audio
