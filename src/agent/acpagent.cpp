#include "agent/acpagent.h"

#include "core/logger.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPointer>
#include <QProcessEnvironment>
#include <QUuid>

#include <stdexcept>

#ifdef Q_OS_UNIX
#include <csignal>
#include <unistd.h>
#endif

namespace lazycoder {

namespace {

void killProcessGroup(QProcess *process, bool hard)
{
  if (!process || process->state() == QProcess::NotRunning) return;
#ifdef Q_OS_UNIX
  const qint64 pid = process->processId();
  if (pid > 1) {
    ::kill(-static_cast<pid_t>(pid), hard ? SIGKILL : SIGTERM);
    return;
  }
#endif
  if (hard) process->kill();
  else process->terminate();
}

constexpr int kMaxLine = 32 * 1024 * 1024;
constexpr int kMaxLiveTerminals = 16;
constexpr int kMaxTotalTerminals = 64;

QString quoted(const QString &value)
{
  QString out = value;
  out.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
  return QLatin1Char('\'') + out + QLatin1Char('\'');
}

QString contentText(const QJsonValue &content)
{
  if (content.isString()) return content.toString();
  if (content.isArray()) {
    QStringList parts;
    for (const QJsonValue &value : content.toArray()) {
      const QString text = contentText(value);
      if (!text.isEmpty()) parts.append(text);
    }
    return parts.join(QLatin1Char('\n'));
  }
  if (!content.isObject()) return {};
  const QJsonObject object = content.toObject();
  const QString type = object.value(QStringLiteral("type")).toString();
  if (type == QStringLiteral("content") && object.contains(QStringLiteral("content"))) {
    return contentText(object.value(QStringLiteral("content")));
  }
  if (type == QStringLiteral("text") && object.value(QStringLiteral("text")).isString()) {
    return object.value(QStringLiteral("text")).toString();
  }
  if (type == QStringLiteral("resource_link")) {
    const QString label = object.value(QStringLiteral("title")).toString(
        object.value(QStringLiteral("name")).toString(QStringLiteral("resource"))).trimmed();
    const QString description = object.value(QStringLiteral("description")).toString().trimmed();
    const QString uri = object.value(QStringLiteral("uri")).toString().trimmed();
    const QString head = description.isEmpty() ? label : label + QStringLiteral(": ") + description;
    return uri.isEmpty() ? head : head + QLatin1Char('\n') + uri;
  }
  if (type == QStringLiteral("resource") && object.value(QStringLiteral("resource")).isObject()) {
    const QJsonObject resource = object.value(QStringLiteral("resource")).toObject();
    if (resource.value(QStringLiteral("text")).isString()) return resource.value(QStringLiteral("text")).toString();
    const QString mime = resource.value(QStringLiteral("mimeType")).toString();
    const QString uri = resource.value(QStringLiteral("uri")).toString();
    return QStringLiteral("[ACP binary resource%1%2]")
        .arg(mime.isEmpty() ? QString() : QStringLiteral(" (") + mime + QLatin1Char(')'))
        .arg(uri.isEmpty() ? QString() : QStringLiteral(": ") + uri);
  }
  if (type == QStringLiteral("image")) {
    const QString mime = object.value(QStringLiteral("mimeType")).toString(QStringLiteral("unknown type"));
    const QString uri = object.value(QStringLiteral("uri")).toString();
    return QStringLiteral("[ACP image (%1)%2]").arg(mime, uri.isEmpty() ? QString() : QStringLiteral(": ") + uri);
  }
  if (type == QStringLiteral("audio")) {
    return QStringLiteral("[ACP audio (%1)]")
        .arg(object.value(QStringLiteral("mimeType")).toString(QStringLiteral("unknown type")));
  }
  if (object.value(QStringLiteral("text")).isString()) return object.value(QStringLiteral("text")).toString();
  return {};
}

bool isTerminalStatus(const QString &status)
{
  return status == QStringLiteral("completed") || status == QStringLiteral("done")
      || status == QStringLiteral("failed") || status == QStringLiteral("error")
      || status == QStringLiteral("cancelled") || status == QStringLiteral("canceled");
}

QString normalizedToolName(const QString &name)
{
  // OpenCode prefixes MCP tools with their server name. The app's own bridge
  // server is `lazycoder` (see McpBridge::mcpServerFor); strip that prefix so
  // bridge tools use the same canonical names as the native loop (preview_*,
  // read_file, ...), keeping thread rows, thumbnails and the browser marker
  // consistent across engines.
  static const QString prefix = QStringLiteral("lazycoder_");
  return name.startsWith(prefix) ? name.mid(prefix.size()) : name;
}

QString canonicalToolName(const QJsonObject &update, const QString *knownName = nullptr)
{
  if (!update.value(QStringLiteral("name")).toString().isEmpty()) {
    return normalizedToolName(update.value(QStringLiteral("name")).toString());
  }
  if (knownName && !knownName->isEmpty() && *knownName != QStringLiteral("tool")) return *knownName;
  const QString title = update.value(QStringLiteral("title")).toString().trimmed();
  static const QRegularExpression titleShape(QStringLiteral("^[A-Za-z][A-Za-z0-9_.:-]*$"));
  if (!title.isEmpty() && titleShape.match(title).hasMatch()) return title;
  const QString kind = update.value(QStringLiteral("kind")).toString();
  static const QHash<QString, QString> kindToTool{
      {QStringLiteral("execute"), QStringLiteral("shell")}, {QStringLiteral("read"), QStringLiteral("read")},
      {QStringLiteral("edit"), QStringLiteral("edit")},     {QStringLiteral("delete"), QStringLiteral("edit")},
      {QStringLiteral("move"), QStringLiteral("edit")},     {QStringLiteral("search"), QStringLiteral("glob")},
      {QStringLiteral("fetch"), QStringLiteral("webfetch")}};
  if (kindToTool.contains(kind)) return kindToTool.value(kind);
  return title.isEmpty() ? (kind.isEmpty() ? QStringLiteral("tool") : kind) : title;
}

bool isMetadataOnlyOutput(const QJsonObject &raw)
{
  if (raw.size() != 1 || !raw.contains(QStringLiteral("metadata"))) return false;
  const QJsonObject metadata = raw.value(QStringLiteral("metadata")).toObject();
  return !metadata.contains(QStringLiteral("output")) && !metadata.contains(QStringLiteral("text"));
}

QString toolOutputText(const QJsonObject &update)
{
  const QJsonValue raw = update.value(QStringLiteral("rawOutput"));
  QString text;
  if (raw.isString()) {
    text = raw.toString();
  } else if (raw.isObject()) {
    const QJsonObject object = raw.toObject();
    if (object.value(QStringLiteral("text")).isString()) {
      text = object.value(QStringLiteral("text")).toString();
    } else if (object.value(QStringLiteral("output")).isString()) {
      text = object.value(QStringLiteral("output")).toString();
    } else if (object.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("output")).isString()) {
      text = object.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("output")).toString();
    } else if (object.value(QStringLiteral("content")).isArray()) {
      text = contentText(object.value(QStringLiteral("content")));
    } else if (object.value(QStringLiteral("stdout")).isString()
               || object.value(QStringLiteral("stderr")).isString()) {
      QStringList parts;
      if (object.value(QStringLiteral("stdout")).isString()) parts.append(object.value(QStringLiteral("stdout")).toString());
      if (object.value(QStringLiteral("stderr")).isString()) parts.append(object.value(QStringLiteral("stderr")).toString());
      text = parts.join(QLatin1Char('\n'));
    } else {
      const QString fromContent = contentText(update.value(QStringLiteral("content")));
      text = !fromContent.isEmpty() ? fromContent
                                    : (isMetadataOnlyOutput(object)
                                           ? QString()
                                           : QString::fromUtf8(QJsonDocument(object).toJson()));
    }
  } else {
    text = contentText(update.value(QStringLiteral("content")));
  }
  return stripOpenCodeEnvelope(text);
}

} // namespace

