// External agent CLI engine: runs a user-configured command (for example
// `opencode run {prompt}`) in the project directory and streams its output
// into the task. Lets the app drive agent CLIs without embedding any runtime.
#pragma once

#include <QObject>
#include <QProcess>

namespace lazycoder {

class CliEngine : public QObject {
  Q_OBJECT
public:
  explicit CliEngine(QObject *parent = nullptr);
  ~CliEngine() override;

  bool running() const { return process_ != nullptr; }
  void start(const QString &commandTemplate, const QString &prompt, const QString &workspace,
             const QString &model);
  void abort();

  // {prompt}, {workspace} and {model} are substituted; the prompt is shell-quoted.
  static QString buildCommand(const QString &commandTemplate, const QString &prompt,
                              const QString &workspace, const QString &model);
  static QString shellQuote(const QString &value);

signals:
  void textDelta(const QString &delta);
  void finished(const QString &fullText, int exitCode);
  void failed(const QString &message, bool aborted);

private:
  QProcess *process_ = nullptr;
  QString output_;
  bool aborted_ = false;
};

} // namespace lazycoder
