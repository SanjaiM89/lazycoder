#include "audio/audiohardware.h"
#include "audio/audiomodels.h"
#include "audio/audioservice.h"
#include "audio/tinyasrengine.h"
#include "ui/audiowidgets.h"
#include "ui/composer.h"
#include "ui/glassdialog.h"

#include <QtTest>
#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtEndian>

#include <cmath>

using namespace lazycoder;
using namespace lazycoder::audio;

namespace {

bool readWavSamples(const QString &wavPath, QVector<float> *samples, QString *error)
{
  QFile wav(wavPath);
  if (!wav.open(QIODevice::ReadOnly)) {
    if (error) *error = QStringLiteral("Cannot open %1").arg(wavPath);
    return false;
  }
  const QByteArray bytes = wav.readAll();
  if (bytes.size() <= 44) {
    if (error) *error = QStringLiteral("WAV is too small");
    return false;
  }
  int channels = 1;
  int sampleRate = 16000;
  int bits = 16;
  int dataOffset = -1;
  int dataSize = 0;
  int pos = 12;
  while (pos + 8 <= bytes.size()) {
    const QByteArray id = bytes.mid(pos, 4);
    const quint32 size = qFromLittleEndian<quint32>(bytes.constData() + pos + 4);
    if (id == "fmt " && pos + 24 <= bytes.size()) {
      channels = qFromLittleEndian<quint16>(bytes.constData() + pos + 10);
      sampleRate = int(qFromLittleEndian<quint32>(bytes.constData() + pos + 12));
      bits = qFromLittleEndian<quint16>(bytes.constData() + pos + 22);
    } else if (id == "data") {
      dataOffset = pos + 8;
      dataSize = qMin<int>(int(size), bytes.size() - dataOffset);
      break;
    }
    pos += 8 + int(size) + (int(size) & 1);
  }
  if (dataOffset < 0 || dataSize <= 0 || bits != 16 || channels < 1) {
    if (error) *error = QStringLiteral("Unsupported WAV layout");
    return false;
  }
  samples->clear();
  const int frameCount = dataSize / (2 * channels);
  samples->reserve(frameCount);
  for (int i = 0; i < frameCount; ++i) {
    float sum = 0.0f;
    for (int c = 0; c < channels; ++c) {
      const int idx = dataOffset + (i * channels + c) * 2;
      const qint16 value = qint16(quint16(quint8(bytes.at(idx))) | (quint16(quint8(bytes.at(idx + 1))) << 8));
      sum += float(value) / 32768.0f;
    }
    samples->append(sum / channels);
  }
  if (sampleRate != 16000) {
    QVector<float> resampled;
    const int outCount = int(qint64(samples->size()) * 16000 / sampleRate);
    resampled.reserve(outCount);
    for (int i = 0; i < outCount; ++i) {
      const double src = double(i) * sampleRate / 16000.0;
      const int i0 = qBound(0, int(src), samples->size() - 1);
      const int i1 = qMin(samples->size() - 1, i0 + 1);
      const float frac = float(src - i0);
      resampled.append((*samples)[i0] * (1.0f - frac) + (*samples)[i1] * frac);
    }
    *samples = resampled;
  }
  return true;
}

bool writeRawS16(const QString &path, const QVector<float> &samples)
{
  QFile out(path);
  if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  QByteArray bytes;
  bytes.resize(samples.size() * 2);
  for (int i = 0; i < samples.size(); ++i) {
    const qint16 value = qint16(qBound(-32768.0f, samples.at(i) * 32768.0f, 32767.0f));
    bytes[i * 2] = char(value & 0xff);
    bytes[i * 2 + 1] = char((quint16(value) >> 8) & 0xff);
  }
  return out.write(bytes) == bytes.size();
}

bool installTestModels(const QString &modelDir, QString *error)
{
  if (!QDir().mkpath(audioDataDir())) {
    if (error) *error = QStringLiteral("Could not create audio data directory");
    return false;
  }
  for (const QString &name : {QStringLiteral("en-ru-uk.tzf"), QStringLiteral("silero_vad.onnx"),
                              QStringLiteral("tinypar.tpar"), QStringLiteral("tinylid.bin")}) {
    const QString src = modelDir + QLatin1Char('/') + name;
    if (!QFileInfo::exists(src)) {
      if (error) *error = QStringLiteral("Missing test model file %1").arg(src);
      return false;
    }
    const QString target = name.endsWith(QStringLiteral(".tzf")) ? audioModelPath(QStringLiteral("en-ru-uk"))
                                                                 : audioSupportPath(name);
    QFile::remove(target);
    if (!QFile::copy(src, target)) {
      if (error) *error = QStringLiteral("Could not copy %1").arg(src);
      return false;
    }
  }
  return true;
}

} // namespace

