#include "audio/audioservice.h"

#include "audio/tinyasrengine.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMetaObject>
#include <QProcess>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QVector>

#include <cmath>
#include <memory>

namespace lazycoder::audio {

namespace {

constexpr int kSampleRate = 16000;
constexpr int kFeedSamples = 1600;         // 100 ms of 16 kHz mono audio
constexpr int kDetectMinSamples = 25600;   // 1.6 s before first language ID attempt
constexpr int kDetectStepSamples = 12800;  // retry every 0.8 s until confident
constexpr int kDetectCommitSamples = 51200;// 3.2 s: accept any valid LID hit
constexpr int kDetectMaxBufferSamples = 30 * kSampleRate; // tinylid inspects at most 30 s
constexpr float kDetectConfidenceThreshold = 0.35f;
constexpr int kMaxCachedEngines = 4;
constexpr int kIdleUnloadMs = 180000;

struct CaptureCommand {
  QString program;
  QStringList arguments;
};

bool buildCaptureCommand(CaptureCommand *command, QString *error)
{
  const auto have = [](const QString &name) {
    return !QStandardPaths::findExecutable(name).isEmpty();
  };
#if defined(Q_OS_LINUX)
  if (have(QStringLiteral("parecord"))) {
    command->program = QStringLiteral("parecord");
    command->arguments = {QStringLiteral("--raw"), QStringLiteral("--format=s16le"),
                          QStringLiteral("--rate=16000"), QStringLiteral("--channels=1"),
                          QStringLiteral("--latency-msec=20")};
    return true;
  }
  if (have(QStringLiteral("pw-record"))) {
    command->program = QStringLiteral("pw-record");
    command->arguments = {QStringLiteral("--format"), QStringLiteral("s16"),
                          QStringLiteral("--rate"), QStringLiteral("16000"),
                          QStringLiteral("--channels"), QStringLiteral("1"), QStringLiteral("-")};
    return true;
  }
  if (have(QStringLiteral("arecord"))) {
    command->program = QStringLiteral("arecord");
    command->arguments = {QStringLiteral("-q"), QStringLiteral("-f"), QStringLiteral("S16_LE"),
                          QStringLiteral("-r"), QStringLiteral("16000"), QStringLiteral("-c"),
                          QStringLiteral("1"), QStringLiteral("-t"), QStringLiteral("raw")};
    return true;
  }
  if (have(QStringLiteral("ffmpeg"))) {
    command->program = QStringLiteral("ffmpeg");
    command->arguments = {QStringLiteral("-hide_banner"), QStringLiteral("-loglevel"),
                          QStringLiteral("error"), QStringLiteral("-f"), QStringLiteral("pulse"),
                          QStringLiteral("-i"), QStringLiteral("default"), QStringLiteral("-ac"),
                          QStringLiteral("1"), QStringLiteral("-ar"), QStringLiteral("16000"),
                          QStringLiteral("-f"), QStringLiteral("s16le"), QStringLiteral("-")};
    return true;
  }
#elif defined(Q_OS_MACOS)
  if (have(QStringLiteral("ffmpeg"))) {
    command->program = QStringLiteral("ffmpeg");
    command->arguments = {QStringLiteral("-hide_banner"), QStringLiteral("-loglevel"),
                          QStringLiteral("error"), QStringLiteral("-f"), QStringLiteral("avfoundation"),
                          QStringLiteral("-i"), QStringLiteral(":0"), QStringLiteral("-ac"),
                          QStringLiteral("1"), QStringLiteral("-ar"), QStringLiteral("16000"),
                          QStringLiteral("-f"), QStringLiteral("s16le"), QStringLiteral("-")};
    return true;
  }
#elif defined(Q_OS_WIN)
  if (have(QStringLiteral("ffmpeg"))) {
    command->program = QStringLiteral("ffmpeg");
    command->arguments = {QStringLiteral("-hide_banner"), QStringLiteral("-loglevel"),
                          QStringLiteral("error"), QStringLiteral("-f"), QStringLiteral("dshow"),
                          QStringLiteral("-i"), QStringLiteral("audio=default"), QStringLiteral("-ac"),
                          QStringLiteral("1"), QStringLiteral("-ar"), QStringLiteral("16000"),
                          QStringLiteral("-f"), QStringLiteral("s16le"), QStringLiteral("-")};
    return true;
  }
#endif
  if (error)
    *error = QStringLiteral("No microphone capture backend found. Install PulseAudio/PipeWire "
                            "tools (parecord or pw-record) or ffmpeg.");
  return false;
}

} // namespace

class AudioDictationWorker : public QObject {
public:
  explicit AudioDictationWorker(AudioService *service)
      : QObject(nullptr), service_(service)
  {
    idleTimer_ = new QTimer(this);
    idleTimer_->setSingleShot(true);
    idleTimer_->setInterval(kIdleUnloadMs);
    connect(idleTimer_, &QTimer::timeout, this, [this] {
      if (!listening_ && !finishing_) unloadAll();
    });
  }