QJsonObject choosePermissionOption(bool read, bool write, bool commands,
                                   const QJsonObject &toolCall, const QJsonArray &options)
{
  const QString kind = toolCall.value(QStringLiteral("kind")).toString(QStringLiteral("other"));
  const bool requiredWrite = kind == QStringLiteral("edit") || kind == QStringLiteral("delete")
      || kind == QStringLiteral("move");
  const bool allowed = requiredWrite ? write : (kind == QStringLiteral("execute") ? commands : read);
  const QStringList wanted = allowed
      ? QStringList{QStringLiteral("allow_once"), QStringLiteral("allow_always")}
      : QStringList{QStringLiteral("reject_once"), QStringLiteral("reject_always")};
  for (const QString &type : wanted) {
    for (const QJsonValue &value : options) {
      const QJsonObject option = value.toObject();
      if (option.value(QStringLiteral("kind")).toString() == type) {
        return QJsonObject{{QStringLiteral("outcome"), QStringLiteral("selected")},
                           {QStringLiteral("optionId"), option.value(QStringLiteral("optionId"))}};
      }
    }
  }
  return QJsonObject{{QStringLiteral("outcome"), QStringLiteral("cancelled")}};
}

AcpAgent::AcpAgent(QObject *parent) : QObject(parent) {}

AcpAgent::~AcpAgent()
{
  closeConnection();
  for (auto it = terminals_.begin(); it != terminals_.end(); ++it) {
    if (it->process) {
      killProcessGroup(it->process, true);
      it->process->waitForFinished(300);
      delete it->process;
    }
    if (it->killTimer) delete it->killTimer;
  }
  if (process_) {
    killProcessGroup(process_, true);
    process_->waitForFinished(500);
    delete process_;
  }
}

void AcpAgent::start(const Config &config)
{
  if (process_) {
    process_->disconnect(this);
    killProcessGroup(process_, true);
    process_->deleteLater();
    process_ = nullptr;
  }
  config_ = config;
  phase_ = Phase::Starting;
  closed_ = false;
  aborted_ = false;
  settled_ = false;
  accepting_ = true;
  buffer_.clear();
  stderrTail_.clear();
  // Settle (and stop timers) instead of dropping pending callbacks:
  // nextId_ resets to 1, so a stale timer could expire a new request.
  failAllPending(QStringLiteral("The agent session restarted."));
  nextId_ = 1;
  tools_.clear();
  permissionDiffs_.clear();
  textState_.clear();
  think_ = ThinkTagSplitter();
  acpSessionId_.clear();

  spawnProcess();
  if (!process_) return;

  phase_ = Phase::Initializing;
  sendRequest(QStringLiteral("initialize"),
              QJsonObject{{QStringLiteral("protocolVersion"), 1},
                          {QStringLiteral("clientCapabilities"),
                           QJsonObject{{QStringLiteral("fs"),
                                        QJsonObject{{QStringLiteral("readTextFile"), true},
                                                    {QStringLiteral("writeTextFile"), true}}},
                                       {QStringLiteral("terminal"), true}}},
                          {QStringLiteral("clientInfo"),
                           QJsonObject{{QStringLiteral("name"), QStringLiteral("LazyCode")},
                                       {QStringLiteral("version"), QStringLiteral("0.6.2")}}}},
              45000,
              [this](const QJsonObject &, const QString &error) {
                if (aborted_) {
                  failTurn(QStringLiteral("Generation stopped"), true);
                  return;
                }
                if (!error.isEmpty()) {
                  failUnavailable(config_.label + QStringLiteral(" did not start an ACP session: ") + error);
                  return;
                }
                const auto openSession = [this](bool loadTried) {
                  (void)loadTried;
                  phase_ = Phase::SessionNew;
                  QJsonArray mcpServers = config_.mcpServers;
                  sendRequest(QStringLiteral("session/new"),
                              QJsonObject{{QStringLiteral("cwd"), config_.workspace},
                                          {QStringLiteral("mcpServers"), mcpServers}},
                              60000,
                              [this](const QJsonObject &result, const QString &error) {
                                if (aborted_) {
                                  failTurn(QStringLiteral("Generation stopped"), true);
                                  return;
                                }
                                if (!error.isEmpty()) {
                                  failUnavailable(config_.label + QStringLiteral(" could not create a session: ") + error);
                                  return;
                                }
                                acpSessionId_ = result.value(QStringLiteral("sessionId")).toString();
                                if (acpSessionId_.isEmpty()) {
                                  failUnavailable(config_.label + QStringLiteral(" did not return an ACP session id."));
                                  return;
                                }
                                const QJsonArray options = result.value(QStringLiteral("configOptions")).toArray();
                                QJsonObject modelOption;
                                for (const QJsonValue &value : options) {
                                  const QJsonObject option = value.toObject();
                                  if (option.value(QStringLiteral("id")).toString() == QStringLiteral("model")
                                      || option.value(QStringLiteral("configId")).toString() == QStringLiteral("model")) {
                                    modelOption = option;
                                    break;
                                  }
                                }
                                const auto beginPrompt = [this] {
                                  emit sessionId(acpSessionId_);
                                  phase_ = Phase::Prompting;
                                  sendRequest(QStringLiteral("session/prompt"),
                                              QJsonObject{{QStringLiteral("sessionId"), acpSessionId_},
                                                          {QStringLiteral("prompt"),
                                                           promptContent()}},
                                              0,
                                              [this](const QJsonObject &, const QString &error) {
                                                settled_ = true;
                                                flushThink();
                                                if (aborted_) {
                                                  failTurn(QStringLiteral("Generation stopped"), true);
                                                } else if (!error.isEmpty()) {
                                                  failTurn(error, false);
                                                } else {
                                                  phase_ = Phase::Done;
                                                  emit finished();
                                                }
                                              });
                                };
                                if (!config_.model.isEmpty() && !modelOption.isEmpty()) {
                                  sendRequest(QStringLiteral("session/set_config_option"),
                                              QJsonObject{{QStringLiteral("sessionId"), acpSessionId_},
                                                          {QStringLiteral("configId"), QStringLiteral("model")},
                                                          {QStringLiteral("value"), config_.model}},
                                              10000,
                                              [beginPrompt](const QJsonObject &, const QString &) { beginPrompt(); });
                                } else {
                                  beginPrompt();
                                }
                              });
                };

                if (!config_.sessionId.isEmpty()) {
                  phase_ = Phase::SessionLoad;
                  accepting_ = false;
                  sendRequest(QStringLiteral("session/load"),
                              QJsonObject{{QStringLiteral("sessionId"), config_.sessionId},
                                          {QStringLiteral("cwd"), config_.workspace},
                                          {QStringLiteral("mcpServers"), config_.mcpServers}},
                              30000,
                              [this, openSession](const QJsonObject &, const QString &error) {
                                textState_.clear();
                                tools_.clear();
                                permissionDiffs_.clear();
                                accepting_ = true;
                                if (aborted_) {
                                  failTurn(QStringLiteral("Generation stopped"), true);
                                  return;
                                }
                                if (!error.isEmpty()) {
                                  if (config_.requireExistingSession) {
                                    failUnavailable(config_.label
                                                    + QStringLiteral(" could not load its ACP session: ")
                                                    + error);
                                    return;
                                  }
                                  openSession(true);
                                  return;
                                }
                                acpSessionId_ = config_.sessionId;
                                emit sessionId(acpSessionId_);
                                phase_ = Phase::Prompting;
                                sendRequest(QStringLiteral("session/prompt"),
                                            QJsonObject{{QStringLiteral("sessionId"), acpSessionId_},
                                                        {QStringLiteral("prompt"), promptContent()}},
                                            0,
                                            [this](const QJsonObject &, const QString &error2) {
                                              settled_ = true;
                                              flushThink();
                                              if (aborted_) failTurn(QStringLiteral("Generation stopped"), true);
                                              else if (!error2.isEmpty()) failTurn(error2, false);
                                              else {
                                                phase_ = Phase::Done;
                                                emit finished();
                                              }
                                            });
                              });
                } else {
                  openSession(false);
                }
              });
}