class TestAudio : public QObject {
  Q_OBJECT
private slots:
  void modelRegistryHasExpectedPacks()
  {
    QVERIFY(!tinyAsrPacks().isEmpty());
    QStringList ids;
    for (const TinyAsrPack &pack : tinyAsrPacks()) {
      QVERIFY(!pack.id.isEmpty());
      QVERIFY(!pack.title.isEmpty());
      QVERIFY(pack.compressedBytes > 1024 * 1024);
      QVERIFY(pack.remoteFile.startsWith(QStringLiteral("models/")));
      QVERIFY(pack.remoteFile.endsWith(QStringLiteral(".tzf.gz")));
      QVERIFY(!pack.languages.isEmpty());
      QVERIFY2(!ids.contains(pack.id), qPrintable(pack.id));
      ids.append(pack.id);
      for (const ModelLanguage &lang : pack.languages) {
        QVERIFY(!lang.code.isEmpty());
        QVERIFY(!lang.name.isEmpty());
      }
    }
    const TinyAsrPack *en = findTinyAsrPack(QStringLiteral("en-ru-uk"));
    QVERIFY(en);
    QCOMPARE(en->languages.first().code, QStringLiteral("en"));
    QCOMPARE(en->compressedBytes, qint64(33400935));
    QCOMPARE(defaultTinyAsrPack(), en);
    QVERIFY(findTinyAsrPack(QStringLiteral("hi-mr-ur")));
    QVERIFY(findTinyAsrPack(QStringLiteral("zh")));
    QVERIFY(tinyAsrModelPageUrl().contains(QStringLiteral("huggingface.co/TelegramMessenger/TinyASR")));
    QVERIFY(tinyAsrFileUrl(en->remoteFile).startsWith(tinyAsrModelPageUrl()));
    QVERIFY(tinyAsrSupportDownloadBytes() > 5 * 1024 * 1024);
    QVERIFY(tinyAsrInstallDownloadBytes(en->id) > tinyAsrPackDownloadBytes(en->id));
    QVERIFY(formatAudioBytes(31 * 1024 * 1024).contains(QStringLiteral("MiB")));
  }

  void hardwareDetectionReportsCpu()
  {
    const HardwareInfo hardware = detectHardware();
    QVERIFY(hardware.logicalCores >= 1);
    QVERIFY(hardware.performanceCores >= 1);
    QVERIFY(!hardware.cpuName.isEmpty());
    QVERIFY(!hardware.simd.isEmpty());
    QVERIFY(!hardware.summary().isEmpty());
    QVERIFY(!hardware.gpuSummary().isEmpty());
    QVERIFY(!computeModeDescription(ComputeMode::Cpu, hardware).isEmpty());
    QVERIFY(!computeModeDescription(ComputeMode::Gpu, hardware).isEmpty());
    QVERIFY(!computeModeDescription(ComputeMode::Hybrid, hardware).isEmpty());
    QVERIFY(recommendedThreadCount(hardware, ComputeMode::Cpu) >= 1);
    QVERIFY(recommendedThreadCount(hardware, ComputeMode::Hybrid) >= 1);
    QCOMPARE(computeModeFromKey(QStringLiteral("gpu")), ComputeMode::Gpu);
    QCOMPARE(computeModeFromKey(QStringLiteral("hybrid")), ComputeMode::Hybrid);
    QCOMPARE(computeModeFromKey(QStringLiteral("cpu")), ComputeMode::Cpu);
    QVERIFY(!tinyAsrGpuSupported());
  }