  ~AudioDictationWorker() override
  {
    stopCapture();
    unloadAll();
  }

  void start(quint64 token, const QStringList &packIds, const QString &primaryPackId,
             const QString &language, const QString &computeMode, const HardwareInfo &hardware)
  {
    activeToken_ = token;
    listening_ = false;
    finishing_ = false;
    awaitingLanguage_ = false;
    activeEngine_ = nullptr;
    activePackId_.clear();
    lastStderr_.clear();
    pcmResidual_.clear();
    pendingSamples_.clear();
    detectBuffer_.clear();
    nextDetectAtSamples_ = kDetectMinSamples;
    lastCommitted_.clear();
    lastPartial_.clear();
    idleTimer_->stop();

    if (!isTinyAsrRuntimeInstalled()) {
      postError(token, QStringLiteral("TinyASR runtime files are not installed yet"));
      return;
    }

    QStringList usable;
    const QStringList normalized = normalizeAudioPackIds(packIds, primaryPackId);
    for (const QString &id : normalized) {
      if (isTinyAsrPackInstalled(id)) usable.append(id);
    }
    if (usable.isEmpty()) {
      postError(token, QStringLiteral("None of the selected TinyASR language packs are installed yet"));
      return;
    }

    usablePacks_ = usable;
    primaryPackId_ = usable.contains(primaryPackId) ? primaryPackId : usable.first();
    candidateLanguages_ = languagesForPacks(usablePacks_);
    currentCompute_ = computeMode;
    const ComputeMode mode = computeModeFromKey(computeMode);
    currentThreads_ = recommendedThreadCount(hardware, mode);

    const bool autoMode = isAudioLanguageAuto(language)
        || (usablePacks_.size() > 1 && language.trimmed().isEmpty());

    if (autoMode && candidateLanguages_.size() > 1) {
      postState(token, AudioService::DictationState::Loading, QStringLiteral("Loading language detector…"));
      if (!lidDetector_.isLoaded()) {
        QString lidError;
        if (!lidDetector_.load(currentThreads_, &lidError)) {
          // Graceful fallback to primary pack's first language if tinylid cannot load.
          const QString fallbackLang = fallbackLanguageForPrimary();
          if (!startSessionForLanguage(fallbackLang, &lidError)) {
            postError(token, lidError);
            return;
          }
        } else {
          awaitingLanguage_ = true;
        }
      } else {
        lidDetector_.setThreads(currentThreads_);
        awaitingLanguage_ = true;
      }
      if (awaitingLanguage_) {
        currentLanguage_ = QStringLiteral("auto");
        // Preload primary pack engine if nothing is cached yet so switching is snappier.
        if (engines_.isEmpty()) {
          QString ignored;
          loadOrGetEngine(primaryPackId_, &ignored);
        }
      }
    } else {
      postState(token, AudioService::DictationState::Loading, QStringLiteral("Loading TinyASR model…"));
      QString targetLang = isAudioLanguageAuto(language) ? fallbackLanguageForPrimary() : language;
      QString error;
      if (!startSessionForLanguage(targetLang, &error)) {
        postError(token, error);
        return;
      }
    }

    listening_ = true;
    if (!startCapture()) {
      if (activeEngine_) activeEngine_->finishSession();
      activeEngine_ = nullptr;
      listening_ = false;
      awaitingLanguage_ = false;
      detectBuffer_.clear();
      postError(token, captureError_.isEmpty() ? QStringLiteral("Could not open the microphone") : captureError_);
      return;
    }
    if (awaitingLanguage_) {
      postDetectedLanguage(token, QStringLiteral("auto"), QString());
      postState(token, AudioService::DictationState::Listening,
                QStringLiteral("Listening · Auto-detecting language…"));
    } else {
      postDetectedLanguage(token, currentLanguage_, activePackId_);
      postState(token, AudioService::DictationState::Listening,
                QStringLiteral("Listening · %1").arg(languageDisplayName(currentLanguage_)));
    }
  }

