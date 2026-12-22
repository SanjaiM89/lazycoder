#include "agent/cliengine.h"

#include "core/logger.h"

#include <QDir>

namespace lazycoder {

CliEngine::CliEngine(QObject *parent) : QObject(parent) {}

CliEngine::~CliEngine()
{
  if (process_) {
    process_->disconnect(this);
    process_->kill();
    process_->waitForFinished(1000);
  }
}

QString CliEngine::shellQuote(const QString &value)
{
  QString quoted = value;
  quoted.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
  return QLatin1Char('\'') + quoted + QLatin1Char('\'');
}

QString CliEngine::buildCommand(const QString &commandTemplate, const QString &prompt,
                                const QString &workspace, const QString &model)
{
  QString command = commandTemplate;
  command.replace(QStringLiteral("{prompt}"), shellQuote(prompt));
  command.replace(QStringLiteral("{workspace}"), shellQuote(workspace));
  command.replace(QStringLiteral("{model}"), shellQuote(model));
  return command;
}

void CliEngine::start(const QString &commandTemplate, const QString &prompt,
                      const QString &workspace, const QString &model)
{
  if (process_) abort();
  if (process_) {
    process_->deleteLater();
    process_ = nullptr;
  }
  output_.clear();
  aborted_ = false;

  process_ = new QProcess(this);
  process_->setWorkingDirectory(workspace.isEmpty() ? QDir::currentPath() : workspace);
  process_->setProcessChannelMode(QProcess::MergedChannels);
  // Prompt is shell-quoted into argv; give the command /dev/null stdin so
  // CLIs that slurp piped stdin to EOF don't hang on Qt's open pipe.
  process_->setStandardInputFile(QProcess::nullDevice());

  connect(process_, &QProcess::readyRead, this, [this] {
    const QString chunk = QString::fromUtf8(process_->readAll());
    if (chunk.isEmpty()) return;
    output_ += chunk;
    // Retention is only for the finished() payload (already streamed via
    // deltas): keep a bounded tail so a spewing CLI can't grow RAM for
    // the whole turn. Amortized: trim to half when past the cap.
    if (output_.size() > 512 * 1024) output_.remove(0, output_.size() - 256 * 1024);
    emit textDelta(chunk);
  });
  connect(process_, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
    const QString rest = QString::fromUtf8(process_->readAll());
    if (!rest.isEmpty()) {
      output_ += rest;
      if (output_.size() > 512 * 1024) output_.remove(0, output_.size() - 256 * 1024);
      emit textDelta(rest);
    }
    process_->deleteLater();
    process_ = nullptr;
    if (aborted_) {
      emit failed(QStringLiteral("Generation stopped"), true);
      return;
    }
    if (status == QProcess::CrashExit) {
      emit failed(QStringLiteral("The agent process crashed"), false);
      return;
    }
    emit finished(output_, exitCode);
  });
  connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError processError) {
    if (aborted_) return;
    const QString error = process_ ? process_->errorString() : QStringLiteral("The agent process failed");
    // FailedToStart never emits finished(): free the dead process here or
    // a later start() reuse would orphan it (finished path deletes it).
    if (processError == QProcess::FailedToStart && process_) {
      process_->deleteLater();
      process_ = nullptr;
    }
    emit failed(error, false);
  });

  const QString command = buildCommand(commandTemplate, prompt, workspace, model);
  logInfo(QStringLiteral("cli engine: ") + command.left(300));
  process_->start(QStringLiteral("/bin/bash"), {QStringLiteral("-lc"), command});
}

void CliEngine::abort()
{
  if (!process_) return;
  aborted_ = true;
  process_->terminate();
  if (!process_->waitForFinished(1200)) process_->kill();
}

} // namespace lazycoder