QJsonArray AcpAgent::promptContent() const
{
  QJsonArray content{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                  {QStringLiteral("text"), config_.prompt}}};
  for (const QJsonValue &image : config_.promptImages)
    content.append(image);
  return content;
}

void AcpAgent::spawnProcess()
{
  QString program = config_.executable;
  QStringList args{QStringLiteral("acp")};
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  if (config_.openCode) ExternalAgent::prepareOpenCodeEnvironment(env);
  for (auto it = config_.environment.constBegin(); it != config_.environment.constEnd(); ++it) {
    env.insert(it.key(), it.value());
  }
  env.insert(QStringLiteral("NO_COLOR"), QStringLiteral("1"));
  env.insert(QStringLiteral("TERM"), QStringLiteral("dumb"));

  process_ = new QProcess(this);
#ifdef Q_OS_UNIX
  process_->setChildProcessModifier([] { ::setsid(); });
#endif
  process_->setWorkingDirectory(config_.workspace.isEmpty() ? QDir::currentPath() : config_.workspace);

  QProcessEnvironment sandboxEnv;
  if (config_.sandboxEnabled && Sandbox::wrap(program, args, config_.sandbox, &sandboxEnv)) {
    for (const QString &key : sandboxEnv.keys()) env.insert(key, sandboxEnv.value(key));
  }
  process_->setProcessEnvironment(env);
  process_->setProcessChannelMode(QProcess::SeparateChannels);

  connect(process_, &QProcess::readyReadStandardOutput, this, [this] {
    buffer_ += process_->readAllStandardOutput();
    if (buffer_.size() > kMaxLine) {
      buffer_.clear();
      failAllPending(QStringLiteral("The agent exceeded the ACP line limit."));
      failTurn(QStringLiteral("The agent exceeded the ACP line limit."), aborted_);
      closeConnection();
      return;
    }
    int offset = 0;
    int index = 0;
    while ((index = int(buffer_.indexOf('\n', offset))) >= 0) {
      const QString line = QString::fromUtf8(buffer_.mid(offset, index - offset)).trimmed();
      offset = index + 1;
      if (!line.isEmpty()) receiveLine(line);
    }
    if (offset > 0) buffer_.remove(0, offset);
  });
  connect(process_, &QProcess::readyReadStandardError, this, [this] {
    if (!process_) return;
    if (stderrTail_.size() < 4000) {
      stderrTail_ += QString::fromUtf8(process_->readAllStandardError());
      if (stderrTail_.size() > 4000) stderrTail_ = stderrTail_.right(4000);
    } else {
      process_->readAllStandardError();
    }
  });
  connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart) {
      failUnavailable(config_.label + QStringLiteral(" ACP could not start: ")
                      + (process_ ? process_->errorString() : QStringLiteral("spawn failed")));
    }
  });
  connect(process_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
    if (process_) {
      if (stderrTail_.size() < 4000) stderrTail_ += QString::fromUtf8(process_->readAllStandardError());
      process_->deleteLater();
      process_ = nullptr;
    }
    if (abortKillTimer_) {
      abortKillTimer_->stop();
      delete abortKillTimer_;
      abortKillTimer_ = nullptr;
    }
    // Reclaim spawned terminals and waiter timers when the ACP agent exits.
    for (QTimer *timer : std::as_const(waiterTimers_)) {
      if (timer) {
        timer->stop();
        timer->deleteLater();
      }
    }
    waiterTimers_.clear();
    for (auto it = terminals_.begin(); it != terminals_.end(); ++it) {
      it->waiters.clear();
      killTerminalRecord(it.value());
    }
    terminals_.clear();
    if (!settled_) {
      settled_ = true;
      failAllPending(QStringLiteral("The agent exited with code %1.").arg(code));
      if (aborted_) failTurn(QStringLiteral("Generation stopped"), true);
      else if (phase_ <= Phase::SessionNew) {
        failUnavailable(config_.label + QStringLiteral(" did not start an ACP session: exited with code ") + QString::number(code));
      } else {
        failTurn(QStringLiteral("The agent exited with code %1.").arg(code), false);
      }
    }
  });

  logInfo(QStringLiteral("acp %1: %2 %3").arg(config_.label, program, args.join(QLatin1Char(' ')).left(400)));
  process_->start(program, args);
}

