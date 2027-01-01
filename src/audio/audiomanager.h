// Downloads and atomically installs TinyASR model packs from Hugging Face.
#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>

class QFile;
class QNetworkAccessManager;
class QNetworkReply;

namespace lazycoder::audio {

class TinyAsrModelManager : public QObject {
  Q_OBJECT
public:
  enum class State { Idle, Downloading, Extracting, Installed, Failed, Cancelled };
  Q_ENUM(State)

  explicit TinyAsrModelManager(QObject *parent = nullptr);
  ~TinyAsrModelManager() override;

  State state() const { return state_; }
  bool isBusy() const { return state_ == State::Downloading || state_ == State::Extracting; }
  QString packId() const { return packId_; }
  QStringList packIds() const { return packIds_; }
  QString currentFile() const { return currentFile_; }
  QString errorString() const { return errorString_; }
  qint64 receivedBytes() const { return receivedBytes_; }
  qint64 totalBytes() const { return totalBytes_; }

  void install(const QString &packId);
  void installPacks(const QStringList &packIds);
  void cancel();

signals:
  void stateChanged(lazycoder::audio::TinyAsrModelManager::State state, const QString &message);
  void progressChanged(qint64 received, qint64 total, const QString &fileName);
  void installed(const QString &packId);
  void failed(const QString &error);
  void cancelled();

private:
  struct Job {
    QString fileName;
    QString remoteFile;
    QString finalPath;
    qint64 compressedBytes = 0;
  };

  void startNextJob();
  void beginCurrentJob();
  void finishCurrentReply();
  void fail(const QString &error);
  void cleanupCurrent();
  void setState(State state, const QString &message = QString());
  bool decompressCurrent(QString *errorOut);

  QNetworkAccessManager *network_ = nullptr;
  QPointer<QNetworkReply> reply_;
  QFile *output_ = nullptr;
  QVector<Job> jobs_;
  int jobIndex_ = -1;
  int retryCount_ = 0;
  Job currentJob_;
  QString packId_;
  QStringList packIds_;
  QString currentFile_;
  QString errorString_;
  QString currentTempPath_;
  State state_ = State::Idle;
  qint64 completedBytes_ = 0;
  qint64 currentWritten_ = 0;
  qint64 totalBytes_ = 0;
  qint64 receivedBytes_ = 0;
  bool cancelled_ = false;
  bool writingFailed_ = false;
};

} // namespace lazycoder::audio
