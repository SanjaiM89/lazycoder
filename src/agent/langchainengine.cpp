#include "agent/langchainengine.h"

#include "core/logger.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcessEnvironment>
#include <QStandardPaths>

namespace lazycoder {

namespace {

// Installed layouts: the Linux prefix (bin/../share/lazycoder) and the flat
// Windows NSIS layout (everything next to the executable).
QStringList installRoots()
{
  const QString appDir = QCoreApplication::applicationDirPath();
  return {appDir + QStringLiteral("/../share/lazycoder"), appDir};
}

// Bundled runtime locations, installed and development builds alike. The
// prepare script defaults to build/langchain-runtime next to the dev binary.
QStringList runtimeRoots()
{
  QStringList roots;
  const QString envDir = qEnvironmentVariable("LAZYCODER_LANGCHAIN_RUNTIME_DIR");
  if (!envDir.isEmpty()) roots.append(envDir);
  const QString appDir = QCoreApplication::applicationDirPath();
  for (const QString &root : installRoots())
    roots.append(root + QStringLiteral("/langchain-runtime"));
  roots.append(appDir + QStringLiteral("/langchain-runtime"));
  roots.append(appDir + QStringLiteral("/../langchain-runtime"));
  roots.append(QDir::currentPath() + QStringLiteral("/langchain-runtime"));
  roots.append(QDir::currentPath() + QStringLiteral("/build/langchain-runtime"));
  roots.append(QDir::homePath() + QStringLiteral("/.lazycoder/langchain-runtime"));
  return roots;
}

QString bundledPython()
{
  const QStringList interpreters{QStringLiteral("python/bin/python3"),
                                 QStringLiteral("python/python.exe")};
  for (const QString &root : runtimeRoots()) {
    for (const QString &relative : interpreters) {
      const QString candidate = root + QLatin1Char('/') + relative;
      if (QFileInfo(candidate).isFile()) return candidate;
    }
  }
  return {};
}

} // namespace

LangChainEngine::LangChainEngine(QObject *parent) : QObject(parent) {}

LangChainEngine::~LangChainEngine()
{
  abort();
}

void LangChainEngine::start(const Config &config, const QString &prompt)
{
  if (process_) abort();

  aborted_ = false;
  initialized_ = false;
  running_ = true;
  finalResponse_.clear();
  buffer_.clear();
  stderrBuffer_.clear();
  pending_.clear();
  config_ = config;

  // Installed layout first, then the source tree for development builds.
  // LAZYCODER_LANGCHAIN_WRAPPER overrides the script (tests use a fake).
  wrapperPath_ = qEnvironmentVariable("LAZYCODER_LANGCHAIN_WRAPPER");
  if (wrapperPath_.isEmpty()) {
    QStringList candidates;
    for (const QString &root : installRoots())
      candidates.append(root + QStringLiteral("/langchain_wrapper.py"));
    candidates.append(QDir::currentPath() + QStringLiteral("/scripts/langchain_wrapper.py"));
    candidates.append(QCoreApplication::applicationDirPath()
                      + QStringLiteral("/../scripts/langchain_wrapper.py"));
    for (const QString &candidate : candidates) {
      if (QFileInfo(candidate).isFile()) {
        wrapperPath_ = candidate;
        break;
      }
    }
    if (wrapperPath_.isEmpty()) wrapperPath_ = candidates.first();
  }
  if (!QFileInfo(wrapperPath_).isFile()) {
    failOnce(QStringLiteral("LazyHarness engine script not found. Reinstall LazyCoder or run from the source tree."), false);
    return;
  }

  process_ = new QProcess(this);
  process_->setWorkingDirectory(config.workspace);

  connect(process_, &QProcess::started, this, [this, prompt] {
    QJsonObject init;
    init[QStringLiteral("workspace")] = config_.workspace;
    init[QStringLiteral("provider")] = config_.provider;
    init[QStringLiteral("model")] = config_.model;
    init[QStringLiteral("api_key")] = config_.apiKey;
    init[QStringLiteral("base_url")] = config_.baseUrl;
    init[QStringLiteral("temperature")] = config_.temperature;
    init[QStringLiteral("max_tokens")] = config_.maxTokens;
    init[QStringLiteral("reasoning_effort")] = config_.reasoningEffort;
    init[QStringLiteral("system_prompt")] = config_.systemPrompt;
    init[QStringLiteral("tools")] = config_.tools;
    init[QStringLiteral("checkpointer_dir")] =
        QDir::homePath() + QStringLiteral("/.lazycoder/langchain");

    sendRequest(QStringLiteral("initialize"), init, [this, prompt](const QJsonObject &result) {
      if (!running_) return;
      if (result.contains(QStringLiteral("error"))) {
        failOnce(QStringLiteral("LazyHarness engine failed to start: ")
                     + result.value(QStringLiteral("error")).toString(),
                 false);
        return;
      }
      initialized_ = true;
      QJsonObject runParams;
      runParams[QStringLiteral("prompt")] = prompt;
      runParams[QStringLiteral("session_id")] = config_.sessionId;
      runParams[QStringLiteral("system_prompt")] = config_.systemPrompt;
      runParams[QStringLiteral("history")] = config_.history;
      sendRequest(QStringLiteral("run"), runParams, [this](const QJsonObject &runResult) {
        if (!running_) return;
        if (runResult.contains(QStringLiteral("error"))) {
          failOnce(QStringLiteral("LazyHarness engine failed: ")
                       + runResult.value(QStringLiteral("error")).toString(),
                   false);
          return;
        }
        finishOnce(runResult.value(QStringLiteral("final_response")).toString());
      });
    });
  });

  connect(process_, &QProcess::readyReadStandardOutput, this, [this] {
    buffer_ += QString::fromUtf8(process_->readAllStandardOutput());
    int pos = -1;
    while ((pos = buffer_.indexOf(QLatin1Char('\n'))) != -1) {
      const QString line = buffer_.left(pos).trimmed();
      buffer_.remove(0, pos + 1);
      if (!line.isEmpty()) handleLine(line);
    }
  });

  connect(process_, &QProcess::readyReadStandardError, this, [this] {
    stderrBuffer_ += QString::fromUtf8(process_->readAllStandardError());
    int pos = -1;
    while ((pos = stderrBuffer_.indexOf(QLatin1Char('\n'))) != -1) {
      const QString line = stderrBuffer_.left(pos).trimmed();
      stderrBuffer_.remove(0, pos + 1);
      if (!line.isEmpty()) logWarn(QStringLiteral("LazyHarness: ") + line);
    }
  });

  connect(process_, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
          [this](int exitCode, QProcess::ExitStatus) {
            if (!process_) return;
            // Take the process out of the member first: emitting `failed`
            // below runs user code that may finish/abort the engine again.
            QProcess *process = process_;
            process_ = nullptr;
            const bool wasRunning = running_ && !aborted_;
            const QString detail = stderrBuffer_.trimmed();
            running_ = false;
            process->deleteLater();
            if (wasRunning) {
              emit failed(QStringLiteral("LazyHarness engine exited unexpectedly (code %1)%2")
                              .arg(exitCode)
                              .arg(detail.isEmpty() ? QString() : QStringLiteral(": ") + detail),
                          false);
            }
          });

  connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
    if (!running_ || aborted_) return;
    if (error == QProcess::FailedToStart) {
      failOnce(QStringLiteral("Failed to start Python for LazyHarness. Reinstall LazyCoder to "
                              "use the bundled runtime, or install Python 3.10+ and retry."),
               false);
    } else {
      failOnce(QStringLiteral("LazyHarness engine process error (%1).").arg(int(error)), false);
    }
  });

  QString python = qEnvironmentVariable("LAZYCODER_LANGCHAIN_PYTHON");
  if (python.isEmpty()) python = bundledPython();
  if (python.isEmpty()) python = QStandardPaths::findExecutable(QStringLiteral("python3"));
  if (python.isEmpty()) python = QStandardPaths::findExecutable(QStringLiteral("python"));
  if (python.isEmpty()) {
    failOnce(QStringLiteral("Python 3.10+ was not found. Reinstall LazyCoder to use the "
                            "bundled LazyHarness runtime, or install Python and retry."),
             false);
    return;
  }
  QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
  // Keep a user's ~/.local site-packages from shadowing the bundled packages.
  environment.insert(QStringLiteral("PYTHONNOUSERSITE"), QStringLiteral("1"));
  environment.insert(QStringLiteral("PYTHONUNBUFFERED"), QStringLiteral("1"));
  process_->setProcessEnvironment(environment);
  process_->start(python, QStringList{wrapperPath_});
}

