// Shared voice-input service: model download, TinyASR worker thread, and live
// dictation state consumed by every Composer (harness + IDE built-in chat).
#pragma once

#include "audio/audiohardware.h"
#include "audio/audiomanager.h"
#include "audio/audiomodels.h"

#include <QObject>
#include <QString>
#include <QtGlobal>

class QThread;

namespace lazycoder::audio {

class AudioDictationWorker;

class AudioService : public QObject {
  Q_OBJECT
public:
  enum class DictationState { Idle, Loading, Listening, Stopping };
  Q_ENUM(DictationState)

  static AudioService &instance();

  HardwareInfo hardware() const;
  AudioPreferences preferences() const;
  void setPreferences(const AudioPreferences &preferences);

  void installModel(const QString &packId, const QString &language, const QString &computeMode);
  void installModels(const QStringList &packIds, const QString &language, const QString &computeMode);
  void cancelInstall();
  bool isModelInstalled() const;
  bool areSelectedPacksInstalled() const;
  bool isPackInstalled(const QString &packId) const;
  TinyAsrModelManager *modelManager() const { return manager_; }

  DictationState dictationState() const { return dictationState_; }
  bool isDictating() const { return dictationState_ != DictationState::Idle; }
  bool isListening() const { return dictationState_ == DictationState::Listening; }
  QString liveCommitted() const { return liveCommitted_; }
  QString livePartial() const { return livePartial_; }
  QString detectedLanguage() const { return detectedLanguage_; }
  QString detectedPackId() const { return detectedPackId_; }
  qreal level() const { return level_; }
  QString lastError() const { return lastError_; }

  void startDictation();
  void stopDictation();
  void cancelDictation();
  void unloadEngine();

signals:
  void downloadStateChanged(lazycoder::audio::TinyAsrModelManager::State state, const QString &message);
  void downloadProgress(qint64 received, qint64 total, const QString &fileName);
  void downloadInstalled(const QString &packId);
  void downloadFailed(const QString &error);
  void downloadCancelled();
  void dictationStateChanged(lazycoder::audio::AudioService::DictationState state, const QString &message);
  void detectedLanguageChanged(const QString &languageCode, const QString &packId);
  void transcriptChanged(const QString &committed, const QString &partial);
  void finalTranscript(const QString &text);
  void levelChanged(qreal level);
  void errorOccurred(const QString &error);
  void dictationCancelled();

private:
  friend class AudioDictationWorker;

  explicit AudioService(QObject *parent = nullptr);
  ~AudioService() override;

  void setDictationState(DictationState state, const QString &message);
  void workerState(quint64 token, DictationState state, const QString &message);
  void workerDetectedLanguage(quint64 token, const QString &languageCode, const QString &packId);
  void workerTranscript(quint64 token, const QString &committed, const QString &partial);
  void workerFinal(quint64 token, const QString &text);
  void workerLevel(quint64 token, qreal level);
  void workerError(quint64 token, const QString &error);
  void shutdownWorker();

  AudioPreferences prefs_;
  mutable bool hardwareLoaded_ = false;
  mutable HardwareInfo hardware_;
  TinyAsrModelManager *manager_ = nullptr;
  QThread *thread_ = nullptr;
  AudioDictationWorker *worker_ = nullptr;
  DictationState dictationState_ = DictationState::Idle;
  quint64 dictationToken_ = 0;
  QString liveCommitted_;
  QString livePartial_;
  QString detectedLanguage_;
  QString detectedPackId_;
  qreal level_ = 0.0;
  QString lastError_;
};

} // namespace lazycoder::audio