  void preferencesRoundTripAndValidation()
  {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QByteArray previous = qgetenv("LAZYCODER_USER_DATA");
    qputenv("LAZYCODER_USER_DATA", temp.path().toUtf8());
    const auto restore = qScopeGuard([&previous] {
      if (previous.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
      else qputenv("LAZYCODER_USER_DATA", previous);
    });

    QVERIFY(!isTinyAsrPackInstalled(QStringLiteral("en-ru-uk")));
    QVERIFY(!isTinyAsrRuntimeInstalled());
    QCOMPARE(audioDataDir(), temp.path() + QStringLiteral("/audio/tinyasr"));

    AudioPreferences prefs;
    prefs.packId = QStringLiteral("hi-mr-ur");
    prefs.packIds = {QStringLiteral("hi-mr-ur")};
    prefs.language = QStringLiteral("hi");
    prefs.computeMode = QStringLiteral("hybrid");
    prefs.accepted = true;
    QVERIFY(saveAudioPreferences(prefs));
    const AudioPreferences loaded = loadAudioPreferences();
    QCOMPARE(loaded.packId, prefs.packId);
    QCOMPARE(loaded.packIds, QStringList{QStringLiteral("hi-mr-ur")});
    QCOMPARE(loaded.language, prefs.language);
    QCOMPARE(loaded.computeMode, prefs.computeMode);
    QVERIFY(loaded.accepted);
    QVERIFY(QFile::exists(audioDataDir() + QStringLiteral("/settings.json")));

    // Multi-pack persistence and auto-detect language
    AudioPreferences multi;
    multi.packIds = {QStringLiteral("en-ru-uk"), QStringLiteral("ta-te-kn-ml")};
    multi.packId = QStringLiteral("en-ru-uk");
    multi.language = QStringLiteral("auto");
    multi.computeMode = QStringLiteral("hybrid");
    multi.accepted = true;
    QVERIFY(saveAudioPreferences(multi));
    const AudioPreferences loadedMulti = loadAudioPreferences();
    QCOMPARE(loadedMulti.packIds,
             (QStringList{QStringLiteral("en-ru-uk"), QStringLiteral("ta-te-kn-ml")}));
    QCOMPARE(loadedMulti.packId, QStringLiteral("en-ru-uk"));
    QCOMPARE(loadedMulti.language, QStringLiteral("auto"));
    QVERIFY(isAudioLanguageAuto(loadedMulti.language));

    // Combined helpers
    const QStringList combinedLangs = languagesForPacks(loadedMulti.packIds);
    QVERIFY(combinedLangs.contains(QStringLiteral("en")));
    QVERIFY(combinedLangs.contains(QStringLiteral("ta")));
    QVERIFY(combinedLangs.contains(QStringLiteral("ml")));
    QCOMPARE(packForLanguage(QStringLiteral("ta"), loadedMulti.packIds),
             QStringLiteral("ta-te-kn-ml"));
    QCOMPARE(packForLanguage(QStringLiteral("en"), loadedMulti.packIds),
             QStringLiteral("en-ru-uk"));
    QVERIFY(!areAllTinyAsrPacksInstalled(loadedMulti.packIds));
    QCOMPARE(missingTinyAsrPackIds(loadedMulti.packIds).size(), 2);

    // Download size skips already-installed packs
    const qint64 bothBytes = tinyAsrInstallDownloadBytes(loadedMulti.packIds);
    {
      QVERIFY(QDir().mkpath(audioDataDir()));
      QFile fakePack(audioModelPath(QStringLiteral("en-ru-uk")));
      QVERIFY(fakePack.open(QIODevice::WriteOnly));
      fakePack.resize(2 * 1024 * 1024);
      fakePack.close();
    }
    QCOMPARE(missingTinyAsrPackIds(loadedMulti.packIds),
             QStringList{QStringLiteral("ta-te-kn-ml")});
    QVERIFY(tinyAsrInstallDownloadBytes(loadedMulti.packIds) < bothBytes);

    // Legacy single-pack settings.json migration
    {
      QFile legacy(audioDataDir() + QStringLiteral("/settings.json"));
      QVERIFY(legacy.open(QIODevice::WriteOnly | QIODevice::Truncate));
      legacy.write(R"({"pack":"ta-te-kn-ml","language":"ta","compute":"cpu","accepted":true})");
      legacy.close();
    }
    const AudioPreferences migrated = loadAudioPreferences();
    QCOMPARE(migrated.packId, QStringLiteral("ta-te-kn-ml"));
    QCOMPARE(migrated.packIds, QStringList{QStringLiteral("ta-te-kn-ml")});
    QCOMPARE(migrated.language, QStringLiteral("ta"));
  }

  void composerHasMicNearSendButton()
  {
    Composer composer;
    composer.resize(900, 300);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));