void AcpAgent::sendLine(const QJsonObject &message)
{
  if (closed_ || !process_) return;
  process_->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
}

void AcpAgent::sendRequest(const QString &method, const QJsonObject &params, int timeoutMs,
                           const std::function<void(const QJsonObject &, const QString &)> &done)
{
  if (closed_ || !process_) {
    if (done) done(QJsonObject(), QStringLiteral("The agent is not running."));
    return;
  }
  const qint64 id = nextId_++;
  Pending pending;
  pending.done = done;
  if (timeoutMs > 0) {
    pending.timer = new QTimer(this);
    pending.timer->setSingleShot(true);
    pending.timer->setInterval(timeoutMs);
    connect(pending.timer, &QTimer::timeout, this, [this, id, method] {
      auto it = pending_.find(id);
      if (it == pending_.end()) return;
      Pending expired = it.value();
      pending_.remove(id);
      order_.removeAll(id);
      if (expired.timer) expired.timer->deleteLater();
      if (expired.done) expired.done(QJsonObject(), QStringLiteral("The agent did not answer ") + method + QStringLiteral(" in time."));
    });
    pending.timer->start();
  }
  pending_.insert(id, pending);
  order_.append(id);
  sendLine(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                       {QStringLiteral("id"), double(id)},
                       {QStringLiteral("method"), method},
                       {QStringLiteral("params"), params}});
  if (closed_) {
    pending_.remove(id);
    order_.removeAll(id);
    if (pending.timer) {
      pending.timer->stop();
      pending.timer->deleteLater();
    }
    if (done) done(QJsonObject(), QStringLiteral("The agent is not accepting requests."));
  }
}

void AcpAgent::notify(const QString &method, const QJsonObject &params)
{
  sendLine(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                       {QStringLiteral("method"), method},
                       {QStringLiteral("params"), params}});
}

void AcpAgent::respond(qint64 id, const QJsonObject &result)
{
  sendLine(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                       {QStringLiteral("id"), double(id)},
                       {QStringLiteral("result"), result}});
}

void AcpAgent::respondError(qint64 id, int code, const QString &message)
{
  sendLine(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                       {QStringLiteral("id"), double(id)},
                       {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), code},
                                                             {QStringLiteral("message"), message}}}});
}

void AcpAgent::settlePending(qint64 id, const QJsonObject &message)
{
  auto it = pending_.find(id);
  if (it == pending_.end()) return;
  Pending entry = it.value();
  pending_.remove(id);
  order_.removeAll(id);
  if (entry.timer) {
    entry.timer->stop();
    entry.timer->deleteLater();
  }
  const QJsonObject error = message.value(QStringLiteral("error")).toObject();
  if (!error.isEmpty()) {
    if (entry.done) entry.done(QJsonObject(), error.value(QStringLiteral("message")).toString(QStringLiteral("The agent reported an error.")));
  } else if (entry.done) {
    entry.done(message.value(QStringLiteral("result")).toObject(), QString());
  }
}

void AcpAgent::receiveLine(const QString &line)
{
  const QJsonDocument doc = QJsonDocument::fromJson(line.toUtf8());
  if (!doc.isObject()) return;
  const QJsonObject message = doc.object();

  if (message.value(QStringLiteral("method")).isString()) {
    const QString method = message.value(QStringLiteral("method")).toString();
    const QJsonObject params = message.value(QStringLiteral("params")).toObject();
    if (!message.contains(QStringLiteral("id")) || message.value(QStringLiteral("id")).isNull()) {
      handleNotification(method, params);
      return;
    }
    const qint64 id = qint64(message.value(QStringLiteral("id")).toDouble());
    handleRequest(id, method, params);
    return;
  }

  // Response: match by id, or oldest pending when the agent omits it (agy).
  qint64 id = -1;
  if (message.contains(QStringLiteral("id")) && !message.value(QStringLiteral("id")).isNull()) {
    id = qint64(message.value(QStringLiteral("id")).toDouble());
  } else {
    while (id < 0 && !order_.isEmpty()) {
      const qint64 next = order_.first();
      if (pending_.contains(next)) id = next;
      else order_.removeFirst();
    }
  }
  if (id >= 0) settlePending(id, message);
}

void AcpAgent::failAllPending(const QString &message)
{
  const QHash<qint64, Pending> all = pending_;
  pending_.clear();
  order_.clear();
  for (auto it = all.constBegin(); it != all.constEnd(); ++it) {
    if (it->timer) it->timer->deleteLater();
    if (it->done) it->done(QJsonObject(), message);
  }
}

void AcpAgent::closeConnection()
{
  closed_ = true;
  if (process_) {
    killProcessGroup(process_, false);
    QPointer<QProcess> process = process_;
    QTimer::singleShot(800, this, [process] {
      killProcessGroup(process.data(), true);
    });
  }
}

void AcpAgent::handleNotification(const QString &method, const QJsonObject &params)
{
  if (method != QStringLiteral("session/update") || !accepting_) return;
  if (!acpSessionId_.isEmpty()) {
    const QString paramSession = params.value(QStringLiteral("sessionId")).toString();
    if (!paramSession.isEmpty() && paramSession != acpSessionId_) return;
  }
  normalizeUpdate(params.value(QStringLiteral("update")).toObject());
}