  void stop(quint64 token)
  {
    if (token != activeToken_ || finishing_) return;
    if (!listening_) return;
    finishRecording();
  }

  void cancel()
  {
    stopCapture();
    listening_ = false;
    finishing_ = false;
    awaitingLanguage_ = false;
    pcmResidual_.clear();
    pendingSamples_.clear();
    detectBuffer_.clear();
    if (activeEngine_) activeEngine_->finishSession();
    activeEngine_ = nullptr;
    idleTimer_->stop();
  }

  void shutdown()
  {
    cancel();
    unloadAll();
  }

private:
  void postState(quint64 token, AudioService::DictationState state, const QString &message)
  {
    QMetaObject::invokeMethod(service_, [service = service_, token, state, message] {
      service->workerState(token, state, message);
    }, Qt::QueuedConnection);
  }

  void postDetectedLanguage(quint64 token, const QString &languageCode, const QString &packId)
  {
    QMetaObject::invokeMethod(service_, [service = service_, token, languageCode, packId] {
      service->workerDetectedLanguage(token, languageCode, packId);
    }, Qt::QueuedConnection);
  }

  void unloadAll()
  {
    if (activeEngine_) {
      activeEngine_->finishSession();
      activeEngine_ = nullptr;
    }
    activePackId_.clear();
    engines_.clear();
    engineOrder_.clear();
    lidDetector_.unload();
  }

  QString fallbackLanguageForPrimary() const
  {
    const QStringList langs = languagesForPacks({primaryPackId_});
    if (!langs.isEmpty()) return langs.first();
    return candidateLanguages_.isEmpty() ? QStringLiteral("en") : candidateLanguages_.first();
  }

  TinyAsrEngine *loadOrGetEngine(const QString &packId, QString *error)
  {
    auto it = engines_.find(packId);
    if (it != engines_.end() && it.value() && it.value()->isLoaded()) {
      it.value()->setThreads(currentThreads_);
      engineOrder_.removeAll(packId);
      engineOrder_.append(packId);
      return it.value().get();
    }
    while (engines_.size() >= kMaxCachedEngines && !engineOrder_.isEmpty()) {
      const QString oldest = engineOrder_.takeFirst();
      if (engines_.value(oldest).get() == activeEngine_) {
        activeEngine_->finishSession();
        activeEngine_ = nullptr;
      }
      engines_.remove(oldest);
    }
    auto engine = std::make_shared<TinyAsrEngine>();
    if (!engine->load(packId, currentThreads_, error)) return nullptr;
    TinyAsrEngine *ptr = engine.get();
    engines_.insert(packId, std::move(engine));
    engineOrder_.removeAll(packId);
    engineOrder_.append(packId);
    return ptr;
  }

  bool startSessionForLanguage(const QString &language, QString *error)
  {
    QString targetPack = packForLanguage(language, usablePacks_);
    if (targetPack.isEmpty()) targetPack = primaryPackId_;
    TinyAsrEngine *engine = loadOrGetEngine(targetPack, error);
    if (!engine) return false;
    const QString resolved = engine->resolveLanguage(language);
    const QString chosenLang = resolved.isEmpty()
        ? (engine->languages().isEmpty() ? language : engine->languages().first())
        : resolved;
    if (!engine->startSession(chosenLang, false, error)) return false;
    activeEngine_ = engine;
    activePackId_ = targetPack;
    currentLanguage_ = chosenLang;
    return true;
  }

