// TinyASR model catalog, local installation paths and voice preferences.
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>
#include <QtGlobal>

namespace lazycoder::audio {

struct ModelLanguage {
  QString code;
  QString name;
};

struct TinyAsrPack {
  QString id;
  QString title;
  QVector<ModelLanguage> languages;
  qint64 compressedBytes = 0;
  QString remoteFile; // models/<id>.tzf.gz
};

struct SupportModelFile {
  QString fileName;    // local uncompressed name
  QString remoteFile;  // models/<file>.gz
  qint64 compressedBytes = 0;
};

const QVector<TinyAsrPack> &tinyAsrPacks();
const TinyAsrPack *findTinyAsrPack(const QString &id);
const TinyAsrPack *defaultTinyAsrPack();
QString tinyAsrModelPageUrl();
QString tinyAsrModelRepoUrl();
QString tinyAsrFileUrl(const QString &remoteFile);
QString tinyAsrLicenseLabel();

const QVector<SupportModelFile> &tinyAsrSupportFiles();
QString audioDataDir();
QString audioModelPath(const QString &packId);
QString audioVadPath();
QString audioParaPath();
QString audioLidPath();
QString audioSupportPath(const QString &fileName);
bool isTinyAsrPackInstalled(const QString &packId);
bool isTinyAsrRuntimeInstalled();
bool areAllTinyAsrPacksInstalled(const QStringList &packIds);
QStringList normalizeAudioPackIds(const QStringList &packIds, const QString &fallback = QString());
QStringList languagesForPacks(const QStringList &packIds);
QString packForLanguage(const QString &code, const QStringList &packIds);
bool isAudioLanguageAuto(const QString &language);
QStringList installedTinyAsrPackIds();
QStringList missingTinyAsrPackIds(const QStringList &packIds);
qint64 tinyAsrPackDownloadBytes(const QString &packId);
qint64 tinyAsrPacksDownloadBytes(const QStringList &packIds);
qint64 tinyAsrSupportDownloadBytes();
qint64 tinyAsrSupportMissingDownloadBytes();
qint64 tinyAsrInstallDownloadBytes(const QString &packId);
qint64 tinyAsrInstallDownloadBytes(const QStringList &packIds);
qint64 tinyAsrInstalledBytes(const QString &packId);
QString formatAudioBytes(qint64 bytes);
QString languageDisplayName(const QString &code);

struct AudioPreferences {
  QString packId = QStringLiteral("en-ru-uk");
  QStringList packIds = {QStringLiteral("en-ru-uk")};
  QString language = QStringLiteral("en");
  QString computeMode = QStringLiteral("cpu");
  bool accepted = false;
};

AudioPreferences loadAudioPreferences();
bool saveAudioPreferences(const AudioPreferences &preferences);

} // namespace lazycoder::audio
