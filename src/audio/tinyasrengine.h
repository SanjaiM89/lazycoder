// Thin C++ wrapper around TinyASR's C API (streaming, one language per session).
#pragma once

#include <QJsonArray>
#include <QString>
#include <QStringList>

struct tinyasr_models;
struct tinyasr_session;

namespace lazycoder::audio {

struct TinyAsrEvents {
  QString committedText;
  QString partialText;
  bool endOfTurn = false;
  double endOfTurnProbability = 0.0;
  bool replaced = false;
};

class TinyAsrEngine {
public:
  TinyAsrEngine();
  ~TinyAsrEngine();

  TinyAsrEngine(const TinyAsrEngine &) = delete;
  TinyAsrEngine &operator=(const TinyAsrEngine &) = delete;

  bool load(const QString &packId, int threads, QString *error);
  void setThreads(int threads);
  void unload();
  bool isLoaded() const { return models_ != nullptr; }
  QString packId() const { return packId_; }
  QStringList languages() const;
  QString resolveLanguage(const QString &requested) const;

  bool startSession(const QString &language, bool lowCpu, QString *error);
  void finishSession();
  bool sessionActive() const { return session_ != nullptr; }
  TinyAsrEvents push(const float *samples, int count);
  TinyAsrEvents finish();

private:
  TinyAsrEvents parseEvents(const char *json, bool *ok = nullptr);
  static QString wordsText(const QJsonArray &words, const QString &prefix = QString());
  void clearSession();

  tinyasr_models *models_ = nullptr;
  tinyasr_session *session_ = nullptr;
  QString packId_;
  QString committed_;
  QString partial_;
};

} // namespace lazycoder::audio