  bool commitDetectedLanguage(const QString &detectedCode)
  {
    QString chosen = detectedCode;
    if (chosen.isEmpty()) chosen = fallbackLanguageForPrimary();
    QString error;
    if (!startSessionForLanguage(chosen, &error)) {
      // Try primary fallback once if the matched pack failed to load.
      const QString fallback = fallbackLanguageForPrimary();
      if (chosen == fallback || !startSessionForLanguage(fallback, &error)) {
        failCapture(error.isEmpty() ? QStringLiteral("Could not start recognition session") : error);
        return false;
      }
    }
    awaitingLanguage_ = false;
    postDetectedLanguage(activeToken_, currentLanguage_, activePackId_);
    postState(activeToken_, AudioService::DictationState::Listening,
              QStringLiteral("Listening · %1").arg(languageDisplayName(currentLanguage_)));

    // Replay buffered opening audio so no words spoken during detection are lost.
    QVector<float> replay = std::move(detectBuffer_);
    detectBuffer_.clear();
    int offset = 0;
    while (offset < replay.size() && activeEngine_ && activeEngine_->sessionActive()) {
      const int chunkSize = qMin(kFeedSamples, int(replay.size() - offset));
      const TinyAsrEvents events = activeEngine_->push(replay.constData() + offset, chunkSize);
      publish(events);
      offset += chunkSize;
    }
    return true;
  }

  void postError(quint64 token, const QString &error)
  {
    QMetaObject::invokeMethod(service_, [service = service_, token, error] {
      service->workerError(token, error);
    }, Qt::QueuedConnection);
  }

  void postTranscript(quint64 token, const QString &committed, const QString &partial)
  {
    QMetaObject::invokeMethod(service_, [service = service_, token, committed, partial] {
      service->workerTranscript(token, committed, partial);
    }, Qt::QueuedConnection);
  }

  void postFinal(quint64 token, const QString &text)
  {
    QMetaObject::invokeMethod(service_, [service = service_, token, text] {
      service->workerFinal(token, text);
    }, Qt::QueuedConnection);
  }

  void postLevel(quint64 token, qreal level)
  {
    QMetaObject::invokeMethod(service_, [service = service_, token, level] {
      service->workerLevel(token, level);
    }, Qt::QueuedConnection);
  }