    auto *mic = composer.findChild<MicButton *>(QStringLiteral("audioMicButton"));
    QVERIFY(mic);
    QVERIFY(mic->isVisible());
    QAbstractButton *send = nullptr;
    for (QAbstractButton *button : composer.findChildren<QAbstractButton *>()) {
      if (button->toolTip() == QStringLiteral("Send")) send = button;
    }
    QVERIFY(send);
    QVERIFY2(mic->geometry().right() < send->geometry().left(), "mic should sit immediately left of send");
    QVERIFY2(send->geometry().left() - mic->geometry().right() <= 12, "mic should be adjacent to send");
    QVERIFY(mic->toolTip().contains(QStringLiteral("TinyASR")));
  }

  void waveAndDownloadBarPaint()
  {
    AudioWaveWidget wave;
    wave.resize(180, 26);
    wave.show();
    QVERIFY(QTest::qWaitForWindowExposed(&wave));
    wave.setActive(true);
    wave.setLevel(0.8);
    QTest::qWait(120);
    QVERIFY(!wave.grab().isNull());
    wave.setActive(false);
    QVERIFY(!wave.isActive());

    AudioDownloadBar bar;
    bar.resize(420, 42);
    bar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&bar));
    bar.showProgress(5 * 1024 * 1024, 38 * 1024 * 1024, QStringLiteral("en-ru-uk.tzf"));
    QVERIFY(qAbs(bar.progress() - (5.0 / 38.0)) < 0.01);
    QVERIFY(!bar.grab().isNull());
    bar.showMessage(QStringLiteral("TinyASR installed"), false, true);
    QCOMPARE(bar.progress(), 1.0);

    Composer composer;
    composer.resize(760, 240);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));
    auto *downloadBar = composer.findChild<AudioDownloadBar *>(QStringLiteral("audioDownloadBar"));
    QVERIFY(downloadBar);
    downloadBar->showProgress(12 * 1024 * 1024, 38 * 1024 * 1024, QStringLiteral("en-ru-uk.tzf"));
    QCoreApplication::processEvents();
    QVERIFY(downloadBar->isVisible());
    QVERIFY(!composer.grab().isNull());
    composer.grab().save(QStringLiteral("/tmp/lc-audio-download.png"));
  }

  void audioSetupDialogRendersAndAccepts()
  {
    QWidget host;
    host.resize(1000, 720);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    HardwareInfo hardware = detectHardware();
    AudioPreferences prefs;
    prefs.packId = QStringLiteral("en-ru-uk");
    prefs.packIds = {QStringLiteral("en-ru-uk")};
    prefs.language = QStringLiteral("en");
    prefs.computeMode = QStringLiteral("cpu");

    bool inspected = false;
    QTimer::singleShot(180, &host, [&] {
      GlassDialog *dialog = host.findChild<GlassDialog *>(QStringLiteral("audioSetupDialog"));
      if (!dialog) return;
      auto *packList = dialog->findChild<QListWidget *>(QStringLiteral("audioModelPackList"));
      auto *packSearch = dialog->findChild<QLineEdit *>(QStringLiteral("audioPackSearch"));
      auto *languageCombo = dialog->findChild<QComboBox *>(QStringLiteral("audioLanguageCombo"));
      auto *cpuRow = dialog->findChild<QAbstractButton *>(QStringLiteral("audioCompute_cpu"));
      auto *gpuRow = dialog->findChild<QAbstractButton *>(QStringLiteral("audioCompute_gpu"));
      auto *hybridRow = dialog->findChild<QAbstractButton *>(QStringLiteral("audioCompute_hybrid"));
      auto *accept = dialog->findChild<QAbstractButton *>(QStringLiteral("audioSetupAccept"));
      auto *cancel = dialog->findChild<QAbstractButton *>(QStringLiteral("audioSetupCancel"));
      if (!packList || !packSearch || !languageCombo || !cpuRow || !gpuRow || !hybridRow || !accept || !cancel)
        return;
      if (!dialog->isVisible()) return;
      inspected = true;
      QVERIFY(packList->count() >= 30);
      QVERIFY(languageCombo->count() >= 1);
      QVERIFY(cpuRow->isChecked());
      QVERIFY(accept->text().contains(QStringLiteral("Download")));
      QVERIFY(!dialog->grab().isNull());
      dialog->grab().save(QStringLiteral("/tmp/lc-audio-setup.png"));

      // Filter search finds Tamil pack cleanly
      packSearch->setText(QStringLiteral("tamil"));
      QCoreApplication::processEvents();
      QListWidgetItem *tamilItem = nullptr;
      int visibleCount = 0;
      for (int i = 0; i < packList->count(); ++i) {
        QListWidgetItem *it = packList->item(i);
        if (!it->isHidden()) ++visibleCount;
        if (it->data(Qt::UserRole).toString() == QStringLiteral("ta-te-kn-ml")) tamilItem = it;
      }
      QVERIFY(tamilItem);
      QVERIFY(visibleCount >= 1 && visibleCount < packList->count());
      packSearch->clear();
      QCoreApplication::processEvents();

      // Checking a second pack combines them and switches language to Auto-detect
      tamilItem->setCheckState(Qt::Checked);
      QCoreApplication::processEvents();
      QCOMPARE(languageCombo->currentData().toString(), QStringLiteral("auto"));
      QVERIFY(languageCombo->findData(QStringLiteral("en")) >= 0);
      QVERIFY(languageCombo->findData(QStringLiteral("ta")) >= 0);
      QVERIFY(accept->text().contains(QStringLiteral("2 packs")));
      packList->scrollToItem(tamilItem);
      dialog->repaint();
      QCoreApplication::processEvents();
      dialog->grab().save(QStringLiteral("/tmp/lc-audio-setup-multi.png"));

      hybridRow->click();
      QVERIFY(hybridRow->isChecked());
      accept->click();
    });
    AudioSetupResult result;
    const bool accepted = showAudioSetupDialog(&host, hardware, prefs, false, false, 0.0, &result);
    QVERIFY(inspected);
    QVERIFY(accepted);
    QVERIFY(result.accepted);
    QCOMPARE(result.preferences.packIds.size(), 2);
    QVERIFY(result.preferences.packIds.contains(QStringLiteral("en-ru-uk")));
    QVERIFY(result.preferences.packIds.contains(QStringLiteral("ta-te-kn-ml")));
    QCOMPARE(result.preferences.language, QStringLiteral("auto"));
    QCOMPARE(result.preferences.computeMode, QStringLiteral("hybrid"));

    bool cancelled = false;
    QTimer::singleShot(180, &host, [&] {
      GlassDialog *dialog = host.findChild<GlassDialog *>(QStringLiteral("audioSetupDialog"));
      if (!dialog || !dialog->isVisible()) return;
      auto *cancel = dialog->findChild<QAbstractButton *>(QStringLiteral("audioSetupCancel"));
      if (!cancel) return;
      cancelled = true;
      cancel->click();
    });
    AudioSetupResult denied;
    QVERIFY(!showAudioSetupDialog(&host, hardware, prefs, false, false, 0.0, &denied));
    QVERIFY(cancelled);
    QVERIFY(!denied.accepted);
  }

  void tinyAsrEngineTranscribesSample()
  {
    const QString modelDir = qEnvironmentVariable("LAZYCODER_TINYASR_TEST_MODEL_DIR");
    const QString wavPath = qEnvironmentVariable("LAZYCODER_TINYASR_TEST_WAV");
    if (modelDir.isEmpty() || wavPath.isEmpty())
      QSKIP("Set LAZYCODER_TINYASR_TEST_MODEL_DIR and LAZYCODER_TINYASR_TEST_WAV to run TinyASR inference");
    QVector<float> samples;
    QString error;
    QVERIFY2(readWavSamples(wavPath, &samples, &error), qPrintable(error));
    QVERIFY(!samples.isEmpty());

    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QByteArray previous = qgetenv("LAZYCODER_USER_DATA");
    qputenv("LAZYCODER_USER_DATA", temp.path().toUtf8());
    const auto restore = qScopeGuard([&previous] {
      if (previous.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
      else qputenv("LAZYCODER_USER_DATA", previous);
    });
    QVERIFY2(installTestModels(modelDir, &error), qPrintable(error));

    TinyAsrEngine engine;
    QVERIFY2(engine.load(QStringLiteral("en-ru-uk"), 2, &error), qPrintable(error));
    QVERIFY(engine.languages().contains(QStringLiteral("en")));
    QVERIFY2(engine.startSession(QStringLiteral("en"), false, &error), qPrintable(error));
    for (int offset = 0; offset < samples.size(); offset += 1600) {
      const int count = qMin(1600, samples.size() - offset);
      engine.push(samples.constData() + offset, count);
    }
    const TinyAsrEvents finalEvents = engine.finish();
    const QString transcript = finalEvents.committedText.trimmed();
    QVERIFY2(!transcript.isEmpty(), "TinyASR returned an empty transcript");
    qInfo().noquote() << "TinyASR transcript:" << transcript;
    const QString lower = transcript.toLower();
    QVERIFY2(lower.contains(QStringLiteral("fellow")) || lower.contains(QStringLiteral("country"))
                 || lower.contains(QStringLiteral("ask")),
             qPrintable(transcript));
  }

  void liveDictationPipeline()
  {
    const QString modelDir = qEnvironmentVariable("LAZYCODER_TINYASR_TEST_MODEL_DIR");
    const QString wavPath = qEnvironmentVariable("LAZYCODER_TINYASR_TEST_WAV");
    if (modelDir.isEmpty() || wavPath.isEmpty())
      QSKIP("Set LAZYCODER_TINYASR_TEST_MODEL_DIR and LAZYCODER_TINYASR_TEST_WAV to run TinyASR live pipeline");
    QVector<float> samples;
    QString error;
    QVERIFY2(readWavSamples(wavPath, &samples, &error), qPrintable(error));
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString rawPath = temp.path() + QStringLiteral("/sample.s16le");
    QVERIFY(writeRawS16(rawPath, samples));

    const QByteArray previousData = qgetenv("LAZYCODER_USER_DATA");
    const QByteArray previousInput = qgetenv("LAZYCODER_AUDIO_INPUT_FILE");
    qputenv("LAZYCODER_USER_DATA", temp.path().toUtf8());
    qputenv("LAZYCODER_AUDIO_INPUT_FILE", rawPath.toUtf8());
    const auto restore = qScopeGuard([&] {
      if (previousData.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
      else qputenv("LAZYCODER_USER_DATA", previousData);
      if (previousInput.isEmpty()) qunsetenv("LAZYCODER_AUDIO_INPUT_FILE");
      else qputenv("LAZYCODER_AUDIO_INPUT_FILE", previousInput);
    });
    QVERIFY2(installTestModels(modelDir, &error), qPrintable(error));

    AudioService &service = AudioService::instance();
    AudioPreferences prefs;
    prefs.packId = QStringLiteral("en-ru-uk");
    prefs.language = QStringLiteral("en");
    prefs.computeMode = QStringLiteral("cpu");
    prefs.accepted = true;
    service.setPreferences(prefs);
    QVERIFY(service.isModelInstalled());
    QSignalSpy transcriptSpy(&service, &AudioService::transcriptChanged);
    QSignalSpy finalSpy(&service, &AudioService::finalTranscript);
    QSignalSpy errorSpy(&service, &AudioService::errorOccurred);
    service.startDictation();
    QTRY_VERIFY_WITH_TIMEOUT(finalSpy.count() > 0 || errorSpy.count() > 0, 20000);
    QVERIFY2(errorSpy.isEmpty(), errorSpy.isEmpty() ? "" : qPrintable(errorSpy.first().at(0).toString()));
    QVERIFY(!finalSpy.isEmpty());
    const QString transcript = finalSpy.first().at(0).toString().trimmed();
    qInfo().noquote() << "Live TinyASR transcript:" << transcript;
    QVERIFY(!transcript.isEmpty());
    const QString lower = transcript.toLower();
    QVERIFY2(lower.contains(QStringLiteral("fellow")) || lower.contains(QStringLiteral("country"))
                 || lower.contains(QStringLiteral("ask")),
             qPrintable(transcript));
    QVERIFY(transcriptSpy.count() > 0);
    QTRY_COMPARE_WITH_TIMEOUT(service.dictationState(), AudioService::DictationState::Idle, 5000);
  }

  void composerDictatesIntoInputBar()
  {
    const QString modelDir = qEnvironmentVariable("LAZYCODER_TINYASR_TEST_MODEL_DIR");
    const QString wavPath = qEnvironmentVariable("LAZYCODER_TINYASR_TEST_WAV");
    if (modelDir.isEmpty() || wavPath.isEmpty())
      QSKIP("Set LAZYCODER_TINYASR_TEST_MODEL_DIR and LAZYCODER_TINYASR_TEST_WAV to run Composer dictation");
    QVector<float> samples;
    QString error;
    QVERIFY2(readWavSamples(wavPath, &samples, &error), qPrintable(error));
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString rawPath = temp.path() + QStringLiteral("/sample.s16le");
    QVERIFY(writeRawS16(rawPath, samples));

    const QByteArray previousData = qgetenv("LAZYCODER_USER_DATA");
    const QByteArray previousInput = qgetenv("LAZYCODER_AUDIO_INPUT_FILE");
    const QByteArray previousInterval = qgetenv("LAZYCODER_AUDIO_INPUT_INTERVAL_MS");
    qputenv("LAZYCODER_USER_DATA", temp.path().toUtf8());
    qputenv("LAZYCODER_AUDIO_INPUT_FILE", rawPath.toUtf8());
    qputenv("LAZYCODER_AUDIO_INPUT_INTERVAL_MS", "25");
    const auto restore = qScopeGuard([&] {
      if (previousData.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
      else qputenv("LAZYCODER_USER_DATA", previousData);
      if (previousInput.isEmpty()) qunsetenv("LAZYCODER_AUDIO_INPUT_FILE");
      else qputenv("LAZYCODER_AUDIO_INPUT_FILE", previousInput);
      if (previousInterval.isEmpty()) qunsetenv("LAZYCODER_AUDIO_INPUT_INTERVAL_MS");
      else qputenv("LAZYCODER_AUDIO_INPUT_INTERVAL_MS", previousInterval);
    });
    QVERIFY2(installTestModels(modelDir, &error), qPrintable(error));

    AudioService &service = AudioService::instance();
    AudioPreferences prefs;
    prefs.packId = QStringLiteral("en-ru-uk");
    prefs.language = QStringLiteral("en");
    prefs.computeMode = QStringLiteral("cpu");
    prefs.accepted = true;
    service.setPreferences(prefs);

    Composer composer;
    composer.resize(820, 280);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));
    composer.setText(QStringLiteral("Draft:"));
    QPlainTextEdit *input = composer.findChild<QPlainTextEdit *>();
    QVERIFY(input);
    auto *mic = composer.findChild<MicButton *>(QStringLiteral("audioMicButton"));
    QVERIFY(mic);
    auto *wave = composer.findChild<AudioWaveWidget *>(QStringLiteral("audioWaveWidget"));
    QVERIFY(wave);
    auto *liveRow = composer.findChild<QWidget *>(QStringLiteral("audioLiveRow"));
    QVERIFY(liveRow);
    QSignalSpy submitted(&composer, &Composer::submitted);

    QTest::mouseClick(mic, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(mic->isActive(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(wave->isActive(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(liveRow->isVisible(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(composer.text().size() > QStringLiteral("Draft:").size(), 15000);
    QVERIFY(composer.text().startsWith(QStringLiteral("Draft:")));
    composer.grab().save(QStringLiteral("/tmp/lc-audio-dictating.png"));
    QTRY_VERIFY_WITH_TIMEOUT(composer.text().contains(QStringLiteral("fellow"), Qt::CaseInsensitive)
                                 || composer.text().contains(QStringLiteral("country"), Qt::CaseInsensitive),
                             30000);
    QTRY_VERIFY_WITH_TIMEOUT(!mic->isActive(), 30000);
    QTRY_VERIFY_WITH_TIMEOUT(!wave->isActive(), 5000);
    QVERIFY(composer.text().contains(QStringLiteral("fellow"), Qt::CaseInsensitive)
            || composer.text().contains(QStringLiteral("country"), Qt::CaseInsensitive));
    QCOMPARE(submitted.count(), 0);
    QTRY_COMPARE_WITH_TIMEOUT(service.dictationState(), AudioService::DictationState::Idle, 5000);
  }

  void liveMicrophoneSmoke()
  {
    if (qEnvironmentVariableIsEmpty("LAZYCODER_TINYASR_TEST_MIC"))
      QSKIP("Set LAZYCODER_TINYASR_TEST_MIC=1 to exercise the system microphone");
    const QString modelDir = qEnvironmentVariable("LAZYCODER_TINYASR_TEST_MODEL_DIR");
    if (modelDir.isEmpty())
      QSKIP("Set LAZYCODER_TINYASR_TEST_MODEL_DIR to installed model files");
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QByteArray previousData = qgetenv("LAZYCODER_USER_DATA");
    const QByteArray previousInput = qgetenv("LAZYCODER_AUDIO_INPUT_FILE");
    qputenv("LAZYCODER_USER_DATA", temp.path().toUtf8());
    qunsetenv("LAZYCODER_AUDIO_INPUT_FILE");
    const auto restore = qScopeGuard([&] {
      if (previousData.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
      else qputenv("LAZYCODER_USER_DATA", previousData);
      if (previousInput.isEmpty()) qunsetenv("LAZYCODER_AUDIO_INPUT_FILE");
      else qputenv("LAZYCODER_AUDIO_INPUT_FILE", previousInput);
    });
    QString error;
    QVERIFY2(installTestModels(modelDir, &error), qPrintable(error));
    AudioService &service = AudioService::instance();
    AudioPreferences prefs;
    prefs.packId = QStringLiteral("en-ru-uk");
    prefs.language = QStringLiteral("en");
    prefs.computeMode = QStringLiteral("cpu");
    prefs.accepted = true;
    service.setPreferences(prefs);
    QSignalSpy errorSpy(&service, &AudioService::errorOccurred);
    service.startDictation();
    QTRY_COMPARE_WITH_TIMEOUT(service.dictationState(), AudioService::DictationState::Listening, 10000);
    QTest::qWait(1500);
    service.stopDictation();
    QTRY_COMPARE_WITH_TIMEOUT(service.dictationState(), AudioService::DictationState::Idle, 10000);
    QVERIFY2(errorSpy.isEmpty(), errorSpy.isEmpty() ? "" : qPrintable(errorSpy.first().at(0).toString()));
  }

  void modelManagerDownloadsMissingRuntime()
  {
    if (qEnvironmentVariableIsEmpty("LAZYCODER_TINYASR_TEST_NETWORK"))
      QSKIP("Set LAZYCODER_TINYASR_TEST_NETWORK=1 to exercise the Hugging Face download");
    const QString modelDir = qEnvironmentVariable("LAZYCODER_TINYASR_TEST_MODEL_DIR");
    if (modelDir.isEmpty())
      QSKIP("Set LAZYCODER_TINYASR_TEST_MODEL_DIR to installed model files");
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QByteArray previous = qgetenv("LAZYCODER_USER_DATA");
    qputenv("LAZYCODER_USER_DATA", temp.path().toUtf8());
    const auto restore = qScopeGuard([&previous] {
      if (previous.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
      else qputenv("LAZYCODER_USER_DATA", previous);
    });
    QString error;
    QVERIFY2(installTestModels(modelDir, &error), qPrintable(error));
    QVERIFY(QFile::remove(audioVadPath()));
    QVERIFY(!isTinyAsrPackInstalled(QStringLiteral("en-ru-uk")));

    TinyAsrModelManager manager;
    QSignalSpy installedSpy(&manager, &TinyAsrModelManager::installed);
    QSignalSpy failedSpy(&manager, &TinyAsrModelManager::failed);
    QSignalSpy progressSpy(&manager, &TinyAsrModelManager::progressChanged);
    manager.install(QStringLiteral("en-ru-uk"));
    QTRY_VERIFY_WITH_TIMEOUT(installedSpy.count() > 0 || failedSpy.count() > 0, 90000);
    QVERIFY2(failedSpy.isEmpty(), failedSpy.isEmpty() ? "" : qPrintable(failedSpy.first().at(0).toString()));
    QVERIFY(installedSpy.count() > 0);
    QVERIFY(progressSpy.count() > 0);
    QVERIFY(QFileInfo(audioVadPath()).size() > 128 * 1024);
    QVERIFY(isTinyAsrPackInstalled(QStringLiteral("en-ru-uk")));
    QVERIFY(isTinyAsrRuntimeInstalled());
    QVERIFY(!QDir(audioDataDir() + QStringLiteral("/.downloads")).entryList(QDir::Files).size());
  }
};

QTEST_MAIN(TestAudio)
#include "test_audio.moc"
