#include "audio/audiomodels.h"

#include "core/paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

namespace lazycoder::audio {

namespace {

ModelLanguage ml(const QString &code, const QString &name)
{
  return ModelLanguage{code, name};
}

QVector<TinyAsrPack> buildPacks()
{
  const auto pack = [](const QString &id, const QString &title, qint64 bytes,
                       std::initializer_list<ModelLanguage> languages) {
    TinyAsrPack p;
    p.id = id;
    p.title = title;
    p.compressedBytes = bytes;
    p.remoteFile = QStringLiteral("models/%1.tzf.gz").arg(id);
    p.languages = QVector<ModelLanguage>(languages);
    return p;
  };
  return {
      pack(QStringLiteral("en-ru-uk"), QStringLiteral("English · Russian · Ukrainian"), 33400935,
           {ml(QStringLiteral("en"), QStringLiteral("English")),
            ml(QStringLiteral("ru"), QStringLiteral("Russian")),
            ml(QStringLiteral("uk"), QStringLiteral("Ukrainian"))}),
      pack(QStringLiteral("en-es-it-pt"), QStringLiteral("English · Spanish · Italian · Portuguese"), 32201841,
           {ml(QStringLiteral("en"), QStringLiteral("English")),
            ml(QStringLiteral("es"), QStringLiteral("Spanish")),
            ml(QStringLiteral("it"), QStringLiteral("Italian")),
            ml(QStringLiteral("pt"), QStringLiteral("Portuguese"))}),
      pack(QStringLiteral("en-fa"), QStringLiteral("English · Persian"), 30111631,
           {ml(QStringLiteral("en"), QStringLiteral("English")),
            ml(QStringLiteral("fa"), QStringLiteral("Persian"))}),
      pack(QStringLiteral("en-km"), QStringLiteral("English · Khmer"), 30127841,
           {ml(QStringLiteral("en"), QStringLiteral("English")),
            ml(QStringLiteral("km"), QStringLiteral("Khmer"))}),
      pack(QStringLiteral("hi-mr-ur"), QStringLiteral("Hindi · Marathi · Urdu"), 31845599,
           {ml(QStringLiteral("hi"), QStringLiteral("Hindi")),
            ml(QStringLiteral("mr"), QStringLiteral("Marathi")),
            ml(QStringLiteral("ur"), QStringLiteral("Urdu"))}),
      pack(QStringLiteral("gu-bn-pa-si-or-as"),
           QStringLiteral("Gujarati · Bengali · Punjabi · Sinhala · Odia · Assamese"), 38290793,
           {ml(QStringLiteral("gu"), QStringLiteral("Gujarati")),
            ml(QStringLiteral("bn"), QStringLiteral("Bengali")),
            ml(QStringLiteral("pa"), QStringLiteral("Punjabi")),
            ml(QStringLiteral("si"), QStringLiteral("Sinhala")),
            ml(QStringLiteral("or"), QStringLiteral("Odia")),
            ml(QStringLiteral("as"), QStringLiteral("Assamese"))}),
      pack(QStringLiteral("ta-te-kn-ml"), QStringLiteral("Tamil · Telugu · Kannada · Malayalam"), 38749394,
           {ml(QStringLiteral("ta"), QStringLiteral("Tamil")),
            ml(QStringLiteral("te"), QStringLiteral("Telugu")),
            ml(QStringLiteral("kn"), QStringLiteral("Kannada")),
            ml(QStringLiteral("ml"), QStringLiteral("Malayalam"))}),
      pack(QStringLiteral("bn"), QStringLiteral("Bengali"), 35834382,
           {ml(QStringLiteral("bn"), QStringLiteral("Bengali"))}),
      pack(QStringLiteral("ar"), QStringLiteral("Arabic"), 31288207,
           {ml(QStringLiteral("ar"), QStringLiteral("Arabic"))}),
      pack(QStringLiteral("bg-sr-hr-bs-sl-mk"),
           QStringLiteral("Bulgarian · Serbian · Croatian · Bosnian · Slovenian · Macedonian"), 36792926,
           {ml(QStringLiteral("bg"), QStringLiteral("Bulgarian")),
            ml(QStringLiteral("sr"), QStringLiteral("Serbian")),
            ml(QStringLiteral("hr"), QStringLiteral("Croatian")),
            ml(QStringLiteral("bs"), QStringLiteral("Bosnian")),
            ml(QStringLiteral("sl"), QStringLiteral("Slovenian")),
            ml(QStringLiteral("mk"), QStringLiteral("Macedonian"))}),
      pack(QStringLiteral("pl-cs-sk"), QStringLiteral("Polish · Czech · Slovak"), 31813790,
           {ml(QStringLiteral("pl"), QStringLiteral("Polish")),
            ml(QStringLiteral("cs"), QStringLiteral("Czech")),
            ml(QStringLiteral("sk"), QStringLiteral("Slovak"))}),
      pack(QStringLiteral("fr-de"), QStringLiteral("French · German"), 32274593,
           {ml(QStringLiteral("fr"), QStringLiteral("French")),
            ml(QStringLiteral("de"), QStringLiteral("German"))}),
      pack(QStringLiteral("nl-sv-no-da-is-af"),
           QStringLiteral("Dutch · Swedish · Norwegian · Danish · Icelandic · Afrikaans"), 38278216,
           {ml(QStringLiteral("nl"), QStringLiteral("Dutch")),
            ml(QStringLiteral("sv"), QStringLiteral("Swedish")),
            ml(QStringLiteral("no"), QStringLiteral("Norwegian")),
            ml(QStringLiteral("da"), QStringLiteral("Danish")),
            ml(QStringLiteral("is"), QStringLiteral("Icelandic")),
            ml(QStringLiteral("af"), QStringLiteral("Afrikaans"))}),
      pack(QStringLiteral("hu-fi-et"), QStringLiteral("Hungarian · Finnish · Estonian"), 37774766,
           {ml(QStringLiteral("hu"), QStringLiteral("Hungarian")),
            ml(QStringLiteral("fi"), QStringLiteral("Finnish")),
            ml(QStringLiteral("et"), QStringLiteral("Estonian"))}),
      pack(QStringLiteral("ro-sq"), QStringLiteral("Romanian · Albanian"), 36809390,
           {ml(QStringLiteral("ro"), QStringLiteral("Romanian")),
            ml(QStringLiteral("sq"), QStringLiteral("Albanian"))}),
      pack(QStringLiteral("id-ms"), QStringLiteral("Indonesian · Malay"), 31307751,
           {ml(QStringLiteral("id"), QStringLiteral("Indonesian")),
            ml(QStringLiteral("ms"), QStringLiteral("Malay"))}),
      pack(QStringLiteral("tr-az"), QStringLiteral("Turkish · Azerbaijani"), 31313514,
           {ml(QStringLiteral("tr"), QStringLiteral("Turkish")),
            ml(QStringLiteral("az"), QStringLiteral("Azerbaijani"))}),
      pack(QStringLiteral("ja"), QStringLiteral("Japanese"), 38764152,
           {ml(QStringLiteral("ja"), QStringLiteral("Japanese"))}),
      pack(QStringLiteral("ko"), QStringLiteral("Korean"), 37771646,
           {ml(QStringLiteral("ko"), QStringLiteral("Korean"))}),
      pack(QStringLiteral("zh"), QStringLiteral("Chinese (Simplified / Traditional)"), 37248441,
           {ml(QStringLiteral("zh-Hans"), QStringLiteral("Chinese (Simplified)")),
            ml(QStringLiteral("zh-Hant"), QStringLiteral("Chinese (Traditional)"))}),
      pack(QStringLiteral("yue"), QStringLiteral("Cantonese"), 39728127,
           {ml(QStringLiteral("yue"), QStringLiteral("Cantonese"))}),
      pack(QStringLiteral("vi"), QStringLiteral("Vietnamese"), 36794081,
           {ml(QStringLiteral("vi"), QStringLiteral("Vietnamese"))}),
      pack(QStringLiteral("th-lo"), QStringLiteral("Thai · Lao"), 36804890,
           {ml(QStringLiteral("th"), QStringLiteral("Thai")),
            ml(QStringLiteral("lo"), QStringLiteral("Lao"))}),
      pack(QStringLiteral("el"), QStringLiteral("Greek"), 35845004,
           {ml(QStringLiteral("el"), QStringLiteral("Greek"))}),
      pack(QStringLiteral("he"), QStringLiteral("Hebrew"), 37799563,
           {ml(QStringLiteral("he"), QStringLiteral("Hebrew"))}),
      pack(QStringLiteral("fa"), QStringLiteral("Persian"), 35815700,
           {ml(QStringLiteral("fa"), QStringLiteral("Persian"))}),
  };
}

QVector<TinyAsrPack> buildPacksFinal()
{
  QVector<TinyAsrPack> packs = buildPacks();
  const auto add = [&packs](const QString &id, const QString &title, qint64 bytes,
                            std::initializer_list<ModelLanguage> languages) {
    TinyAsrPack p;
    p.id = id;
    p.title = title;
    p.compressedBytes = bytes;
    p.remoteFile = QStringLiteral("models/%1.tzf.gz").arg(id);
    p.languages = QVector<ModelLanguage>(languages);
    packs.append(p);
  };
  add(QStringLiteral("am"), QStringLiteral("Amharic"), 36730123, {ml(QStringLiteral("am"), QStringLiteral("Amharic"))});
  add(QStringLiteral("be"), QStringLiteral("Belarusian"), 36771925, {ml(QStringLiteral("be"), QStringLiteral("Belarusian"))});
  add(QStringLiteral("ka-hy"), QStringLiteral("Georgian · Armenian"), 36813389,
      {ml(QStringLiteral("ka"), QStringLiteral("Georgian")), ml(QStringLiteral("hy"), QStringLiteral("Armenian"))});
  add(QStringLiteral("kk-ky"), QStringLiteral("Kazakh · Kyrgyz"), 37766871,
      {ml(QStringLiteral("kk"), QStringLiteral("Kazakh")), ml(QStringLiteral("ky"), QStringLiteral("Kyrgyz"))});
  add(QStringLiteral("ku"), QStringLiteral("Kurdish"), 36787172,
      {ml(QStringLiteral("ku-Kurmanji"), QStringLiteral("Kurdish (Kurmanji)")),
       ml(QStringLiteral("ku-Sorani"), QStringLiteral("Kurdish (Sorani)"))});
  add(QStringLiteral("lt-lv"), QStringLiteral("Lithuanian · Latvian"), 36807639,
      {ml(QStringLiteral("lt"), QStringLiteral("Lithuanian")), ml(QStringLiteral("lv"), QStringLiteral("Latvian"))});
  add(QStringLiteral("mn"), QStringLiteral("Mongolian"), 36715471, {ml(QStringLiteral("mn"), QStringLiteral("Mongolian"))});
  add(QStringLiteral("my"), QStringLiteral("Burmese"), 35838550, {ml(QStringLiteral("my"), QStringLiteral("Burmese"))});
  add(QStringLiteral("tg"), QStringLiteral("Tajik"), 36742404, {ml(QStringLiteral("tg"), QStringLiteral("Tajik"))});
  add(QStringLiteral("tk"), QStringLiteral("Turkmen"), 36778359, {ml(QStringLiteral("tk"), QStringLiteral("Turkmen"))});
  add(QStringLiteral("tt-ba"), QStringLiteral("Tatar · Bashkir"), 37754690,
      {ml(QStringLiteral("tt"), QStringLiteral("Tatar")), ml(QStringLiteral("ba"), QStringLiteral("Bashkir"))});
  add(QStringLiteral("uz"), QStringLiteral("Uzbek"), 34192850,
      {ml(QStringLiteral("uz-Latn"), QStringLiteral("Uzbek (Latin)")),
       ml(QStringLiteral("uz-Cyrl"), QStringLiteral("Uzbek (Cyrillic)"))});
  return packs;
}

} // namespace

const QVector<TinyAsrPack> &tinyAsrPacks()
{
  static const QVector<TinyAsrPack> packs = buildPacksFinal();
  return packs;
}

const TinyAsrPack *findTinyAsrPack(const QString &id)
{
  for (const TinyAsrPack &pack : tinyAsrPacks()) {
    if (pack.id == id) return &pack;
  }
  return nullptr;
}

const TinyAsrPack *defaultTinyAsrPack()
{
  const TinyAsrPack *pack = findTinyAsrPack(QStringLiteral("en-ru-uk"));
  return pack ? pack : (tinyAsrPacks().isEmpty() ? nullptr : &tinyAsrPacks().first());
}

QString tinyAsrModelPageUrl()
{
  return QStringLiteral("https://huggingface.co/TelegramMessenger/TinyASR");
}

QString tinyAsrModelRepoUrl()
{
  return QStringLiteral("https://github.com/dkaraush/tinyasr");
}

QString tinyAsrFileUrl(const QString &remoteFile)
{
  return QStringLiteral("https://huggingface.co/TelegramMessenger/TinyASR/resolve/main/") + remoteFile;
}

QString tinyAsrLicenseLabel() { return QStringLiteral("Apache-2.0"); }

const QVector<SupportModelFile> &tinyAsrSupportFiles()
{
  static const QVector<SupportModelFile> files = {
      {QStringLiteral("silero_vad.onnx"), QStringLiteral("models/silero_vad.onnx.gz"), 1936861},
      {QStringLiteral("tinypar.tpar"), QStringLiteral("models/tinypar.tpar.gz"), 714848},
      {QStringLiteral("tinylid.bin"), QStringLiteral("models/tinylid.bin.gz"), 3878012},
  };
  return files;
}

QString audioDataDir() { return paths::userDataDir() + QStringLiteral("/audio/tinyasr"); }

QString audioModelPath(const QString &packId)
{
  return audioDataDir() + QLatin1Char('/') + packId + QStringLiteral(".tzf");
}

QString audioVadPath() { return audioDataDir() + QStringLiteral("/silero_vad.onnx"); }
QString audioParaPath() { return audioDataDir() + QStringLiteral("/tinypar.tpar"); }
QString audioLidPath() { return audioDataDir() + QStringLiteral("/tinylid.bin"); }

QString audioSupportPath(const QString &fileName)
{
  return audioDataDir() + QLatin1Char('/') + fileName;
}

bool isTinyAsrPackInstalled(const QString &packId)
{
  if (!findTinyAsrPack(packId)) return false;
  const QFileInfo model(audioModelPath(packId));
  const QFileInfo vad(audioVadPath());
  return model.isFile() && model.size() > 1024 * 1024 && vad.isFile() && vad.size() > 128 * 1024;
}

bool isTinyAsrRuntimeInstalled()
{
  const QFileInfo vad(audioVadPath());
  const QFileInfo para(audioParaPath());
  const QFileInfo lid(audioLidPath());
  return vad.isFile() && vad.size() > 128 * 1024 && para.isFile() && para.size() > 64 * 1024
      && lid.isFile() && lid.size() > 128 * 1024;
}

bool isAudioLanguageAuto(const QString &language)
{
  return language.trimmed().compare(QStringLiteral("auto"), Qt::CaseInsensitive) == 0;
}

QStringList normalizeAudioPackIds(const QStringList &packIds, const QString &fallback)
{
  QStringList out;
  for (const QString &raw : packIds) {
    const QString id = raw.trimmed();
    if (!id.isEmpty() && findTinyAsrPack(id) && !out.contains(id)) out.append(id);
  }
  if (out.isEmpty() && !fallback.trimmed().isEmpty() && findTinyAsrPack(fallback.trimmed())) {
    out.append(fallback.trimmed());
  }
  if (out.isEmpty()) {
    if (const TinyAsrPack *def = defaultTinyAsrPack()) out.append(def->id);
  }
  return out;
}

QStringList languagesForPacks(const QStringList &packIds)
{
  QStringList out;
  for (const QString &id : packIds) {
    const TinyAsrPack *pack = findTinyAsrPack(id);
    if (!pack) continue;
    for (const ModelLanguage &lang : pack->languages) {
      bool exists = false;
      for (const QString &existing : out) {
        if (existing.compare(lang.code, Qt::CaseInsensitive) == 0) {
          exists = true;
          break;
        }
      }
      if (!exists) out.append(lang.code);
    }
  }
  return out;
}

QString packForLanguage(const QString &code, const QStringList &packIds)
{
  const QString target = code.trimmed();
  if (target.isEmpty()) return {};
  const QString base = target.section(QLatin1Char('-'), 0, 0);

  auto findIn = [&](bool requireInstalled, bool exactOnly) -> QString {
    for (const QString &id : packIds) {
      const TinyAsrPack *pack = findTinyAsrPack(id);
      if (!pack) continue;
      if (requireInstalled && !isTinyAsrPackInstalled(id)) continue;
      for (const ModelLanguage &lang : pack->languages) {
        if (lang.code.compare(target, Qt::CaseInsensitive) == 0) return id;
        if (!exactOnly) {
          if (target.contains(QLatin1Char('-'))) {
            if (lang.code.compare(base, Qt::CaseInsensitive) == 0
                || lang.code.startsWith(base + QLatin1Char('-'), Qt::CaseInsensitive))
              return id;
          } else if (lang.code.startsWith(target + QLatin1Char('-'), Qt::CaseInsensitive)) {
            return id;
          }
        }
      }
    }
    return {};
  };

  if (const QString match = findIn(true, true); !match.isEmpty()) return match;
  if (const QString match = findIn(true, false); !match.isEmpty()) return match;
  if (const QString match = findIn(false, true); !match.isEmpty()) return match;
  return findIn(false, false);
}

QStringList installedTinyAsrPackIds()
{
  QStringList out;
  for (const TinyAsrPack &pack : tinyAsrPacks()) {
    if (isTinyAsrPackInstalled(pack.id)) out.append(pack.id);
  }
  return out;
}

QStringList missingTinyAsrPackIds(const QStringList &packIds)
{
  QStringList out;
  for (const QString &raw : packIds) {
    const QString id = raw.trimmed();
    if (!findTinyAsrPack(id) || out.contains(id)) continue;
    const QFileInfo model(audioModelPath(id));
    if (!model.isFile() || model.size() <= 1024 * 1024) out.append(id);
  }
  return out;
}

bool areAllTinyAsrPacksInstalled(const QStringList &packIds)
{
  const QStringList normalized = normalizeAudioPackIds(packIds);
  if (normalized.isEmpty() || !isTinyAsrRuntimeInstalled()) return false;
  for (const QString &id : normalized) {
    if (!isTinyAsrPackInstalled(id)) return false;
  }
  return true;
}

qint64 tinyAsrPackDownloadBytes(const QString &packId)
{
  const TinyAsrPack *pack = findTinyAsrPack(packId);
  return pack ? pack->compressedBytes : 0;
}

qint64 tinyAsrPacksDownloadBytes(const QStringList &packIds)
{
  qint64 total = 0;
  for (const QString &id : missingTinyAsrPackIds(packIds)) {
    total += tinyAsrPackDownloadBytes(id);
  }
  return total;
}

qint64 tinyAsrSupportDownloadBytes()
{
  qint64 total = 0;
  for (const SupportModelFile &file : tinyAsrSupportFiles()) total += file.compressedBytes;
  return total;
}

qint64 tinyAsrSupportMissingDownloadBytes()
{
  qint64 total = 0;
  for (const SupportModelFile &file : tinyAsrSupportFiles()) {
    const QFileInfo info(audioSupportPath(file.fileName));
    if (info.isFile() && info.size() > 64 * 1024) continue;
    total += file.compressedBytes;
  }
  return total;
}

qint64 tinyAsrInstallDownloadBytes(const QString &packId)
{
  return tinyAsrPackDownloadBytes(packId) + tinyAsrSupportDownloadBytes();
}

qint64 tinyAsrInstallDownloadBytes(const QStringList &packIds)
{
  return tinyAsrPacksDownloadBytes(packIds) + tinyAsrSupportMissingDownloadBytes();
}

qint64 tinyAsrInstalledBytes(const QString &packId)
{
  qint64 total = 0;
  const QFileInfo model(audioModelPath(packId));
  if (model.isFile()) total += model.size();
  for (const SupportModelFile &file : tinyAsrSupportFiles()) {
    const QFileInfo info(audioSupportPath(file.fileName));
    if (info.isFile()) total += info.size();
  }
  return total;
}

QString formatAudioBytes(qint64 bytes)
{
  if (bytes <= 0) return QStringLiteral("0 MiB");
  const double mib = double(bytes) / (1024.0 * 1024.0);
  if (mib >= 1.0) return QStringLiteral("%1 MiB").arg(mib, 0, 'f', 1);
  return QStringLiteral("%1 KiB").arg(qMax<qint64>(1, bytes / 1024));
}

QString languageDisplayName(const QString &code)
{
  if (isAudioLanguageAuto(code)) return QStringLiteral("Auto-detect");
  for (const TinyAsrPack &pack : tinyAsrPacks()) {
    for (const ModelLanguage &lang : pack.languages) {
      if (lang.code.compare(code, Qt::CaseInsensitive) == 0) return lang.name;
    }
  }
  return code;
}

AudioPreferences loadAudioPreferences()
{
  AudioPreferences prefs;
  const QString path = audioDataDir() + QStringLiteral("/settings.json");
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return prefs;
  const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
  if (!doc.isObject()) return prefs;
  const QJsonObject obj = doc.object();

  QStringList rawPacks;
  const QJsonValue packsValue = obj.value(QStringLiteral("packs"));
  if (packsValue.isArray()) {
    for (const QJsonValue &entry : packsValue.toArray()) {
      const QString id = entry.toString().trimmed();
      if (!id.isEmpty()) rawPacks.append(id);
    }
  }
  const QString legacyPackId = obj.value(QStringLiteral("pack")).toString(prefs.packId);
  if (rawPacks.isEmpty() && !legacyPackId.isEmpty()) rawPacks.append(legacyPackId);

  prefs.packIds = normalizeAudioPackIds(rawPacks, legacyPackId);
  prefs.packId = prefs.packIds.isEmpty() ? QStringLiteral("en-ru-uk") : prefs.packIds.first();

  const QString language = obj.value(QStringLiteral("language")).toString().trimmed();
  const QStringList allLanguages = languagesForPacks(prefs.packIds);
  if (isAudioLanguageAuto(language)) {
    prefs.language = QStringLiteral("auto");
  } else {
    QString matched;
    for (const QString &code : allLanguages) {
      if (code.compare(language, Qt::CaseInsensitive) == 0) {
        matched = code;
        break;
      }
    }
    if (!matched.isEmpty()) {
      prefs.language = matched;
    } else if (prefs.packIds.size() > 1) {
      prefs.language = QStringLiteral("auto");
    } else if (!allLanguages.isEmpty()) {
      prefs.language = allLanguages.first();
    }
  }

  const QString mode = obj.value(QStringLiteral("compute")).toString(QStringLiteral("cpu")).toLower();
  prefs.computeMode = (mode == QStringLiteral("gpu") || mode == QStringLiteral("hybrid"))
      ? mode : QStringLiteral("cpu");
  prefs.accepted = obj.value(QStringLiteral("accepted")).toBool(false);
  return prefs;
}

bool saveAudioPreferences(const AudioPreferences &preferences)
{
  if (!QDir().mkpath(audioDataDir())) return false;
  QStringList ids = preferences.packIds;
  if (!preferences.packId.trimmed().isEmpty() && !ids.contains(preferences.packId.trimmed())) {
    if (ids.isEmpty()) ids.append(preferences.packId.trimmed());
    else ids.prepend(preferences.packId.trimmed());
  }
  ids = normalizeAudioPackIds(ids, preferences.packId);
  const QString primary = ids.isEmpty() ? preferences.packId : ids.first();
  QJsonArray packsArray;
  for (const QString &id : ids) packsArray.append(id);

  const QString path = audioDataDir() + QStringLiteral("/settings.json");
  const QJsonObject obj{
      {QStringLiteral("pack"), primary},
      {QStringLiteral("packs"), packsArray},
      {QStringLiteral("language"), preferences.language},
      {QStringLiteral("compute"), preferences.computeMode},
      {QStringLiteral("accepted"), preferences.accepted},
  };
  QSaveFile out(path);
  if (!out.open(QIODevice::WriteOnly)) return false;
  out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
  const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
  if (out.write(bytes) != bytes.size() || !out.commit()) return false;
  return true;
}

} // namespace lazycoder::audio