  bool startCapture()
  {
    captureError_.clear();
    const QString simulationFile = qEnvironmentVariable("LAZYCODER_AUDIO_INPUT_FILE");
    if (!simulationFile.isEmpty()) {
      simFile_ = new QFile(simulationFile, this);
      if (!simFile_->open(QIODevice::ReadOnly)) {
        captureError_ = QStringLiteral("Could not open audio input file %1").arg(simulationFile);
        delete simFile_;
        simFile_ = nullptr;
        return false;
      }
      simTimer_ = new QTimer(this);
      const int interval = qEnvironmentVariableIntValue("LAZYCODER_AUDIO_INPUT_INTERVAL_MS");
      simTimer_->setInterval(interval > 0 ? interval : 10);
      connect(simTimer_, &QTimer::timeout, this, [this] {
        if (!simFile_ || !listening_ || finishing_) return;
        const QByteArray bytes = simFile_->read(3200); // 100 ms of s16le mono, 10x realtime
        if (!bytes.isEmpty()) processPcm(bytes);
        if (bytes.size() < 3200 && simFile_->atEnd()) {
          finishRecording();
        }
      });
      simTimer_->start();
      return true;
    }
    CaptureCommand command;
    if (!buildCaptureCommand(&command, &captureError_)) return false;
    process_ = new QProcess(this);
    process_->setProgram(command.program);
    process_->setArguments(command.arguments);
    process_->setProcessChannelMode(QProcess::SeparateChannels);
    connect(process_, &QProcess::readyReadStandardOutput, this, [this] {
      if (!process_) return;
      const QByteArray bytes = process_->readAllStandardOutput();
      if (!bytes.isEmpty()) processPcm(bytes);
    });
    connect(process_, &QProcess::readyReadStandardError, this, [this] {
      if (!process_) return;
      lastStderr_ += QString::fromLocal8Bit(process_->readAllStandardError());
      if (lastStderr_.size() > 2048) lastStderr_ = lastStderr_.right(2048);
    });
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
      if (!process_ || !listening_ || finishing_) return;
      if (error == QProcess::FailedToStart) {
        failCapture(QStringLiteral("Microphone capture could not start (%1)").arg(process_->errorString()));
      }
    });
    connect(process_, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int exitCode, QProcess::ExitStatus status) {
              if (!process_ || !listening_ || finishing_) return;
              if (status != QProcess::NormalExit || exitCode != 0) {
                const QString detail = lastStderr_.trimmed().section(QLatin1Char('\n'), -1);
                failCapture(detail.isEmpty()
                                ? QStringLiteral("Microphone capture stopped unexpectedly (exit %1)").arg(exitCode)
                                : QStringLiteral("Microphone capture failed: %1").arg(detail));
              }
            });
    process_->start();
    if (!process_->waitForStarted(1500)) {
      captureError_ = QStringLiteral("Could not start microphone capture (%1)").arg(process_->errorString());
      cleanupProcess();
      return false;
    }
    return true;
  }

  void cleanupProcess()
  {
    if (!process_) return;
    QProcess *process = process_;
    process_ = nullptr;
    process->disconnect(this);
    if (process->state() != QProcess::NotRunning) {
      process->terminate();
      if (!process->waitForFinished(350)) {
        process->kill();
        process->waitForFinished(350);
      }
    }
    process->deleteLater();
  }

  void stopCapture()
  {
    if (simTimer_) {
      simTimer_->stop();
      simTimer_->deleteLater();
      simTimer_ = nullptr;
    }
    if (simFile_) {
      simFile_->close();
      simFile_->deleteLater();
      simFile_ = nullptr;
    }
    cleanupProcess();
  }

  void failCapture(const QString &error)
  {
    stopCapture();
    listening_ = false;
    finishing_ = false;
    awaitingLanguage_ = false;
    pendingSamples_.clear();
    detectBuffer_.clear();
    pcmResidual_.clear();
    if (activeEngine_) activeEngine_->finishSession();
    activeEngine_ = nullptr;
    idleTimer_->start();
    postError(activeToken_, error);
  }

  void processPcm(const QByteArray &bytes)
  {
    if (!listening_ || finishing_) return;
    pcmResidual_.append(bytes);
    const int count = pcmResidual_.size() / 2;
    if (count <= 0) return;
    QVector<float> samples(count);
    double energy = 0.0;
    const uchar *raw = reinterpret_cast<const uchar *>(pcmResidual_.constData());
    for (int i = 0; i < count; ++i) {
      const qint16 value = qint16(quint16(raw[i * 2]) | (quint16(raw[i * 2 + 1]) << 8));
      const float sample = float(value) / 32768.0f;
      samples[i] = sample;
      energy += double(sample) * double(sample);
    }
    if (pcmResidual_.size() % 2 != 0) pcmResidual_ = pcmResidual_.right(1);
    else pcmResidual_.clear();
    const double rms = std::sqrt(energy / qMax(1, count));
    const qreal level = qBound<qreal>(0.0, rms * 9.0, 1.0);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - lastLevelMs_ >= 30) {
      lastLevelMs_ = now;
      postLevel(activeToken_, level);
    }
    pendingSamples_ += samples;
    if (awaitingLanguage_) {
      detectBuffer_ += pendingSamples_;
      pendingSamples_.clear();
      if (detectBuffer_.size() > kDetectMaxBufferSamples) {
        detectBuffer_.remove(0, detectBuffer_.size() - kDetectMaxBufferSamples);
        nextDetectAtSamples_ = qMin(nextDetectAtSamples_, int(detectBuffer_.size()));
      }
      if (detectBuffer_.size() >= nextDetectAtSamples_) {
        float confidence = 0.0f;
        const QString detected = lidDetector_.detect(detectBuffer_.constData(),
                                                     int(detectBuffer_.size()),
                                                     candidateLanguages_, &confidence);
        if (!detected.isEmpty()
            && (confidence >= kDetectConfidenceThreshold
                || detectBuffer_.size() >= kDetectCommitSamples)) {
          if (!commitDetectedLanguage(detected)) return;
        } else {
          nextDetectAtSamples_ = int(detectBuffer_.size()) + kDetectStepSamples;
        }
      }
      return;
    }
    while (pendingSamples_.size() >= kFeedSamples) {
      feedChunk(pendingSamples_.mid(0, kFeedSamples));
      pendingSamples_.remove(0, kFeedSamples);
    }
  }

  void feedChunk(const QVector<float> &chunk)
  {
    if (chunk.isEmpty() || !activeEngine_ || !activeEngine_->sessionActive()) return;
    const TinyAsrEvents events = activeEngine_->push(chunk.constData(), chunk.size());
    publish(events);
  }

  void publish(const TinyAsrEvents &events)
  {
    if (events.committedText != lastCommitted_ || events.partialText != lastPartial_) {
      lastCommitted_ = events.committedText;
      lastPartial_ = events.partialText;
      postTranscript(activeToken_, lastCommitted_, lastPartial_);
    }
  }

  void flushPending()
  {
    if (!pendingSamples_.isEmpty() && activeEngine_ && activeEngine_->sessionActive()) {
      feedChunk(pendingSamples_);
      pendingSamples_.clear();
    }
  }

  void finishRecording()
  {
    if (finishing_ || !listening_) return;
    listening_ = false;
    finishing_ = true;
    stopCapture();
    if (awaitingLanguage_) {
      if (!pendingSamples_.isEmpty()) {
        detectBuffer_ += pendingSamples_;
        pendingSamples_.clear();
      }
      float confidence = 0.0f;
      const QString detected = detectBuffer_.isEmpty()
          ? QString()
          : lidDetector_.detect(detectBuffer_.constData(), int(detectBuffer_.size()),
                                candidateLanguages_, &confidence);
      if (!commitDetectedLanguage(detected)) return;
    }
    flushPending();
    if (activeEngine_ && activeEngine_->sessionActive()) {
      const TinyAsrEvents finalEvents = activeEngine_->finish();
      lastCommitted_ = finalEvents.committedText;
    }
    activeEngine_ = nullptr;
    lastPartial_.clear();
    postTranscript(activeToken_, lastCommitted_, QString());
    postFinal(activeToken_, lastCommitted_);
    postLevel(activeToken_, 0.0);
    postState(activeToken_, AudioService::DictationState::Idle, QStringLiteral("Voice input stopped"));
    finishing_ = false;
    idleTimer_->start();
  }

  AudioService *service_ = nullptr;
  QHash<QString, std::shared_ptr<TinyAsrEngine>> engines_;
  QStringList engineOrder_;
  TinyAsrEngine *activeEngine_ = nullptr;
  TinyLidDetector lidDetector_;
  QProcess *process_ = nullptr;
  QTimer *simTimer_ = nullptr;
  QFile *simFile_ = nullptr;
  QTimer *idleTimer_ = nullptr;
  QByteArray pcmResidual_;
  QVector<float> pendingSamples_;
  QVector<float> detectBuffer_;
  QStringList usablePacks_;
  QStringList candidateLanguages_;
  QString primaryPackId_;
  QString activePackId_;
  QString lastCommitted_;
  QString lastPartial_;
  QString lastStderr_;
  QString captureError_;
  QString currentLanguage_;
  QString currentCompute_;
  quint64 activeToken_ = 0;
  qint64 lastLevelMs_ = 0;
  int currentThreads_ = 4;
  int nextDetectAtSamples_ = kDetectMinSamples;
  bool awaitingLanguage_ = false;
  bool listening_ = false;
  bool finishing_ = false;
};