void AcpAgent::handleRequest(qint64 id, const QString &method, const QJsonObject &params)
{
  if (aborted_) {
    if (method == QStringLiteral("session/request_permission")) {
      respond(id, QJsonObject{{QStringLiteral("outcome"), QJsonObject{{QStringLiteral("outcome"), QStringLiteral("cancelled")}}}});
    } else {
      respondError(id, -32000, QStringLiteral("Generation stopped"));
    }
    return;
  }
  try {
    if (method == QStringLiteral("fs/read_text_file")) {
      if (!readTextFileHandler) throw std::runtime_error("Reading files is not available.");
      respond(id, readTextFileHandler(params));
    } else if (method == QStringLiteral("fs/write_text_file")) {
      if (!writeTextFileHandler) throw std::runtime_error("Writing files is not available.");
      writeTextFileHandler(params);
      respond(id, QJsonObject());
    } else if (method == QStringLiteral("session/request_permission")) {
      // Remember the diff attached to the ask: OpenCode's write tool only
      // reports text on completion, so undo/change tracking needs it here.
      const QJsonObject toolCall = params.value(QStringLiteral("toolCall")).toObject();
      QString toolId = toolCall.value(QStringLiteral("toolCallId")).toString();
      if (toolId.isEmpty()) toolId = toolCall.value(QStringLiteral("id")).toString();
      if (!toolId.isEmpty()) {
        const QString name = canonicalToolName(toolCall);
        const QJsonObject diff = extractToolDiffFor(
            name, toolCall.value(QStringLiteral("rawInput")).toObject(),
            toolCall.value(QStringLiteral("_meta")).toObject(),
            toolCall.value(QStringLiteral("content")));
        if (!diff.isEmpty()) permissionDiffs_.insert(toolId, diff);
      }
      if (permissionHandler) respond(id, permissionHandler(params));
      else respond(id, QJsonObject{{QStringLiteral("outcome"), QJsonObject{{QStringLiteral("outcome"), QStringLiteral("cancelled")}}}});
    } else if (method == QStringLiteral("terminal/create")) {
      respond(id, createTerminal(params));
    } else if (method == QStringLiteral("terminal/output")) {
      respond(id, terminalOutput(params));
    } else if (method == QStringLiteral("terminal/wait_for_exit")) {
      if (auto immediate = waitForExit(id, params)) respond(id, *immediate);
    } else if (method == QStringLiteral("terminal/kill")) {
      const QString terminalId = params.value(QStringLiteral("terminalId")).toString();
      auto it = terminals_.find(terminalId);
      if (it != terminals_.end()) killTerminalRecord(it.value());
      respond(id, QJsonObject());
    } else if (method == QStringLiteral("terminal/release")) {
      releaseTerminal(params.value(QStringLiteral("terminalId")).toString());
      respond(id, QJsonObject());
    } else if (method == QStringLiteral("question")
               || method == QStringLiteral("session/request_question")
               || method == QStringLiteral("elicitation/create")) {
      if (questionHandler) respond(id, questionHandler(params));
      else respondError(id, -32000, QStringLiteral("Question handling is not available."));
    } else {
      respondError(id, -32000, QStringLiteral("Unsupported client method: ") + method);
    }
  } catch (const std::exception &error) {
    respondError(id, -32000, QString::fromUtf8(error.what()));
  }
}

void AcpAgent::emitTextEvent(const QString &delta)
{
  for (const auto &piece : think_.push(delta)) {
    if (piece.first) emit reasoningDelta(piece.second);
    else emit textDelta(piece.second);
  }
}

void AcpAgent::flushThink()
{
  for (const auto &piece : think_.flush()) {
    if (piece.first) emit reasoningDelta(piece.second);
    else emit textDelta(piece.second);
  }
}

