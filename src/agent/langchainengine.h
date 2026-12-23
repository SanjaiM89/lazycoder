// JSON-RPC over stdio client for the LazyHarness Python wrapper.
// Spawns `python3 scripts/langchain_wrapper.py`, communicates via
// newline-delimited JSON-RPC, and emits streaming signals for text,
// reasoning and tool-call requests.
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QProcess>
#include <QString>

#include <functional>

namespace lazycoder {

class LangChainEngine : public QObject {
  Q_OBJECT
public:
  struct Config {
    QString workspace;
    // LangGraph checkpoint thread id: one stable id per conversation so the
    // wrapper's SQLite checkpointer restores history across turns.
    QString sessionId;
    QString provider;
    QString model;
    QString apiKey;
    QString baseUrl;
    double temperature = 0.7;
    int maxTokens = 4096;
    QString reasoningEffort;
    QString systemPrompt;
    // Tool schemas exposed to the model: [{name, description, parameters}].
    QJsonArray tools;
    // Prior conversation for the first run of a thread (no checkpoint yet):
    // [{role, content}].
    QJsonArray history;
  };

  explicit LangChainEngine(QObject *parent = nullptr);
  ~LangChainEngine() override;

  void start(const Config &config, const QString &prompt);
  void abort();
  bool running() const { return process_ && running_; }

  // Complete a tool call previously requested through toolRequested().
  void sendToolResult(const QString &toolId, const QString &output, bool failed,
                      const QString &error = QString());

signals:
  void textDelta(const QString &delta);
  void reasoningDelta(const QString &delta);
  void toolRequested(const QString &id, const QString &name, const QJsonObject &input);
  void finished(const QString &finalResponse);
  void failed(const QString &message, bool aborted);

private:
  void writeMessage(const QJsonObject &message);
  void sendRequest(const QString &method, const QJsonObject &params,
                   const std::function<void(const QJsonObject &)> &onResult = {});
  void handleLine(const QString &line);
  void handleResponse(const QJsonObject &message);
  void handleNotification(const QJsonObject &message);
  void finishOnce(const QString &finalResponse);
  void failOnce(const QString &message, bool aborted);
  void teardownProcess();

  QProcess *process_ = nullptr;
  QString buffer_;
  QString stderrBuffer_;
  QMap<int, std::function<void(const QJsonObject &)>> pending_;
  int nextId_ = 1;
  bool initialized_ = false;
  bool running_ = false;
  bool aborted_ = false;
  QString finalResponse_;
  QString wrapperPath_;
  Config config_;
};

} // namespace lazycoder