AudioService &AudioService::instance()
{
  static AudioService *service = new AudioService();
  return *service;
}

AudioService::AudioService(QObject *parent) : QObject(parent)
{
  prefs_ = loadAudioPreferences();
  manager_ = new TinyAsrModelManager(this);
  connect(manager_, &TinyAsrModelManager::stateChanged, this, &AudioService::downloadStateChanged);
  connect(manager_, &TinyAsrModelManager::progressChanged, this, &AudioService::downloadProgress);
  connect(manager_, &TinyAsrModelManager::installed, this, [this](const QString &packId) {
    prefs_.accepted = true;
    saveAudioPreferences(prefs_);
    emit downloadInstalled(packId);
  });
  connect(manager_, &TinyAsrModelManager::failed, this, &AudioService::downloadFailed);
  connect(manager_, &TinyAsrModelManager::cancelled, this, &AudioService::downloadCancelled);

  thread_ = new QThread(this);
  thread_->setObjectName(QStringLiteral("TinyAsrAudio"));
  worker_ = new AudioDictationWorker(this);
  worker_->moveToThread(thread_);
  connect(thread_, &QThread::finished, worker_, &QObject::deleteLater);
  thread_->start();
  if (QCoreApplication::instance()) {
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, [this] {
      cancelInstall();
      shutdownWorker();
    });
  }
}