void LangChainEngine::abort()
{
  aborted_ = true;
  running_ = false;
  teardownProcess();
}

void LangChainEngine::sendToolResult(const QString &toolId, const QString &output, bool failed,
                                     const QString &error)
{
  QJsonObject data;
  data[QStringLiteral("id")] = toolId;
  data[QStringLiteral("output")] = output;
  data[QStringLiteral("failed")] = failed;
  if (!error.isEmpty()) data[QStringLiteral("error")] = error;

  QJsonObject params;
  params[QStringLiteral("type")] = QStringLiteral("toolCallResult");
  params[QStringLiteral("data")] = data;

  QJsonObject message;
  message[QStringLiteral("jsonrpc")] = QStringLiteral("2.0");
  message[QStringLiteral("method")] = QStringLiteral("notification");
  message[QStringLiteral("params")] = params;
  writeMessage(message);
}

void LangChainEngine::writeMessage(const QJsonObject &message)
{
  if (!process_ || process_->state() != QProcess::Running) return;
  process_->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
}

void LangChainEngine::sendRequest(const QString &method, const QJsonObject &params,
                                  const std::function<void(const QJsonObject &)> &onResult)
{
  if (!running_) return;
  const int id = nextId_++;
  if (onResult) pending_.insert(id, onResult);

  QJsonObject message;
  message[QStringLiteral("jsonrpc")] = QStringLiteral("2.0");
  message[QStringLiteral("id")] = id;
  message[QStringLiteral("method")] = method;
  message[QStringLiteral("params")] = params;
  writeMessage(message);
}

