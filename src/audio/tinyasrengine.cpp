#include "audio/tinyasrengine.h"

#include "audio/audiomodels.h"

#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

#ifdef LAZYCODER_TINYASR
#include "tinyasr.h"
#endif

namespace lazycoder::audio {

TinyAsrEngine::TinyAsrEngine() = default;

TinyAsrEngine::~TinyAsrEngine() { unload(); }

void TinyAsrEngine::clearSession()
{
#ifdef LAZYCODER_TINYASR
  if (session_) {
    tinyasr_session_free(session_);
    session_ = nullptr;
  }
#endif
  committed_.clear();
  partial_.clear();
}

void TinyAsrEngine::unload()
{
  clearSession();
#ifdef LAZYCODER_TINYASR
  if (models_) {
    tinyasr_free(models_);
    models_ = nullptr;
  }
#endif
  packId_.clear();
}

bool TinyAsrEngine::load(const QString &packId, int threads, QString *error)
{
#ifdef LAZYCODER_TINYASR
  unload();
  const QString asrPath = audioModelPath(packId);
  const QString vadPath = audioVadPath();
  if (!QFileInfo(asrPath).isFile() || !QFileInfo(vadPath).isFile()) {
    if (error) *error = QStringLiteral("TinyASR model files are not installed");
    return false;
  }
  char err[512] = {0};
  models_ = tinyasr_load_file(asrPath.toLocal8Bit().constData(), vadPath.toLocal8Bit().constData(),
                              err, sizeof(err));
  if (!models_) {
    if (error) *error = QString::fromUtf8(err[0] ? err : "TinyASR could not load the model");
    return false;
  }
  const QString paraPath = audioParaPath();
  if (QFileInfo(paraPath).isFile()) {
    char paraErr[256] = {0};
    tinyasr_set_para_file(models_, paraPath.toLocal8Bit().constData(), paraErr, sizeof(paraErr));
  }
  tinyasr_set_threads(models_, uint32_t(qMax(1, threads)));
  packId_ = packId;
  if (error) error->clear();
  return true;
#else
  Q_UNUSED(packId);
  Q_UNUSED(threads);
  if (error) *error = QStringLiteral("TinyASR support was not built into this binary");
  return false;
#endif
}

void TinyAsrEngine::setThreads(int threads)
{
#ifdef LAZYCODER_TINYASR
  if (models_ && !session_) tinyasr_set_threads(models_, uint32_t(qMax(1, threads)));
#else
  Q_UNUSED(threads);
#endif
}

QStringList TinyAsrEngine::languages() const
{
  QStringList out;
#ifdef LAZYCODER_TINYASR
  if (!models_) return out;
  const uint32_t count = tinyasr_lang_count(models_);
  for (uint32_t i = 0; i < count; ++i) {
    const char *lang = tinyasr_lang(models_, i);
    if (lang && *lang) out.append(QString::fromUtf8(lang));
  }
#endif
  return out;
}

QString TinyAsrEngine::resolveLanguage(const QString &requested) const
{
  const QString trimmed = requested.trimmed();
  if (trimmed.isEmpty()) return {};
  const QStringList available = languages();
  for (const QString &lang : available) {
    if (lang.compare(trimmed, Qt::CaseInsensitive) == 0) return lang;
  }
  const QString base = trimmed.section(QLatin1Char('-'), 0, 0);
  if (trimmed.contains(QLatin1Char('-'))) {
    for (const QString &lang : available) {
      if (lang.compare(base, Qt::CaseInsensitive) == 0) return lang;
    }
    for (const QString &lang : available) {
      if (lang.startsWith(base + QLatin1Char('-'), Qt::CaseInsensitive)) return lang;
    }
  } else {
    for (const QString &lang : available) {
      if (lang.startsWith(trimmed + QLatin1Char('-'), Qt::CaseInsensitive)) return lang;
    }
  }
  return {};
}

bool TinyAsrEngine::startSession(const QString &language, bool lowCpu, QString *error)
{
#ifdef LAZYCODER_TINYASR
  clearSession();
  if (!models_) {
    if (error) *error = QStringLiteral("TinyASR model is not loaded");
    return false;
  }
  const QString resolved = resolveLanguage(language);
  if (resolved.isEmpty()) {
    const QStringList available = languages();
    if (error)
      *error = QStringLiteral("Language %1 is not available in this TinyASR model (%2)")
                   .arg(language, available.join(QStringLiteral(", ")));
    return false;
  }
  char err[512] = {0};
  session_ = tinyasr_session_new(models_, resolved.toUtf8().constData(), nullptr, 4, lowCpu ? 1 : 0,
                                 err, sizeof(err));
  if (!session_) {
    if (error) *error = QString::fromUtf8(err[0] ? err : "TinyASR could not start a recognition session");
    return false;
  }
  committed_.clear();
  partial_.clear();
  if (error) error->clear();
  return true;
#else
  Q_UNUSED(language);
  Q_UNUSED(lowCpu);
  if (error) *error = QStringLiteral("TinyASR support was not built into this binary");
  return false;
#endif
}

void TinyAsrEngine::finishSession()
{
#ifdef LAZYCODER_TINYASR
  if (session_) {
    tinyasr_session_free(session_);
    session_ = nullptr;
  }
#endif
  committed_.clear();
  partial_.clear();
}

QString TinyAsrEngine::wordsText(const QJsonArray &words, const QString &prefix)
{
  QString out = prefix;
  for (const QJsonValue &value : words) {
    const QJsonObject obj = value.toObject();
    const QString text = obj.value(QStringLiteral("text")).toString();
    if (text.isEmpty()) continue;
    const bool join = obj.value(QStringLiteral("join")).toBool(false);
    if (!join && !out.isEmpty() && !out.endsWith(QLatin1Char(' ')) && !out.endsWith(QLatin1Char('\n')))
      out += QLatin1Char(' ');
    out += text;
  }
  return out;
}

TinyAsrEvents TinyAsrEngine::parseEvents(const char *json, bool *ok)
{
  TinyAsrEvents events;
  events.committedText = committed_;
  events.partialText = partial_;
  if (ok) *ok = true;
  if (!json || !*json) return events;
  QJsonParseError parseError{};
  const QJsonDocument doc = QJsonDocument::fromJson(QByteArray(json), &parseError);
  if (parseError.error != QJsonParseError::NoError || !doc.isArray()) {
    if (ok) *ok = false;
    return events;
  }
  bool eouSeen = false;
  double bestEou = 0.0;
  for (const QJsonValue &value : doc.array()) {
    const QJsonObject event = value.toObject();
    const QString type = event.value(QStringLiteral("type")).toString();
    if (type == QStringLiteral("commit")) {
      committed_ = wordsText(event.value(QStringLiteral("words")).toArray(), committed_);
      partial_.clear();
    } else if (type == QStringLiteral("replace")) {
      committed_ = wordsText(event.value(QStringLiteral("words")).toArray());
      partial_.clear();
      events.replaced = true;
    } else if (type == QStringLiteral("partial")) {
      QString text = wordsText(event.value(QStringLiteral("open")).toArray());
      text = wordsText(event.value(QStringLiteral("tail")).toArray(), text);
      partial_ = text;
    } else if (type == QStringLiteral("eou")) {
      eouSeen = true;
      bestEou = qMax(bestEou, event.value(QStringLiteral("p")).toDouble(0.0));
    }
  }
  events.committedText = committed_;
  events.partialText = partial_;
  events.endOfTurn = eouSeen;
  events.endOfTurnProbability = bestEou;
  return events;
}

TinyAsrEvents TinyAsrEngine::push(const float *samples, int count)
{
#ifdef LAZYCODER_TINYASR
  if (!session_ || !samples || count <= 0) {
    TinyAsrEvents events;
    events.committedText = committed_;
    events.partialText = partial_;
    return events;
  }
  const char *json = tinyasr_session_push(session_, samples, size_t(count));
  return parseEvents(json);
#else
  Q_UNUSED(samples);
  Q_UNUSED(count);
  return TinyAsrEvents{};
#endif
}

TinyAsrEvents TinyAsrEngine::finish()
{
#ifdef LAZYCODER_TINYASR
  if (!session_) return TinyAsrEvents{};
  const char *json = tinyasr_session_finish(session_);
  TinyAsrEvents events = parseEvents(json);
  events.committedText = committed_;
  events.partialText.clear();
  partial_.clear();
  if (session_) {
    tinyasr_session_free(session_);
    session_ = nullptr;
  }
  return events;
#else
  return TinyAsrEvents{};
#endif
}

} // namespace lazycoder::audio