AudioService::~AudioService()
{
  shutdownWorker();
}

void AudioService::shutdownWorker()
{
  if (!thread_) return;
  if (thread_->isRunning() && worker_) {
    QMetaObject::invokeMethod(worker_, [worker = worker_] { worker->shutdown(); }, Qt::BlockingQueuedConnection);
  }
  thread_->quit();
  thread_->wait(3000);
  worker_ = nullptr;
  thread_ = nullptr;
}

HardwareInfo AudioService::hardware() const
{
  if (!hardwareLoaded_) {
    hardware_ = detectHardware();
    hardwareLoaded_ = true;
  }
  return hardware_;
}

AudioPreferences AudioService::preferences() const { return prefs_; }

void AudioService::setPreferences(const AudioPreferences &preferences)
{
  AudioPreferences next = preferences;
  QStringList rawPacks = next.packIds;
  if (!next.packId.trimmed().isEmpty() && !rawPacks.contains(next.packId.trimmed())) {
    if (rawPacks.isEmpty()) rawPacks.append(next.packId.trimmed());
    else rawPacks.prepend(next.packId.trimmed());
  }
  next.packIds = normalizeAudioPackIds(rawPacks, next.packId);
  if (!next.packIds.isEmpty()) next.packId = next.packIds.first();

  const QStringList allLanguages = languagesForPacks(next.packIds);
  if (isAudioLanguageAuto(next.language)) {
    next.language = QStringLiteral("auto");
  } else {
    QString matched;
    for (const QString &code : allLanguages) {
      if (code.compare(next.language, Qt::CaseInsensitive) == 0) {
        matched = code;
        break;
      }
    }
    if (!matched.isEmpty()) {
      next.language = matched;
    } else if (next.packIds.size() > 1) {
      next.language = QStringLiteral("auto");
    } else if (!allLanguages.isEmpty()) {
      next.language = allLanguages.first();
    }
  }
  const QString mode = next.computeMode.toLower();
  next.computeMode = (mode == QStringLiteral("gpu") || mode == QStringLiteral("hybrid"))
      ? mode : QStringLiteral("cpu");
  prefs_ = next;
  saveAudioPreferences(prefs_);
}

void AudioService::installModel(const QString &packId, const QString &language, const QString &computeMode)
{
  installModels({packId}, language, computeMode);
}

void AudioService::installModels(const QStringList &packIds, const QString &language,
                                 const QString &computeMode)
{
  AudioPreferences next;
  next.packIds = normalizeAudioPackIds(packIds);
  next.packId = next.packIds.isEmpty() ? QStringLiteral("en-ru-uk") : next.packIds.first();
  next.language = language;
  next.computeMode = computeMode;
  next.accepted = true;
  setPreferences(next);
  if (manager_->isBusy()) return;
  manager_->installPacks(prefs_.packIds);
}

void AudioService::cancelInstall()
{
  if (manager_->isBusy()) manager_->cancel();
}

bool AudioService::isPackInstalled(const QString &packId) const
{
  return isTinyAsrPackInstalled(packId) && isTinyAsrRuntimeInstalled();
}

bool AudioService::areSelectedPacksInstalled() const
{
  return areAllTinyAsrPacksInstalled(prefs_.packIds);
}

