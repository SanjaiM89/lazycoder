// External agent engines ported from the Electron build:
//   claude      - the installed `claude` CLI in stream-json print mode
//                 (the same event shapes the Claude Agent SDK forwards)
//   opencode    - `opencode run --format json`
//   antigravity - `agy --print ... --output-format stream-json`
// Each CLI owns its own agent loop; this class only normalizes its JSONL
// events into text, reasoning, tool and usage signals for the shell.
#pragma once

#include "platform/sandbox.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QSet>

class QProcessEnvironment;

namespace lazycoder {

// opencode-normalize.js helpers shared with the ACP client.
QString stripOpenCodeEnvelope(const QString &raw);
QJsonObject extractToolDiffFor(const QString &name, const QJsonObject &input,
                               const QJsonObject &metadata, const QJsonValue &contentItems = QJsonValue());
bool extractToolExitCodeFor(const QJsonObject &metadata, const QJsonValue &rawOutput, int *code);

// opencode-normalize.js createThinkTagSplitter: splits streamed text around
// inline <think>/<thought> tags without buffering tag-free text.
struct ThinkTagSplitter {
  QString activeClose;
  QString pending;
  // Returns (thinking, text) chunks in order.
  QVector<QPair<bool, QString>> push(const QString &chunk);
  QVector<QPair<bool, QString>> flush();
};

class ExternalAgent : public QObject {
  Q_OBJECT
public:
  enum Kind { Claude, OpenCode, Antigravity };

  struct Config {
    Kind kind = OpenCode;
    QString executable;
    QString model;
    QString sessionId;
    QString workspace;
    QString prompt;
    QStringList attachFiles; // OpenCode only: --file arguments (images)
    QString effort; // provider-reported reasoning effort ("auto"/empty = provider default)
    QStringList disallowedTools; // Claude only: tools the access switches deny
    bool autoApprove = false;
    bool subagents = true; // Claude only: --agents definitions (main.js)
    bool sandboxEnabled = false;
    SandboxOptions sandbox;
  };

  explicit ExternalAgent(QObject *parent = nullptr);
  ~ExternalAgent() override;

  static Kind kindFromEngine(const QString &engine);
  static QString engineId(Kind kind);
  static QString label(Kind kind);
  static QString resolveExecutable(Kind kind, const QString &explicitPath = QString());
  static QStringList argumentsFor(const Config &config);
  // OpenCode inherits shell/session plumbing (nested OPENCODE_* markers and
  // harness XDG overrides) that can point its log/db dirs at read-only paths
  // or change its model catalog. Run it like a normal terminal launch.
  static void prepareOpenCodeEnvironment(QProcessEnvironment &env);

  bool running() const { return process_ != nullptr; }
  void start(const Config &config, const QHash<QString, QString> &environment);
  void abort();

signals:
  void textDelta(const QString &delta);
  void reasoningDelta(const QString &delta);
  void sessionId(const QString &id);
  void toolStarted(const QString &id, const QString &name, const QJsonObject &input);
  void toolUpdated(const QString &id, const QJsonObject &input, const QString &outputDelta);
  void toolFinished(const QString &id, const QString &output, bool failed, const QJsonObject &extra);
  void usage(const QJsonObject &usage);
  // Prompt tokens of the latest request as reported by the engine - usage()
  // above is cumulative across steps and unusable as a context size.
  void contextUsage(qint64 promptTokens);
  void retrying(int attempt, const QString &message, qint64 delayMs = 0);
  // Short user-facing status (e.g. a background subagent starting); rendered
  // as a system line in the transcript.
  void notice(const QString &text);
  void failed(const QString &message, bool aborted);
  void finished();

private:
  void emitTextThroughSplitter(const QString &delta);
  void flushThinkSplitter();

  void handleLine(const QString &line);
  void parseClaude(const QJsonObject &object);
  void parseOpenCode(const QJsonObject &object);
  void parseAntigravity(const QJsonObject &object);
  void flush();
  void finish(int exitCode);
  void addUsage(qint64 input, qint64 output, qint64 reasoning, qint64 cacheRead, qint64 cacheWrite,
                double cost, bool hasCost);

  Kind kind_ = OpenCode;
  QProcess *process_ = nullptr;
  QByteArray buffer_;
  QString stderrText_;
  bool skipLine_ = false;
  bool firstLineLogged_ = false;
  bool aborted_ = false;
  bool done_ = false;
  quint64 runGen_ = 0; // invalidates delayed drain timers across start() reuse
  QHash<QString, QString> textState_;
  QHash<QString, QString> partTypes_;
  QHash<QString, qint64> toolOutLen_;
  QHash<QString, QString> toolNames_;
  QSet<QString> seenTools_;
  QJsonObject usage_;
  ThinkTagSplitter think_;
};

} // namespace lazycoder