void AcpAgent::normalizeUpdate(const QJsonObject &update)
{
  if (update.isEmpty()) return;
  const QString kind = update.value(QStringLiteral("sessionUpdate")).toString();

  const auto pushCumulative = [this](const QString &type, const QString &key, const QString &nextText) {
    if (nextText.isEmpty()) return;
    const QString previous = textState_.value(key);
    // Servers that stream chunks and then send the completed cumulative
    // part would otherwise duplicate the whole text: emit only the suffix
    // the chunks have not covered yet, and never regress the watermark.
    QString delta;
    if (previous.isEmpty()) {
      delta = nextText;
    } else if (nextText.startsWith(previous)) {
      delta = nextText.mid(previous.size());
    } else if (previous.startsWith(nextText)) {
      return; // cumulative behind the chunks already streamed
    } else {
      delta = nextText;
    }
    textState_.insert(key, nextText.size() >= previous.size() ? nextText : previous);
    if (delta.isEmpty()) return;
    if (type == QStringLiteral("thinking")) emit reasoningDelta(delta);
    else emitTextEvent(delta);
  };

  const auto normalizeTodoEntries = [](const QJsonArray &entries) {
    QJsonArray out;
    for (const QJsonValue &val : entries) {
      if (!val.isObject()) continue;
      const QJsonObject obj = val.toObject();
      QString text = obj.value(QStringLiteral("content")).toString().trimmed();
      if (text.isEmpty()) text = obj.value(QStringLiteral("text")).toString().trimmed();
      if (text.isEmpty()) text = obj.value(QStringLiteral("title")).toString().trimmed();
      if (text.isEmpty()) continue;
      QString status = obj.value(QStringLiteral("status")).toString(
          obj.value(QStringLiteral("state")).toString()).trimmed().toLower();
      if (status == QStringLiteral("done") || status == QStringLiteral("complete")
          || status == QStringLiteral("completed")) {
        status = QStringLiteral("completed");
      } else if (status == QStringLiteral("in_progress") || status == QStringLiteral("in-progress")
                 || status == QStringLiteral("active") || status == QStringLiteral("running")) {
        status = QStringLiteral("in_progress");
      } else {
        status = QStringLiteral("pending");
      }
      QJsonObject item{{QStringLiteral("content"), text},
                       {QStringLiteral("status"), status}};
      const QString priority = obj.value(QStringLiteral("priority")).toString().trimmed();
      if (!priority.isEmpty()) item[QStringLiteral("priority")] = priority;
      out.append(item);
    }
    return out;
  };
  const auto maybeEmitTodoFromTool = [this, &normalizeTodoEntries](const QString &toolName,
                                                                   const QJsonObject &input) {
    const QString lower = toolName.trimmed().toLower();
    QJsonArray arr;
    if (input.value(QStringLiteral("todos")).isArray())
      arr = input.value(QStringLiteral("todos")).toArray();
    else if ((lower == QStringLiteral("todowrite") || lower == QStringLiteral("todo_write")
              || lower == QStringLiteral("todo") || lower == QStringLiteral("plan"))
             && input.value(QStringLiteral("entries")).isArray())
      arr = input.value(QStringLiteral("entries")).toArray();
    if (!arr.isEmpty()) {
      const QJsonArray normalized = normalizeTodoEntries(arr);
      if (!normalized.isEmpty()) emit planUpdated(normalized);
    }
  };

  if (kind == QStringLiteral("plan")) {
    const QJsonArray entries = update.value(QStringLiteral("entries")).isArray()
        ? update.value(QStringLiteral("entries")).toArray()
        : update.value(QStringLiteral("todos")).toArray();
    emit planUpdated(normalizeTodoEntries(entries));
    return;
  }

  if (kind == QStringLiteral("agent_message_chunk")) {
    const QString delta = contentText(update.value(QStringLiteral("content")));
    if (!delta.isEmpty()) {
      // Track chunk-accumulated text so the cumulative agent_message that
      // follows does not replay it.
      const QString key = QStringLiteral("msg:")
          + update.value(QStringLiteral("messageId")).toString(QStringLiteral("default"));
      textState_[key] += delta;
      emitTextEvent(delta);
    }
  } else if (kind == QStringLiteral("agent_thought_chunk")) {
    const QString delta = contentText(update.value(QStringLiteral("content")));
    if (!delta.isEmpty()) {
      const QString key = QStringLiteral("thought:")
          + update.value(QStringLiteral("messageId")).toString(QStringLiteral("default"));
      textState_[key] += delta;
      emit reasoningDelta(delta);
    }
  } else if (kind == QStringLiteral("agent_message")) {
    pushCumulative(QStringLiteral("text"),
                   QStringLiteral("msg:") + update.value(QStringLiteral("messageId")).toString(QStringLiteral("default")),
                   contentText(update.value(QStringLiteral("content"))));
  } else if (kind == QStringLiteral("agent_thought")) {
    pushCumulative(QStringLiteral("thinking"),
                   QStringLiteral("thought:") + update.value(QStringLiteral("messageId")).toString(QStringLiteral("default")),
                   contentText(update.value(QStringLiteral("content"))));
  } else if (kind == QStringLiteral("session_info_update")) {
    const QJsonObject meta = update.value(QStringLiteral("_meta")).toObject();
    const QJsonValue compaction = meta.value(QStringLiteral("opencode/compaction"));
    if (compaction.isObject()) emit compactionUpdated(compaction.toObject());
  } else if (kind == QStringLiteral("retry") || kind == QStringLiteral("session_retry")) {
    emit retrying(qMax(1, int(update.value(QStringLiteral("attempt")).toDouble(1))),
                  update.value(QStringLiteral("message")).toString(
                      update.value(QStringLiteral("reason")).toString(QStringLiteral("Retrying provider request…"))).left(400),
                  qint64(update.value(QStringLiteral("delayMs")).toDouble(0)));
  } else if (kind == QStringLiteral("tool_call")) {
    const QString id = update.value(QStringLiteral("toolCallId")).toString();
    if (id.isEmpty()) return;
    const QString name = canonicalToolName(update);
    const QJsonObject input = update.value(QStringLiteral("rawInput")).toObject();
    maybeEmitTodoFromTool(name, input);
    tools_.insert(id, {name, input});
    QJsonObject startExtra{{QStringLiteral("id"), id}, {QStringLiteral("name"), name}, {QStringLiteral("input"), input}};
    const QString title = update.value(QStringLiteral("title")).toString();
    emit toolStarted(id, name, title.isEmpty() || title == name ? input : input);
    Q_UNUSED(startExtra);
    const QString status = update.value(QStringLiteral("status")).toString();
    if (isTerminalStatus(status)) {
      tools_.remove(id);
      const bool failedTool = status == QStringLiteral("failed");
      QJsonObject diff = extractToolDiffFor(name, input, update.value(QStringLiteral("_meta")).toObject(),
                                            update.value(QStringLiteral("content")));
      if (diff.isEmpty()) diff = permissionDiffs_.take(id);
      else permissionDiffs_.remove(id);
      QJsonObject extra{{QStringLiteral("diff"), diff},
                        {QStringLiteral("rawOutput"), update.value(QStringLiteral("rawOutput"))}};
      int exitCode = 0;
      if (extractToolExitCodeFor(update.value(QStringLiteral("_meta")).toObject(),
                                 update.value(QStringLiteral("rawOutput")), &exitCode)) {
        extra[QStringLiteral("exitCode")] = exitCode;
      }
      if (extra.value(QStringLiteral("diff")).toObject().isEmpty()) extra.remove(QStringLiteral("diff"));
      emit toolFinished(id, toolOutputText(update).left(8000), failedTool, extra);
    }
  } else if (kind == QStringLiteral("tool_call_content_chunk")) {
    const QString id = update.value(QStringLiteral("toolCallId")).toString();
    if (id.isEmpty()) return;
    const QJsonObject content = update.value(QStringLiteral("content")).toObject();
    QString text;
    if (content.value(QStringLiteral("type")).toString() == QStringLiteral("content")) {
      text = contentText(content.value(QStringLiteral("content")));
    } else if (content.value(QStringLiteral("type")).toString() == QStringLiteral("diff")) {
      text = content.value(QStringLiteral("newText")).toString();
    }
    if (!text.isEmpty()) emit toolUpdated(id, QJsonObject(), text);
  } else if (kind == QStringLiteral("tool_call_update")) {
    const QString id = update.value(QStringLiteral("toolCallId")).toString();
    if (id.isEmpty()) return;
    const QString status = update.value(QStringLiteral("status")).toString();
    const auto knownIt = tools_.find(id);
    const bool terminal = isTerminalStatus(status);
    if (knownIt == tools_.end() && !terminal) {
      const QString name = canonicalToolName(update);
      const QJsonObject input = update.value(QStringLiteral("rawInput")).toObject();
      tools_.insert(id, {name, input});
      emit toolStarted(id, name, input);
      return;
    }
    if (knownIt != tools_.end() && !terminal) {
      const QString nextName = update.value(QStringLiteral("name")).toString();
      const QString nextTitle = update.value(QStringLiteral("title")).toString();
      const QString chunkOutput = contentText(update.value(QStringLiteral("content")));
      const QJsonValue rawInput = update.value(QStringLiteral("rawInput"));
      if (!nextName.isEmpty() || !nextTitle.isEmpty() || !rawInput.isUndefined() || !chunkOutput.isEmpty()) {
        if (!nextName.isEmpty()) knownIt->name = normalizedToolName(nextName);
        if (!rawInput.isUndefined()) knownIt->input = rawInput.toObject();
        maybeEmitTodoFromTool(knownIt->name, knownIt->input);
        emit toolUpdated(id, rawInput.isUndefined() ? QJsonObject() : rawInput.toObject(), chunkOutput);
      }
      return;
    }
    if (terminal) {
      QString knownName;
      QJsonObject input;
      if (knownIt != tools_.end()) {
        knownName = knownIt->name;
        input = knownIt->input;
      }
      const QString name = canonicalToolName(update, knownIt != tools_.end() ? &knownName : nullptr);
      if (!update.value(QStringLiteral("rawInput")).isUndefined()) {
        input = update.value(QStringLiteral("rawInput")).toObject();
      }
      if (knownIt == tools_.end()) emit toolStarted(id, name, input);
      tools_.remove(id);
      const bool failedTool = status == QStringLiteral("failed");
      QJsonObject extra;
      QJsonObject diff = extractToolDiffFor(name, input, update.value(QStringLiteral("_meta")).toObject(),
                                            update.value(QStringLiteral("content")));
      if (diff.isEmpty()) diff = permissionDiffs_.take(id);
      else permissionDiffs_.remove(id);
      if (!diff.isEmpty()) extra[QStringLiteral("diff")] = diff;
      int exitCode = 0;
      if (extractToolExitCodeFor(update.value(QStringLiteral("_meta")).toObject(),
                                 update.value(QStringLiteral("rawOutput")), &exitCode)) {
        extra[QStringLiteral("exitCode")] = exitCode;
      }
      emit toolFinished(id, toolOutputText(update).left(8000), failedTool, extra);
    }
  }
}