void LangChainEngine::handleLine(const QString &line)
{
  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(line.toUtf8(), &parseError);
  if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
    logWarn(QStringLiteral("LazyHarness: invalid JSON from engine: ") + parseError.errorString());
    return;
  }
  const QJsonObject message = doc.object();
  if (message.contains(QStringLiteral("id"))) {
    handleResponse(message);
  } else if (message.contains(QStringLiteral("method"))) {
    handleNotification(message);
  }
}

void LangChainEngine::handleResponse(const QJsonObject &message)
{
  const int id = message.value(QStringLiteral("id")).toInt();
  auto it = pending_.find(id);
  if (it == pending_.end()) {
    logWarn(QStringLiteral("LazyHarness: response for unknown request id %1").arg(id));
    return;
  }
  const auto callback = it.value();
  pending_.erase(it);

  if (message.contains(QStringLiteral("error"))) {
    const QJsonValue error = message.value(QStringLiteral("error"));
    QString text = error.isObject()
        ? error.toObject().value(QStringLiteral("message")).toString()
        : error.toString();
    if (text.isEmpty()) text = QStringLiteral("Unknown wrapper error");
    callback(QJsonObject{{QStringLiteral("error"), text}});
    return;
  }
  callback(message.value(QStringLiteral("result")).toObject());
}

void LangChainEngine::handleNotification(const QJsonObject &message)
{
  if (message.value(QStringLiteral("method")).toString() != QStringLiteral("notification")) return;

  const QJsonObject params = message.value(QStringLiteral("params")).toObject();
  const QString type = params.value(QStringLiteral("type")).toString();
  const QJsonObject data = params.value(QStringLiteral("data")).toObject();

  if (type == QStringLiteral("textDelta")) {
    const QString delta = data.value(QStringLiteral("delta")).toString();
    if (delta.isEmpty()) return;
    finalResponse_ += delta;
    emit textDelta(delta);
  } else if (type == QStringLiteral("reasoningDelta")) {
    const QString delta = data.value(QStringLiteral("delta")).toString();
    if (!delta.isEmpty()) emit reasoningDelta(delta);
  } else if (type == QStringLiteral("toolCallRequest")) {
    const QString id = data.value(QStringLiteral("id")).toString();
    const QString name = data.value(QStringLiteral("name")).toString();
    const QJsonObject input = data.value(QStringLiteral("input")).toObject();
    if (!id.isEmpty() && !name.isEmpty()) emit toolRequested(id, name, input);
  }
}

void LangChainEngine::finishOnce(const QString &finalResponse)
{
  if (!running_) return;
  running_ = false;
  teardownProcess();
  emit finished(finalResponse);
}

void LangChainEngine::failOnce(const QString &message, bool aborted)
{
  if (!running_) return;
  running_ = false;
  teardownProcess();
  emit failed(message, aborted);
}

void LangChainEngine::teardownProcess()
{
  if (!process_) return;
  QProcess *process = process_;
  process_ = nullptr;
  process->disconnect(this);
  if (process->state() != QProcess::NotRunning) {
    process->closeWriteChannel();
    process->kill();
    // Reap before deleteLater: a QProcess destroyed while still running
    // prints a warning and can leave the child unreaped.
    process->waitForFinished(1000);
  }
  process->deleteLater();
}

} // namespace lazycoder