bool AudioService::isModelInstalled() const
{
  if (!isTinyAsrRuntimeInstalled()) return false;
  for (const QString &id : normalizeAudioPackIds(prefs_.packIds, prefs_.packId)) {
    if (isTinyAsrPackInstalled(id)) return true;
  }
  return false;
}

void AudioService::setDictationState(DictationState state, const QString &message)
{
  dictationState_ = state;
  emit dictationStateChanged(state, message);
}

void AudioService::startDictation()
{
  if (dictationState_ != DictationState::Idle) return;
  if (!isModelInstalled()) {
    lastError_ = QStringLiteral("TinyASR model is not installed");
    emit errorOccurred(lastError_);
    return;
  }
  ++dictationToken_;
  liveCommitted_.clear();
  livePartial_.clear();
  detectedLanguage_.clear();
  detectedPackId_.clear();
  level_ = 0.0;
  lastError_.clear();
  setDictationState(DictationState::Loading, QStringLiteral("Preparing TinyASR…"));
  const quint64 token = dictationToken_;
  const AudioPreferences prefs = prefs_;
  const HardwareInfo hw = hardware();
  if (worker_) {
    QMetaObject::invokeMethod(worker_, [worker = worker_, token, prefs, hw] {
      worker->start(token, prefs.packIds, prefs.packId, prefs.language, prefs.computeMode, hw);
    }, Qt::QueuedConnection);
  }
}

void AudioService::stopDictation()
{
  if (dictationState_ != DictationState::Loading && dictationState_ != DictationState::Listening) return;
  setDictationState(DictationState::Stopping, QStringLiteral("Finishing transcription…"));
  const quint64 token = dictationToken_;
  if (worker_) {
    QMetaObject::invokeMethod(worker_, [worker = worker_, token] { worker->stop(token); }, Qt::QueuedConnection);
  }
}

void AudioService::cancelDictation()
{
  if (dictationState_ == DictationState::Idle) return;
  ++dictationToken_;
  if (worker_) {
    QMetaObject::invokeMethod(worker_, [worker = worker_] { worker->cancel(); }, Qt::QueuedConnection);
  }
  liveCommitted_.clear();
  livePartial_.clear();
  detectedLanguage_.clear();
  detectedPackId_.clear();
  level_ = 0.0;
  setDictationState(DictationState::Idle, QStringLiteral("Voice input cancelled"));
  emit dictationCancelled();
}

void AudioService::unloadEngine()
{
  if (!worker_ || dictationState_ != DictationState::Idle) return;
  QMetaObject::invokeMethod(worker_, [worker = worker_] { worker->cancel(); }, Qt::QueuedConnection);
}

void AudioService::workerState(quint64 token, DictationState state, const QString &message)
{
  if (token != dictationToken_) return;
  setDictationState(state, message);
}

void AudioService::workerDetectedLanguage(quint64 token, const QString &languageCode,
                                          const QString &packId)
{
  if (token != dictationToken_) return;
  detectedLanguage_ = languageCode;
  detectedPackId_ = packId;
  emit detectedLanguageChanged(languageCode, packId);
}

void AudioService::workerTranscript(quint64 token, const QString &committed, const QString &partial)
{
  if (token != dictationToken_) return;
  liveCommitted_ = committed;
  livePartial_ = partial;
  emit transcriptChanged(committed, partial);
}

void AudioService::workerFinal(quint64 token, const QString &text)
{
  if (token != dictationToken_) return;
  liveCommitted_ = text;
  livePartial_.clear();
  emit transcriptChanged(text, QString());
  emit finalTranscript(text);
}

void AudioService::workerLevel(quint64 token, qreal level)
{
  if (token != dictationToken_) return;
  level_ = level;
  emit levelChanged(level);
}

void AudioService::workerError(quint64 token, const QString &error)
{
  if (token != dictationToken_) return;
  lastError_ = error;
  liveCommitted_.clear();
  livePartial_.clear();
  level_ = 0.0;
  setDictationState(DictationState::Idle, error);
  emit errorOccurred(error);
}

} // namespace lazycoder::audio