QJsonObject AcpAgent::createTerminal(const QJsonObject &params)
{
  const QString command = params.value(QStringLiteral("command")).toString();
  if (command.trimmed().isEmpty()) throw std::runtime_error("Terminal command is required.");
  int liveCount = 0;
  for (auto it = terminals_.constBegin(); it != terminals_.constEnd(); ++it) {
    if (!it->exited) ++liveCount;
  }
  if (liveCount >= kMaxLiveTerminals) {
    throw std::runtime_error("Too many concurrent ACP terminals (16).");
  }
  if (terminals_.size() >= kMaxTotalTerminals) {
    for (auto it = terminals_.begin(); it != terminals_.end();) {
      if (it->exited) {
        if (it->process) delete it->process;
        it = terminals_.erase(it);
      } else {
        ++it;
      }
      if (terminals_.size() < kMaxTotalTerminals) break;
    }
    if (terminals_.size() >= kMaxTotalTerminals) {
      throw std::runtime_error("Too many ACP terminals (64).");
    }
  }

  QString dir = config_.workspace;
  const QString cwdParam = params.value(QStringLiteral("cwd")).toString();
  if (!cwdParam.isEmpty()) {
    const QString resolved = QDir::cleanPath(cwdParam);
    const QString canonicalRoot = QFileInfo(config_.workspace).canonicalFilePath();
    const QString rootBase = canonicalRoot.isEmpty() ? QDir::cleanPath(config_.workspace) : canonicalRoot;
    const QString realDir = QFileInfo(resolved).canonicalFilePath();
    const QString checkDir = realDir.isEmpty() ? resolved : realDir;
    if (checkDir != rootBase && !checkDir.startsWith(rootBase + QLatin1Char('/'))) {
      throw std::runtime_error("The agent asked for a directory outside the workspace: " + checkDir.toStdString());
    }
    dir = checkDir;
  }

  QStringList args;
  for (const QJsonValue &value : params.value(QStringLiteral("args")).toArray()) {
    args.append(value.toString());
  }

  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  for (const QString &key : env.keys()) {
    if (key.startsWith(QStringLiteral("LAZYCODER_MCP_"))) env.remove(key);
  }
  for (const QJsonValue &value : params.value(QStringLiteral("env")).toArray()) {
    const QJsonObject entry = value.toObject();
    const QString name = entry.value(QStringLiteral("name")).toString();
    if (name.isEmpty() || name.startsWith(QStringLiteral("LAZYCODER_MCP_"))) continue;
    env.insert(name, entry.value(QStringLiteral("value")).toString());
  }
  for (auto it = config_.environment.constBegin(); it != config_.environment.constEnd(); ++it) {
    env.insert(it.key(), it.value());
  }
  env.insert(QStringLiteral("TERM"), QStringLiteral("dumb"));
  env.insert(QStringLiteral("CI"), QStringLiteral("1"));

  QString program = command;
  QStringList programArgs = args;
  QProcessEnvironment sandboxEnv;
  if (config_.sandboxEnabled && Sandbox::wrap(program, programArgs, config_.sandbox, &sandboxEnv)) {
    for (const QString &key : sandboxEnv.keys()) env.insert(key, sandboxEnv.value(key));
  }

  const int requestedLimit = int(params.value(QStringLiteral("outputByteLimit")).toDouble());
  const int limit = qBound(1024, requestedLimit > 0 ? requestedLimit : 200000, 400000);
  const QString terminalId = QStringLiteral("acp_") + QUuid::createUuid().toString(QUuid::WithoutBraces);

  auto *process = new QProcess(this);
#ifdef Q_OS_UNIX
  process->setChildProcessModifier([] { ::setsid(); });
#endif
  process->setWorkingDirectory(dir);
  process->setProcessEnvironment(env);
  process->setProcessChannelMode(QProcess::SeparateChannels);

  Terminal &terminal = terminals_[terminalId];
  terminal.process = process;
  terminal.command = args.isEmpty() ? command
                                    : command + QLatin1Char(' ') + args.join(QLatin1Char(' '));
  terminal.limit = limit;

  const auto append = [this, terminalId](const QByteArray &bytes) {
    auto it = terminals_.find(terminalId);
    if (it == terminals_.end()) return;
    it->output += QString::fromUtf8(bytes);
    if (it->output.size() > it->limit) it->output = it->output.right(it->limit);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - lastTerminalNotifyMs_ >= 250) {
      lastTerminalNotifyMs_ = now;
      emit terminalsChanged();
    }
  };
  connect(process, &QProcess::readyReadStandardOutput, this, [process, append] {
    append(process->readAllStandardOutput());
  });
  connect(process, &QProcess::readyReadStandardError, this, [process, append] {
    append(process->readAllStandardError());
  });
  connect(process, &QProcess::errorOccurred, this, [this, terminalId](QProcess::ProcessError) {
    auto it = terminals_.find(terminalId);
    if (it == terminals_.end() || it->exited) return;
    it->output += QStringLiteral("\n[") + (it->process ? it->process->errorString() : QString()) + QStringLiteral("]\n");
    it->exited = true;
    it->hasExitCode = true;
    it->exitCode = 1;
    const QJsonObject status = exitStatusOf(it.value());
    for (const auto &waiter : it->waiters) waiter(status);
    it->waiters.clear();
    emit terminalsChanged();
  });
  connect(process, &QProcess::finished, this, [this, terminalId](int code, QProcess::ExitStatus status) {
    auto it = terminals_.find(terminalId);
    if (it == terminals_.end()) return;
    it->exited = true;
    if (status == QProcess::NormalExit) {
      it->hasExitCode = true;
      it->exitCode = code;
      it->signal.clear();
    } else {
      it->hasExitCode = false;
      it->signal = QStringLiteral("SIGTERM");
    }
    if (it->killTimer) {
      it->killTimer->stop();
      it->killTimer->deleteLater();
      it->killTimer = nullptr;
    }
    const QJsonObject exitStatus = exitStatusOf(it.value());
    for (const auto &waiter : it->waiters) waiter(exitStatus);
    it->waiters.clear();
    emit terminalsChanged();
  });

  process->start(program, programArgs);
  emit terminalsChanged();
  return QJsonObject{{QStringLiteral("terminalId"), terminalId}};
}

QJsonObject AcpAgent::exitStatusOf(const Terminal &terminal) const
{
  return QJsonObject{
      {QStringLiteral("exitCode"),
       terminal.hasExitCode ? QJsonValue(double(terminal.exitCode)) : QJsonValue(QJsonValue::Null)},
      {QStringLiteral("signal"),
       terminal.signal.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(terminal.signal)}};
}

QJsonObject AcpAgent::terminalOutput(const QJsonObject &params)
{
  const QString terminalId = params.value(QStringLiteral("terminalId")).toString();
  auto it = terminals_.constFind(terminalId);
  if (it == terminals_.constEnd()) throw std::runtime_error("Unknown terminal");
  QJsonObject result{{QStringLiteral("output"), it->output}, {QStringLiteral("truncated"), false}};
  if (it->exited) result[QStringLiteral("exitStatus")] = exitStatusOf(it.value());
  return result;
}

std::optional<QJsonObject> AcpAgent::waitForExit(qint64 requestId, const QJsonObject &params)
{
  const QString terminalId = params.value(QStringLiteral("terminalId")).toString();
  auto it = terminals_.find(terminalId);
  if (it == terminals_.end()) throw std::runtime_error("Unknown terminal");
  if (it->exited) return exitStatusOf(it.value());

  auto *timer = new QTimer(this);
  timer->setSingleShot(true);
  timer->setInterval(600000);
  const QString waiterKey = QStringLiteral("%1:%2").arg(terminalId).arg(requestId);
  waiterTimers_.insert(waiterKey, timer);
  connect(timer, &QTimer::timeout, this, [this, timer, terminalId, requestId, waiterKey] {
    waiterTimers_.remove(waiterKey);
    timer->deleteLater();
    auto recordIt = terminals_.find(terminalId);
    if (recordIt != terminals_.end()) {
      const QString prefix = terminalId + QLatin1Char(':');
      for (auto wit = waiterTimers_.begin(); wit != waiterTimers_.end();) {
        if (wit.key().startsWith(prefix)) {
          if (wit.value()) {
            wit.value()->stop();
            wit.value()->deleteLater();
          }
          wit = waiterTimers_.erase(wit);
        } else {
          ++wit;
        }
      }
      recordIt->waiters.clear();
      killTerminalRecord(recordIt.value());
    }
    respondError(requestId, -32000, QStringLiteral("The command did not exit within 10 minutes."));
  });
  timer->start();
  it->waiters.append([this, requestId, waiterKey](const QJsonObject &exitStatus) {
    if (auto *timer = waiterTimers_.take(waiterKey)) {
      timer->stop();
      timer->deleteLater();
    }
    respond(requestId, exitStatus);
  });
  return std::nullopt;
}

void AcpAgent::killTerminalRecord(Terminal &terminal)
{
  if (terminal.exited || !terminal.process) return;
  killProcessGroup(terminal.process, false);
  if (!terminal.killTimer) {
    QPointer<QProcess> process = terminal.process;
    terminal.killTimer = new QTimer(this);
    terminal.killTimer->setSingleShot(true);
    terminal.killTimer->setInterval(800);
    connect(terminal.killTimer, &QTimer::timeout, this, [process] {
      killProcessGroup(process.data(), true);
    });
    terminal.killTimer->start();
  }
}

void AcpAgent::releaseTerminal(const QString &terminalId)
{
  auto it = terminals_.find(terminalId);
  if (it == terminals_.end()) return;
  Terminal record = it.value();
  terminals_.erase(it);
  if (record.process) {
    record.process->disconnect(this);
    killProcessGroup(record.process, false);
    QPointer<QProcess> process = record.process;
    QTimer::singleShot(800, this, [process] {
      killProcessGroup(process.data(), true);
      if (process) process->deleteLater();
    });
  }
  if (!record.exited) {
    const QJsonObject status{{QStringLiteral("exitCode"), QJsonValue(QJsonValue::Null)},
                             {QStringLiteral("signal"), QStringLiteral("SIGTERM")}};
    for (const auto &waiter : record.waiters) waiter(status);
  }
  if (record.killTimer) record.killTimer->deleteLater();
  emit terminalsChanged();
}

QVector<AcpAgent::LiveTerminal> AcpAgent::liveTerminals() const
{
  QVector<LiveTerminal> out;
  out.reserve(terminals_.size());
  for (auto it = terminals_.constBegin(); it != terminals_.constEnd(); ++it) {
    const Terminal &t = it.value();
    LiveTerminal row;
    row.id = it.key();
    row.command = t.command.isEmpty() ? it.key() : t.command;
    row.output = t.output;
    row.running = !t.exited && t.process && t.process->state() != QProcess::NotRunning;
    row.hasExitCode = t.hasExitCode;
    row.exitCode = t.exitCode;
    out.append(row);
  }
  return out;
}

bool AcpAgent::stopTerminal(const QString &terminalId)
{
  auto it = terminals_.find(terminalId);
  if (it == terminals_.end()) return false;
  killTerminalRecord(it.value());
  emit terminalsChanged();
  return true;
}

QVector<AcpAgent::DetachedTerminal> AcpAgent::detachLiveTerminals()
{
  QVector<DetachedTerminal> out;
  for (auto it = terminals_.begin(); it != terminals_.end();) {
    Terminal &terminal = it.value();
    if (terminal.exited || !terminal.process || terminal.process->state() == QProcess::NotRunning) {
      ++it;
      continue;
    }
    // 模型回复已结束但终端仍在运行：移交给后台管理器，不能随 ACP 进程一起杀掉。
    QObject::disconnect(terminal.process, nullptr, this, nullptr);
    if (terminal.killTimer) {
      terminal.killTimer->stop();
      terminal.killTimer->deleteLater();
      terminal.killTimer = nullptr;
    }
    terminal.waiters.clear();
    DetachedTerminal detached;
    detached.command = terminal.command.isEmpty() ? it.key() : terminal.command;
    detached.process = terminal.process;
    detached.output = terminal.output;
    it = terminals_.erase(it);
    out.append(detached);
  }
  return out;
}

void AcpAgent::abort()
{
  if (aborted_) return;
  aborted_ = true;
  if (!acpSessionId_.isEmpty()) {
    notify(QStringLiteral("session/cancel"), QJsonObject{{QStringLiteral("sessionId"), acpSessionId_}});
  }
  if (process_) {
    QPointer<QProcess> process = process_;
    abortKillTimer_ = new QTimer(this);
    abortKillTimer_->setSingleShot(true);
    abortKillTimer_->setInterval(1500);
    connect(abortKillTimer_, &QTimer::timeout, this, [process] {
      // Escalate to SIGKILL: the agent already ignored session/cancel, so
      // a second SIGTERM (terminate) may never settle the turn.
      killProcessGroup(process.data(), true);
    });
    abortKillTimer_->start();
  }
}

void AcpAgent::failUnavailable(const QString &message)
{
  phase_ = Phase::Done;
  settled_ = true;
  closeConnection();
  QString detail = message;
  const QString stderrText = stderrTail_.trimmed();
  if (!stderrText.isEmpty() && !detail.contains(stderrText.left(120))) {
    detail += QStringLiteral(": ") + stderrText.right(600);
  }
  emit unavailable(detail);
}

void AcpAgent::failTurn(const QString &message, bool aborted)
{
  phase_ = Phase::Done;
  settled_ = true;
  closeConnection();
  emit failed(message, aborted);
}

} // namespace lazycoder
