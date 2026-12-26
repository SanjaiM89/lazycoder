#include "agent/mcpclient.h"

#include "core/logger.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

#ifdef Q_OS_UNIX
#include <csignal>
#include <unistd.h>
#endif

#if defined(Q_OS_WIN)
#include <windows.h>
#endif

namespace lazycoder {

namespace {

QJsonObject rpcErrorMessage(const QJsonValue &id, const QString &message, int code = -32000)
{
  return QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                     {QStringLiteral("id"), id},
                     {QStringLiteral("error"),
                      QJsonObject{{QStringLiteral("code"), code},
                                  {QStringLiteral("message"), message}}}};
}

QJsonObject rpcErrorForId(int id, const QString &message, int code = -32000)
{
  return rpcErrorMessage(QJsonValue(id), message, code);
}

QStringList lowercaseWords(const QString &text)
{
  QStringList out;
  static const QRegularExpression nonAlnum(QStringLiteral("[^a-z0-9]+"));
  for (const QString &word : text.toLower().split(nonAlnum, Qt::SkipEmptyParts))
    out << word;
  return out;
}

bool hasAny(const QStringList &words, std::initializer_list<const char *> candidates)
{
  for (const char *candidate : candidates) {
    if (words.contains(QString::fromLatin1(candidate))) return true;
  }
  return false;
}

bool hasAnyIn(const QStringList &words, const QStringList &candidates)
{
  for (const QString &candidate : candidates) {
    if (words.contains(candidate)) return true;
  }
  return false;
}

bool containsAnySubstring(const QString &text, std::initializer_list<const char *> needles)
{
  for (const char *needle : needles) {
    if (text.contains(QString::fromLatin1(needle))) return true;
  }
  return false;
}

#if defined(Q_OS_WIN)
QString shellQuoteWindows(const QString &value)
{
  if (value.isEmpty()) return QStringLiteral("\"\"");
  // cmd.exe /c quoting: wrap in quotes when blanks or shell metacharacters
  // appear; double embedded quotes for the CRT argument parser.
  if (!value.contains(QRegularExpression(QStringLiteral("[\\s\"&|<>^()%!]"))))
    return value;
  QString out = value;
  out.replace(QLatin1Char('"'), QStringLiteral("\\\""));
  return QLatin1Char('"') + out + QLatin1Char('"');
}
#endif

bool legacyVersionError(const QString &error)
{
  const QString lower = error.toLower();
  return lower.contains(QStringLiteral("protocol")) || lower.contains(QStringLiteral("version"))
      || lower.contains(QStringLiteral("unsupported"));
}

QString jsonValueToText(const QJsonValue &value)
{
  if (value.isString()) return value.toString();
  if (value.isDouble()) return QString::number(value.toDouble(), 'g', 16);
  if (value.isBool()) return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
  if (value.isNull() || value.isUndefined()) return QString();
  return QString::fromUtf8(QJsonDocument(value.isArray() ? QJsonDocument(value.toArray())
                                                          : QJsonDocument(value.toObject()))
                                .toJson(QJsonDocument::Compact));
}

QString progressTokenString(const QJsonValue &value)
{
  if (value.isString()) return value.toString();
  if (value.isDouble()) return QString::number(qint64(value.toDouble()));
  return QString();
}

} // namespace

McpToolCapabilities classifyMcpTool(const McpTool &tool)
{
  McpToolCapabilities caps;
  const QString toolName = tool.name.trimmed();
  const QString lowerName = toolName.toLower();
  const QString lowerDesc = tool.description.toLower();
  const QString lowerServer = tool.server.toLower();
  const QStringList nameWords = lowercaseWords(lowerName);
  const QStringList serverWords = lowercaseWords(lowerServer);
  const QStringList descWords = lowercaseWords(lowerDesc);

  // Read-only: only clearly prefixed introspection names qualify. Any
  // mutation verb anywhere in the name disqualifies it. Server hints are not
  // consulted; unknown tools stay state-changing by default.
  static const QStringList readPrefixes{
      QStringLiteral("list"), QStringLiteral("get"), QStringLiteral("read"),
      QStringLiteral("search"), QStringLiteral("find"), QStringLiteral("describe"),
      QStringLiteral("show"), QStringLiteral("status"), QStringLiteral("info"),
      QStringLiteral("fetch"), QStringLiteral("inspect"), QStringLiteral("view"),
      QStringLiteral("lookup"), QStringLiteral("screenshot"), QStringLiteral("snapshot"),
      QStringLiteral("tree"), QStringLiteral("logs"), QStringLiteral("log"),
      QStringLiteral("ping"), QStringLiteral("health"), QStringLiteral("version"),
      QStringLiteral("whoami"), QStringLiteral("browse"), QStringLiteral("help"),
      QStringLiteral("capabilities"), QStringLiteral("schema"), QStringLiteral("explain")};
  static const QStringList mutationWords{
      QStringLiteral("create"), QStringLiteral("write"), QStringLiteral("update"),
      QStringLiteral("delete"), QStringLiteral("remove"), QStringLiteral("set"),
      QStringLiteral("put"), QStringLiteral("post"), QStringLiteral("patch"),
      QStringLiteral("insert"), QStringLiteral("replace"), QStringLiteral("move"),
      QStringLiteral("rename"), QStringLiteral("edit"), QStringLiteral("add"),
      QStringLiteral("upload"), QStringLiteral("save"), QStringLiteral("execute"),
      QStringLiteral("exec"), QStringLiteral("run"), QStringLiteral("eval"),
      QStringLiteral("render"), QStringLiteral("generate"), QStringLiteral("launch"),
      QStringLiteral("start"), QStringLiteral("stop"), QStringLiteral("kill"),
      QStringLiteral("open"), QStringLiteral("close"), QStringLiteral("send"),
      QStringLiteral("install"), QStringLiteral("uninstall"), QStringLiteral("purchase"),
      QStringLiteral("buy"), QStringLiteral("pay"), QStringLiteral("submit"),
      QStringLiteral("commit"), QStringLiteral("push"), QStringLiteral("apply"),
      QStringLiteral("modify"), QStringLiteral("clear"), QStringLiteral("reset"),
      QStringLiteral("import"), QStringLiteral("export"), QStringLiteral("share"),
      QStringLiteral("publish"), QStringLiteral("deploy"), QStringLiteral("trigger"),
      QStringLiteral("invoke"), QStringLiteral("call"), QStringLiteral("sync"),
      QStringLiteral("purge"), QStringLiteral("drop"), QStringLiteral("truncate"),
      QStringLiteral("append"), QStringLiteral("copy"), QStringLiteral("merge"),
      QStringLiteral("assign"), QStringLiteral("enable"), QStringLiteral("disable"),
      QStringLiteral("approve"), QStringLiteral("reject"), QStringLiteral("cancel"),
      QStringLiteral("connect"), QStringLiteral("disconnect"), QStringLiteral("login"),
      QStringLiteral("logout")};
  const bool startsRead = !nameWords.isEmpty()
      && (readPrefixes.contains(nameWords.first())
          || (nameWords.size() > 1 && readPrefixes.contains(nameWords.last())));
  bool nameMutates = false;
  for (const QString &word : nameWords) {
    if (mutationWords.contains(word)) {
      nameMutates = true;
      break;
    }
  }
  caps.readOnly = startsRead && !nameMutates;
  caps.changesState = !caps.readOnly;

  // Spending money/credits: explicit payment verbs, or media generation verbs
  // paired with media nouns. A balance lookup (get_credits) is not spending.
  const QStringList allWords = nameWords + serverWords + descWords;
  const bool paymentVerb = hasAny(allWords, {"purchase", "buy", "pay", "checkout",
      "subscribe", "subscription", "order", "charge", "refund", "spend", "topup", "billing"});
  const bool mediaVerb = hasAny(allWords, {"generate", "generation", "render", "rendering",
      "upscale", "synthesize", "animate", "animation"});
  const bool mediaNoun = hasAny(allWords, {"image", "images", "video", "videos", "audio",
      "music", "speech", "voice", "texture", "textures", "mesh", "3d", "avatar", "photo",
      "media", "clip", "film", "movie"});
  const bool mediaAction = mediaVerb && (mediaNoun || hasAny(allWords, {"credits", "credit"}));
  caps.spendsMoneyOrCredits = paymentVerb || mediaAction
      || containsAnySubstring(lowerName, {"buy_", "pay_", "purchase_", "checkout", "billing"});

  // Running code inside another application / script evaluation.
  static const QStringList codeActionWords{
      QStringLiteral("run"), QStringLiteral("execute"), QStringLiteral("exec"),
      QStringLiteral("eval"), QStringLiteral("evaluate"), QStringLiteral("invoke"),
      QStringLiteral("apply"), QStringLiteral("start")};
  static const QStringList codeWords{
      QStringLiteral("python"), QStringLiteral("py"), QStringLiteral("lua"),
      QStringLiteral("script"), QStringLiteral("scripts"), QStringLiteral("code"),
      QStringLiteral("snippet"), QStringLiteral("shell"), QStringLiteral("terminal"),
      QStringLiteral("bash"), QStringLiteral("powershell"), QStringLiteral("console"),
      QStringLiteral("javascript"), QStringLiteral("csharp"), QStringLiteral("blueprint")};
  static const QStringList appWords{
      QStringLiteral("blender"), QStringLiteral("unity"), QStringLiteral("unreal"),
      QStringLiteral("unrealengine"), QStringLiteral("godot"), QStringLiteral("roblox"),
      QStringLiteral("maya"), QStringLiteral("houdini"), QStringLiteral("photoshop"),
      QStringLiteral("editor"), QStringLiteral("aftereffects"), QStringLiteral("premiere"),
      QStringLiteral("spreadsheet"), QStringLiteral("browser")};
  const bool codeName = hasAny(nameWords, {"exec", "execute", "eval", "evaluate"})
      || (hasAnyIn(nameWords, codeActionWords) && hasAnyIn(nameWords, codeWords))
      || containsAnySubstring(lowerName, {"run_python", "run_script", "execute_script",
                                          "execute_python", "eval_code", "exec_code",
                                          "run_lua", "execute_lua"});
  const bool appContext = hasAnyIn(nameWords + serverWords + descWords, appWords);
  const bool engineCode = appContext && hasAnyIn(nameWords, codeWords)
      && hasAnyIn(nameWords + descWords, codeActionWords);
  caps.runsCodeInAnotherApp = codeName || engineCode;

  return caps;
}

QVector<McpServerConfig> McpServerConfig::fromSettings(const QJsonObject &servers,
                                                        const QString &secretsFile)
{
  QVector<McpServerConfig> configs;
  for (auto it = servers.constBegin(); it != servers.constEnd(); ++it) {
    const QJsonObject entry = it.value().toObject();
    if (!it.value().isObject()) continue;
    if (entry.value(QStringLiteral("disabled")).toBool()) continue;
    if (entry.value(QStringLiteral("enabled")).isBool()
        && !entry.value(QStringLiteral("enabled")).toBool())
      continue;
    McpServerConfig config;
    config.name = it.key();
    config.command = entry.value(QStringLiteral("command")).toString().trimmed();
    for (const QJsonValue &value : entry.value(QStringLiteral("args")).toArray()) {
      if (value.isString()) config.args << value.toString();
    }
    config.env = entry.value(QStringLiteral("env")).toObject();
    config.url = entry.value(QStringLiteral("url")).toString().trimmed();
    config.headers = entry.value(QStringLiteral("headers")).toObject();
    config.transport = entry.value(QStringLiteral("transport")).toString().trimmed();
    if (config.transport.isEmpty())
      config.transport = entry.value(QStringLiteral("type")).toString().trimmed();
    config.cwd = entry.value(QStringLiteral("cwd")).toString().trimmed();

    const QJsonObject auth = entry.value(QStringLiteral("auth")).toObject();
    config.authType = entry.value(QStringLiteral("authType")).toString().trimmed().toLower();
    if (config.authType.isEmpty())
      config.authType = auth.value(QStringLiteral("type")).toString().trimmed().toLower();
    config.apiKeyHeader = entry.value(QStringLiteral("apiKeyHeader")).toString().trimmed();
    if (config.apiKeyHeader.isEmpty())
      config.apiKeyHeader = auth.value(QStringLiteral("header")).toString().trimmed();
    config.apiKeyPrefix = entry.contains(QStringLiteral("apiKeyPrefix"))
        ? entry.value(QStringLiteral("apiKeyPrefix")).toString()
        : auth.value(QStringLiteral("prefix")).toString();
    for (const QJsonValue &value : entry.value(QStringLiteral("secretHeaders")).toArray()) {
      if (value.isString()) config.secretHeaders << value.toString();
    }
    config.legacyApiKey = entry.value(QStringLiteral("apiKey")).toString();
    if (config.legacyApiKey.isEmpty())
      config.legacyApiKey = auth.value(QStringLiteral("key")).toString();
    config.oauthClientId = entry.value(QStringLiteral("oauthClientId")).toString();
    if (config.oauthClientId.isEmpty())
      config.oauthClientId = auth.value(QStringLiteral("clientId")).toString();
    config.oauthClientSecret = entry.value(QStringLiteral("oauthClientSecret")).toString();
    if (config.oauthClientSecret.isEmpty())
      config.oauthClientSecret = auth.value(QStringLiteral("clientSecret")).toString();
    const QJsonArray scopes = entry.value(QStringLiteral("oauthScopes")).isArray()
        ? entry.value(QStringLiteral("oauthScopes")).toArray()
        : auth.value(QStringLiteral("scopes")).toArray();
    for (const QJsonValue &value : scopes)
      if (value.isString() && !value.toString().isEmpty()) config.oauthScopes << value.toString();
    config.oauthVendor = auth.value(QStringLiteral("vendor")).toString();
    if (config.oauthVendor.isEmpty())
      config.oauthVendor = entry.value(QStringLiteral("oauthVendor")).toString();
    config.oauthRegistrationUrl = auth.value(QStringLiteral("registrationUrl")).toString();
    if (config.oauthRegistrationUrl.isEmpty())
      config.oauthRegistrationUrl = entry.value(QStringLiteral("oauthRegistrationUrl")).toString();
    if (config.oauthRegistrationUrl.isEmpty())
      config.oauthRegistrationUrl = entry.value(QStringLiteral("setupUrl")).toString();
    config.oauthClientApprovalRequired =
        entry.value(QStringLiteral("clientApprovalRequired")).toBool(false)
        || entry.value(QStringLiteral("needsSetup")).toBool(false)
        || auth.value(QStringLiteral("clientApprovalRequired")).toBool(false);
    config.apiKeyUrl = entry.value(QStringLiteral("apiKeyUrl")).toString();
    if (config.apiKeyUrl.isEmpty())
      config.apiKeyUrl = auth.value(QStringLiteral("apiKeyUrl")).toString();
    config.resolveSecrets(secretsFile);
    if (!config.command.isEmpty() || !config.url.isEmpty()) configs.append(config);
  }
  return configs;
}

void McpServerConfig::resolveSecrets(const QString &secretsFile)
{
  McpOAuthStore store(secretsFile);

  QStringList headerNames = secretHeaders;
  const QJsonObject storedHeaders = store.secretHeadersForServer(name);
  for (auto it = storedHeaders.constBegin(); it != storedHeaders.constEnd(); ++it) {
    if (!headerNames.contains(it.key())) headerNames << it.key();
  }
  for (const QString &headerName : headerNames) {
    const QString value = store.secretHeaderForServer(name, headerName);
    if (!value.isEmpty()) headers.insert(headerName, value);
  }

  QString apiKey = store.apiKeyForServer(name);
  if (apiKey.isEmpty()) apiKey = legacyApiKey;
  if (!apiKey.isEmpty()
      && (authType.isEmpty() || authType == QStringLiteral("api-key")
          || authType == QStringLiteral("bearer"))) {
    QString header = apiKeyHeader;
    if (header.isEmpty())
      header = QStringLiteral("Authorization");
    QString prefix = apiKeyPrefix;
    if (prefix.isEmpty() && header.compare(QStringLiteral("Authorization"), Qt::CaseInsensitive) == 0)
      prefix = QStringLiteral("Bearer ");
    QString value = apiKey;
    if (!prefix.isEmpty() && !value.startsWith(prefix, Qt::CaseInsensitive))
      value.prepend(prefix);
    headers.insert(header, value);
  }

  oauthTokens = {};
  if (authType != QStringLiteral("none") && !url.trimmed().isEmpty()) {
    McpOAuthTokens tokens = store.tokensForResource(url);
    if (tokens.valid()) {
      oauthTokens = tokens;
      const QString type =
          tokens.tokenType.isEmpty() ? QStringLiteral("Bearer") : tokens.tokenType;
      headers.insert(QStringLiteral("Authorization"), type + QLatin1Char(' ') + tokens.accessToken);
    }
  }
}

McpClient::McpClient(McpServerConfig config, QObject *parent)
    : QObject(parent), config_(std::move(config))
{
  transport_ = !config_.isHttp() ? Transport::Stdio
                                  : (config_.isSse() ? Transport::Sse : Transport::StreamableHttp);
  restartTimer_ = new QTimer(this);
  restartTimer_->setSingleShot(true);
  connect(restartTimer_, &QTimer::timeout, this, [this] {
    if (!stopping_ && transport_ == Transport::Stdio) startProcess();
  });

  if (transport_ != Transport::Stdio) return;
  process_.setProcessChannelMode(QProcess::SeparateChannels);
  connect(&process_, &QProcess::started, this, [this] {
    if (stopping_) return;
    setStatus(QStringLiteral("connecting"));
    probeDiscover();
  });
  connect(&process_, &QProcess::readyReadStandardOutput, this, [this] { parseStdout(); });
  connect(&process_, &QProcess::readyReadStandardError, this, [this] {
    const QString error = QString::fromUtf8(process_.readAllStandardError()).trimmed();
    if (!error.isEmpty()) logWarn(QStringLiteral("mcp[%1]: %2").arg(config_.name, error.left(400)));
  });
  connect(&process_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
    if (stopping_) return;
    if (ready_ || initialized_) {
      initialized_ = false;
      setReady(false);
    }
    failAllPending(QStringLiteral("MCP server exited (code %1)").arg(code));
    const QString reason = status == QProcess::CrashExit
        ? QStringLiteral("MCP server crashed")
        : QStringLiteral("MCP server exited with code %1").arg(code);
    emit failed(config_.name, reason);
    scheduleRestart();
  });
  connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
    if (stopping_) return;
    if (error == QProcess::FailedToStart || error == QProcess::Crashed) {
      initialized_ = false;
      setReady(false);
      failAllPending(process_.errorString());
      emit failed(config_.name, process_.errorString());
      scheduleRestart();
    }
  });
}

McpClient::~McpClient()
{
  stop();
}

bool McpClient::resolveCommand(QString *program, QStringList *args) const
{
  QString command = config_.command;
  QString resolved;
  if (command.contains(QLatin1Char('/')) || command.contains(QLatin1Char('\\'))) {
    resolved = command;
  } else {
    resolved = QStandardPaths::findExecutable(command);
  }
#if defined(Q_OS_WIN)
  if (resolved.isEmpty()) {
    const QStringList exts = QString::fromLocal8Bit(qgetenv("PATHEXT"))
                                 .split(QLatin1Char(';'), Qt::SkipEmptyParts);
    const QStringList candidates = exts.isEmpty()
        ? QStringList{QStringLiteral(".exe"), QStringLiteral(".cmd"), QStringLiteral(".bat"),
                      QStringLiteral(".com")}
        : exts;
    const QString path = QString::fromLocal8Bit(qgetenv("PATH"));
    for (const QString &dir : path.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
      for (const QString &ext : candidates) {
        const QString candidate = QDir(dir).filePath(command + ext);
        if (QFileInfo::exists(candidate)) {
          resolved = candidate;
          break;
        }
      }
      if (!resolved.isEmpty()) break;
    }
  }
#endif
  if (resolved.isEmpty()) return false;
  const QFileInfo info(resolved);
  *args = config_.args;
#if defined(Q_OS_WIN)
  const QString suffix = info.suffix().toLower();
  if (suffix == QStringLiteral("cmd") || suffix == QStringLiteral("bat")) {
    const QString commandLine =
        shellQuoteWindows(info.absoluteFilePath()) + QLatin1Char(' ')
        + [this] {
            QStringList quoted;
            for (const QString &arg : config_.args) quoted << shellQuoteWindows(arg);
            return quoted.join(QLatin1Char(' '));
          }();
    *program = QStringLiteral("cmd.exe");
    *args = QStringList{QStringLiteral("/d"), QStringLiteral("/s"), QStringLiteral("/c"),
                        commandLine};
    return true;
  }
#endif
  *program = info.isAbsolute() ? info.absoluteFilePath() : resolved;
  return true;
}

void McpClient::startProcess()
{
  if (transport_ != Transport::Stdio || stopping_) return;
  if (process_.state() != QProcess::NotRunning) return;
  QString program;
  QStringList args;
  if (!resolveCommand(&program, &args)) {
    const QString message = QStringLiteral("Could not find executable %1").arg(config_.command);
    emit failed(config_.name, message);
    scheduleRestart();
    return;
  }
  QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
  for (auto it = config_.env.constBegin(); it != config_.env.constEnd(); ++it) {
    if (it.value().isString()) environment.insert(it.key(), it.value().toString());
  }
  process_.setProcessEnvironment(environment);
  if (!config_.cwd.isEmpty() && QFileInfo(config_.cwd).isDir())
    process_.setWorkingDirectory(config_.cwd);
  process_.setProgram(program);
  process_.setArguments(args);
#ifdef Q_OS_UNIX
  process_.setChildProcessModifier([] { ::setsid(); });
#endif
  startedOnce_ = true;
  setStatus(QStringLiteral("starting"));
  process_.start();
}

void McpClient::start()
{
  stopping_ = false;
  restartAttempt_ = 0;
  authNotified_ = false;
  authChallenge_.clear();
  if (restartTimer_) restartTimer_->stop();
  if (transport_ == Transport::Stdio) {
    if (process_.state() != QProcess::NotRunning) return;
    modern_ = true;
    protocolVersion_ = kModernProtocolVersion;
    initialized_ = false;
    ready_ = false;
    lifecycle_ = Lifecycle::Starting;
    startProcess();
    return;
  }
  if (httpStarted_) return;
  httpStarted_ = true;
  if (!network_) network_ = new QNetworkAccessManager(this);
  ready_ = false;
  initialized_ = false;
  httpSessionId_.clear();
  postUrl_.clear();
  legacyHttpGetOpened_ = false;
  subscriptionsOpened_ = false;
  legacyInitializeStarted_ = false;
  if (transport_ == Transport::Sse) {
    lifecycle_ = Lifecycle::Starting;
    setStatus(QStringLiteral("connecting"));
    startSseStream();
  } else {
    startHttpModernProbe();
  }
}

void McpClient::stop()
{
  if (stopping_ && lifecycle_ == Lifecycle::Stopped) return;
  stopping_ = true;
  if (restartTimer_) restartTimer_->stop();
  const bool wasReady = ready_;
  ready_ = false;
  initialized_ = false;
  lifecycle_ = Lifecycle::Stopped;
  httpStarted_ = false;
  legacyHttpGetOpened_ = false;
  subscriptionsOpened_ = false;
  legacyInitializeStarted_ = false;
  const auto replies = httpReplies_;
  httpReplies_.clear();
  sseStreamReply_ = nullptr;
  modernSubscriptionReply_ = nullptr;
  for (QNetworkReply *reply : replies.keys()) {
    if (!reply) continue;
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
  }
  serverRequests_.clear();
  failAllPending(QStringLiteral("MCP server stopped"));
  if (transport_ == Transport::Stdio) stopProcessTree();
  httpSessionId_.clear();
  postUrl_.clear();
  if (wasReady) emit readyChanged(config_.name, false);
  setStatus(QStringLiteral("stopped"));
}

void McpClient::stopProcessTree()
{
  if (transport_ != Transport::Stdio) return;
  if (process_.state() == QProcess::NotRunning) return;
  const qint64 pid = process_.processId();
#ifdef Q_OS_UNIX
  if (pid > 1) {
    ::kill(-static_cast<pid_t>(pid), SIGTERM);
    if (process_.waitForFinished(1200)) return;
    ::kill(-static_cast<pid_t>(pid), SIGKILL);
    process_.waitForFinished(300);
    return;
  }
#endif
#if defined(Q_OS_WIN)
  if (pid > 1) {
    QProcess::execute(QStringLiteral("taskkill"),
                      {QStringLiteral("/PID"), QString::number(pid), QStringLiteral("/T"),
                       QStringLiteral("/F")});
    process_.waitForFinished(500);
    if (process_.state() == QProcess::NotRunning) return;
  }
#endif
  process_.terminate();
  if (!process_.waitForFinished(1000)) {
    process_.kill();
    process_.waitForFinished(300);
  }
}

void McpClient::scheduleRestart()
{
  if (stopping_ || transport_ != Transport::Stdio) return;
  if (restartTimer_->isActive()) return;
  const int shift = qMin(restartAttempt_, 5);
  const int delay = qMin(15000, 500 * (1 << shift));
  ++restartAttempt_;
  setStatus(QStringLiteral("restarting"),
            QStringLiteral("Retrying in %1 ms").arg(delay));
  restartTimer_->start(delay);
}

void McpClient::setStatus(const QString &status, const QString &detail)
{
  if (status_ == status && detail.isEmpty()) return;
  if (status != status_ || !detail.isEmpty()) {
    status_ = status;
    emit statusChanged(config_.name, status, detail);
  }
}

void McpClient::setReady(bool ready)
{
  if (ready_ == ready) return;
  ready_ = ready;
  emit readyChanged(config_.name, ready);
}

void McpClient::startHttpModernProbe()
{
  modern_ = true;
  protocolVersion_ = kModernProtocolVersion;
  lifecycle_ = Lifecycle::Probing;
  setStatus(QStringLiteral("connecting"));
  probeDiscover();
}

void McpClient::startSseStream()
{
  if (!network_) network_ = new QNetworkAccessManager(this);
  QNetworkRequest request{QUrl(config_.url)};
  request.setRawHeader("Accept", "text/event-stream");
  request.setRawHeader("Cache-Control", "no-cache");
  for (auto it = config_.headers.constBegin(); it != config_.headers.constEnd(); ++it) {
    if (it.value().isString())
      request.setRawHeader(it.key().toUtf8(), it.value().toString().toUtf8());
  }
  QNetworkReply *reply = network_->get(request);
  HttpContext ctx;
  ctx.sseStream = true;
  ctx.legacySseStream = true;
  httpReplies_.insert(reply, ctx);
  sseStreamReply_ = reply;
  connect(reply, &QNetworkReply::readyRead, this, [this, reply] { handleHttpReadyRead(reply); });
  connect(reply, &QNetworkReply::finished, this, [this, reply] { handleHttpFinished(reply); });
}

void McpClient::probeDiscover()
{
  if (stopping_) return;
  lifecycle_ = Lifecycle::Probing;
  probingFallback_ = true;
  sendRequest(QStringLiteral("server/discover"), QJsonObject{},
              [this](bool ok, const QJsonObject &result, const QString &error) {
                if (stopping_) return;
                if (!probingFallback_) return;
                probingFallback_ = false;
                if (!ok) {
                  fallbackToLegacy();
                  return;
                }
                modern_ = true;
                const QString version = result.value(QStringLiteral("protocolVersion")).toString();
                protocolVersion_ = version.isEmpty() ? kModernProtocolVersion : version;
                serverCapabilities_ = result.value(QStringLiteral("capabilities")).toObject();
                onTransportReady(result);
              },
              1500, false, false);
}

void McpClient::fallbackToLegacy()
{
  if (stopping_) return;
  probingFallback_ = false;
  modern_ = false;
  protocolVersion_ = kLegacyProtocolVersion;
  serverCapabilities_ = QJsonObject();
  httpSessionId_.clear();
  lifecycle_ = Lifecycle::Initializing;
  if (transport_ == Transport::Sse && postUrl_.isEmpty()) return; // wait for endpoint event
  sendLegacyInitialize();
}

void McpClient::sendLegacyInitialize()
{
  if (stopping_ || legacyInitializeStarted_) return;
  legacyInitializeStarted_ = true;
  lifecycle_ = Lifecycle::Initializing;
  const QStringList versions{kLegacyProtocolVersion, QStringLiteral("2025-06-18"),
                             QStringLiteral("2025-03-26"), QStringLiteral("2024-11-05")};
  auto index = std::make_shared<int>(0);
  auto attempt = std::make_shared<std::function<void()>>();
  *attempt = [this, versions, index, attempt]() {
    if (stopping_ || *index >= versions.size()) {
      legacyInitializeStarted_ = false;
      return;
    }
    const QString offered = versions.at((*index)++);
    protocolVersion_ = offered;
    const QJsonObject params{
        {QStringLiteral("protocolVersion"), offered},
        {QStringLiteral("capabilities"), clientCapabilities()},
        {QStringLiteral("clientInfo"),
         QJsonObject{{QStringLiteral("name"), QStringLiteral("LazyCode")},
                     {QStringLiteral("version"), QStringLiteral(LAZYCODER_VERSION)}}}};
    sendRequest(QStringLiteral("initialize"), params,
                [this, offered, index, attempt](bool ok, const QJsonObject &result,
                                                const QString &error) {
                  if (stopping_ || !legacyInitializeStarted_) return;
                  if (!ok) {
                    if (legacyVersionError(error) && *index < 4) {
                      (*attempt)();
                      return;
                    }
                    legacyInitializeStarted_ = false;
                    emit failed(config_.name,
                                error.isEmpty() ? QStringLiteral("MCP initialization failed")
                                                : error);
                    return;
                  }
                  const QString negotiated =
                      result.value(QStringLiteral("protocolVersion")).toString();
                  protocolVersion_ = negotiated.isEmpty() ? offered : negotiated;
                  serverCapabilities_ = result.value(QStringLiteral("capabilities")).toObject();
                  legacyInitializeStarted_ = false;
                  transmit(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                                       {QStringLiteral("method"),
                                        QStringLiteral("notifications/initialized")}});
                  onTransportReady(result);
                },
                30000, false, false);
  };
  (*attempt)();
}

void McpClient::onTransportReady(const QJsonObject &initResult)
{
  Q_UNUSED(initResult);
  if (stopping_) return;
  lifecycle_ = Lifecycle::Ready;
  initialized_ = true;
  restartAttempt_ = 0;
  setReady(true);
  setStatus(QStringLiteral("ready"));
  requestTools();
  const bool hasResources = serverCapabilities_.contains(QStringLiteral("resources"));
  const bool hasPrompts = serverCapabilities_.contains(QStringLiteral("prompts"));
  if (hasResources) {
    requestResources();
    requestResourceTemplates();
  }
  if (hasPrompts) requestPrompts();
  if (modern_) {
    openModernSubscriptions();
  } else if (transport_ == Transport::StreamableHttp && !legacyHttpGetOpened_) {
    openLegacyHttpGet();
  }
}

QJsonObject McpClient::clientCapabilities() const
{
  return QJsonObject{
      {QStringLiteral("roots"), QJsonObject{{QStringLiteral("listChanged"), false}}},
      {QStringLiteral("sampling"), QJsonObject{}},
      {QStringLiteral("elicitation"),
       QJsonObject{{QStringLiteral("form"), QJsonObject{}},
                   {QStringLiteral("url"), QJsonObject{}}}}};
}

QJsonObject McpClient::decorateParams(const QString &method, const QJsonObject &params,
                                      bool addProgress, const QString &progressToken) const
{
  Q_UNUSED(method);
  QJsonObject out = params;
  if (!modern_ && !addProgress) return out;
  QJsonObject meta = out.value(QStringLiteral("_meta")).toObject();
  if (modern_) {
    meta[QStringLiteral("io.modelcontextprotocol/protocolVersion")] = protocolVersion_;
    meta[QStringLiteral("io.modelcontextprotocol/clientCapabilities")] = clientCapabilities();
    meta[QStringLiteral("io.modelcontextprotocol/clientInfo")] =
        QJsonObject{{QStringLiteral("name"), QStringLiteral("LazyCode")},
                    {QStringLiteral("version"), QStringLiteral(LAZYCODER_VERSION)}};
  }
  if (addProgress && !progressToken.isEmpty())
    meta[QStringLiteral("progressToken")] = progressToken;
  if (!meta.isEmpty()) out[QStringLiteral("_meta")] = meta;
  return out;
}

QString McpClient::principalName(const QString &method, const QJsonObject &params) const
{
  if (method == QStringLiteral("tools/call") || method == QStringLiteral("prompts/get")
      || method == QStringLiteral("resources/read")) {
    if (method == QStringLiteral("resources/read"))
      return params.value(QStringLiteral("uri")).toString();
    return params.value(QStringLiteral("name")).toString();
  }
  return QString();
}

QString McpClient::currentHttpUrl() const
{
  if (transport_ == Transport::Sse) return postUrl_.isEmpty() ? config_.url : postUrl_;
  return config_.url;
}

int McpClient::sendRequest(const QString &method, const QJsonObject &params, RpcCallback callback,
                           int timeoutMs, bool addProgress, bool retryable, bool longLived)
{
  Q_UNUSED(retryable);
  if (transport_ == Transport::Stdio && process_.state() != QProcess::Running) {
    if (callback) callback(false, QJsonObject{}, QStringLiteral("MCP server is not running"));
    return -1;
  }
  if (transport_ == Transport::Sse && postUrl_.isEmpty()) {
    if (callback) callback(false, QJsonObject{}, QStringLiteral("MCP SSE endpoint is not ready"));
    return -1;
  }
  if (transport_ != Transport::Stdio) {
    if (!network_) network_ = new QNetworkAccessManager(this);
    if (!QUrl(currentHttpUrl()).isValid()) {
      if (callback) callback(false, QJsonObject{}, QStringLiteral("Invalid MCP server URL"));
      return -1;
    }
  }
  const int id = nextId_++;
  PendingRequest pending;
  pending.callback = std::move(callback);
  pending.method = method;
  pending.originalParams = params;
  pending.addProgress = addProgress;
  pending.longLived = longLived;
  sendPrepared(id, std::move(pending), params, timeoutMs);
  return id;
}

void McpClient::sendPrepared(int id, PendingRequest pending, const QJsonObject &params,
                             int timeoutMs)
{
  const QString progressToken =
      pending.addProgress ? QStringLiteral("lazy-progress-%1").arg(id) : QString();
  if (timeoutMs > 0) {
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setInterval(qMax(1000, timeoutMs));
    connect(timer, &QTimer::timeout, this, [this, id] { onRequestTimeout(id); });
    pending.timer = timer;
    timer->start();
  }
  pending_.insert(id, std::move(pending));
  const QJsonObject decorated = decorateParams(
      pending_.value(id).method, params, pending_.value(id).addProgress, progressToken);
  transmit(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                       {QStringLiteral("id"), id},
                       {QStringLiteral("method"), pending_.value(id).method},
                       {QStringLiteral("params"), decorated}});
}

void McpClient::settleTimer(PendingRequest &pending)
{
  if (pending.timer) {
    pending.timer->disconnect(this);
    pending.timer->stop();
    pending.timer->deleteLater();
    pending.timer = nullptr;
  }
}

void McpClient::finishPending(int id, bool ok, const QJsonObject &result, const QString &error)
{
  auto it = pending_.find(id);
  if (it == pending_.end()) return;
  PendingRequest pending = it.value();
  pending_.erase(it);
  settleTimer(pending);
  if (pending.callback) pending.callback(ok, result, error);
}

void McpClient::onRequestTimeout(int id)
{
  auto it = pending_.find(id);
  if (it == pending_.end()) return;
  PendingRequest pending = it.value();
  pending_.erase(it);
  settleTimer(pending);
  if (pending.method == QStringLiteral("server/discover") && probingFallback_) {
    probingFallback_ = false;
    fallbackToLegacy();
    return;
  }
  if (pending.callback) pending.callback(false, QJsonObject{}, QStringLiteral("MCP request timed out"));
}

void McpClient::failAllPending(const QString &reason)
{
  const auto pending = pending_;
  pending_.clear();
  for (auto it = pending.constBegin(); it != pending.constEnd(); ++it) {
    PendingRequest p = it.value();
    settleTimer(p);
    if (p.callback) p.callback(false, QJsonObject{}, reason);
  }
  buffer_.clear();
}

void McpClient::parseStdout()
{
  buffer_.append(process_.readAllStandardOutput());
  if (buffer_.size() > 32 * 1024 * 1024) {
    logWarn(QStringLiteral("mcp[%1]: oversized line dropped").arg(config_.name));
    buffer_.clear();
    return;
  }
  int offset = 0;
  int newline = buffer_.indexOf('\n', offset);
  while (newline >= 0) {
    const QByteArray line = buffer_.mid(offset, newline - offset).trimmed();
    offset = newline + 1;
    if (!line.isEmpty()) handleLine(line);
    newline = buffer_.indexOf('\n', offset);
  }
  if (offset > 0) buffer_.remove(0, offset);
}

void McpClient::handleLine(const QByteArray &line)
{
  const QJsonDocument document = QJsonDocument::fromJson(line);
  if (document.isObject()) handleMessage(document.object());
}

void McpClient::transmit(const QJsonObject &message)
{
  if (stopping_) return;
  if (transport_ == Transport::Stdio) {
    if (process_.state() != QProcess::Running) return;
    process_.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
    return;
  }
  const bool hasMethod = message.contains(QStringLiteral("method"));
  const bool expectsResponse = hasMethod && message.contains(QStringLiteral("id"));
  const int requestId =
      expectsResponse ? message.value(QStringLiteral("id")).toInt(-1) : -1;
  transmitHttp(message, expectsResponse, requestId, false);
}

void McpClient::transmitHttp(const QJsonObject &message, bool expectsResponse, int requestId,
                             bool legacySseStream)
{
  if (!network_ || stopping_) return;
  const QString urlText = currentHttpUrl();
  if (urlText.isEmpty()) return;
  QNetworkRequest request{QUrl(urlText)};
  for (auto it = config_.headers.constBegin(); it != config_.headers.constEnd(); ++it) {
    if (it.value().isString())
      request.setRawHeader(it.key().toUtf8(), it.value().toString().toUtf8());
  }
  request.setHeader(QNetworkRequest::ContentTypeHeader,
                    QStringLiteral("application/json"));
  request.setRawHeader("Accept", "application/json, text/event-stream");
  request.setRawHeader("MCP-Protocol-Version", protocolVersion_.toUtf8());
  if (!modern_ && !httpSessionId_.isEmpty())
    request.setRawHeader("Mcp-Session-Id", httpSessionId_.toUtf8());
  const bool hasMethod = message.contains(QStringLiteral("method"));
  if (hasMethod && modern_) {
    const QString method = message.value(QStringLiteral("method")).toString();
    request.setRawHeader("Mcp-Method", method.toUtf8());
    const QString principal =
        principalName(method, message.value(QStringLiteral("params")).toObject());
    if (!principal.isEmpty()) request.setRawHeader("Mcp-Name", principal.toUtf8());
  }
  QNetworkReply *reply =
      network_->post(request, QJsonDocument(message).toJson(QJsonDocument::Compact));
  HttpContext ctx;
  ctx.requestId = requestId;
  ctx.expectsResponse = expectsResponse;
  ctx.legacySseStream = legacySseStream;
  const QByteArray contentType =
      reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower().toLatin1();
  ctx.sseStream = contentType.contains("text/event-stream");
  httpReplies_.insert(reply, ctx);
  connect(reply, &QNetworkReply::readyRead, this, [this, reply] { handleHttpReadyRead(reply); });
  connect(reply, &QNetworkReply::finished, this, [this, reply] { handleHttpFinished(reply); });
}

void McpClient::openLegacyHttpGet()
{
  if (!network_ || stopping_ || legacyHttpGetOpened_) return;
  legacyHttpGetOpened_ = true;
  QNetworkRequest request{QUrl(config_.url)};
  request.setRawHeader("Accept", "text/event-stream");
  request.setRawHeader("MCP-Protocol-Version", protocolVersion_.toUtf8());
  if (!httpSessionId_.isEmpty())
    request.setRawHeader("Mcp-Session-Id", httpSessionId_.toUtf8());
  for (auto it = config_.headers.constBegin(); it != config_.headers.constEnd(); ++it) {
    if (it.value().isString())
      request.setRawHeader(it.key().toUtf8(), it.value().toString().toUtf8());
  }
  QNetworkReply *reply = network_->get(request);
  HttpContext ctx;
  ctx.sseStream = true;
  httpReplies_.insert(reply, ctx);
  connect(reply, &QNetworkReply::readyRead, this, [this, reply] { handleHttpReadyRead(reply); });
  connect(reply, &QNetworkReply::finished, this, [this, reply] { handleHttpFinished(reply); });
}

void McpClient::openModernSubscriptions()
{
  if (!modern_ || subscriptionsOpened_ || stopping_) return;
  subscriptionsOpened_ = true;
  QJsonObject filter;
  filter[QStringLiteral("toolsListChanged")] = true;
  if (serverCapabilities_.contains(QStringLiteral("prompts")))
    filter[QStringLiteral("promptsListChanged")] = true;
  if (serverCapabilities_.contains(QStringLiteral("resources")))
    filter[QStringLiteral("resourcesListChanged")] = true;
  if (!subscribedResources_.isEmpty()) {
    QJsonArray uris;
    for (const QString &uri : subscribedResources_) uris.append(uri);
    filter[QStringLiteral("resourceSubscriptions")] = uris;
  }
  const int id = sendRequest(
      QStringLiteral("subscriptions/listen"),
      QJsonObject{{QStringLiteral("notifications"), filter}},
      [this](bool ok, const QJsonObject &, const QString &error) {
        if (!ok && !stopping_ && !error.contains(QStringLiteral("stopped")))
          logWarn(QStringLiteral("mcp[%1]: subscriptions/listen ended: %2")
                      .arg(config_.name, error));
      },
      0, false, false, true);
  subscriptionRequestId_ = id;
  if (transport_ == Transport::StreamableHttp) {
    // Track the long-lived POST stream so stop() can abort it.
    if (auto it = pending_.find(id); it != pending_.end()) {
      // The reply is tracked through httpReplies_; grabbing the last inserted
      // non-stream reply is avoided by marking it via the context below.
      Q_UNUSED(it);
    }
  }
}

void McpClient::processSseEvent(HttpContext &ctx)
{
  const QByteArray event = ctx.sseEvent.trimmed();
  const QByteArray data = ctx.sseData;
  ctx.sseEvent.clear();
  ctx.sseData.clear();
  if (event.isEmpty() && data.trimmed().isEmpty()) return;
  if (event == "endpoint") {
    const QString endpoint = QString::fromUtf8(data).trimmed();
    if (!endpoint.isEmpty()) {
      postUrl_ = QUrl(config_.url).resolved(QUrl(endpoint)).toString();
      if (!ready_ && !legacyInitializeStarted_) fallbackToLegacy();
    }
    return;
  }
  if (event == "error") {
    logWarn(QStringLiteral("mcp[%1]: SSE error: %2")
                .arg(config_.name, QString::fromUtf8(data).left(300)));
    return;
  }
  if (event.isEmpty() || event == "message") {
    if (!data.trimmed().isEmpty())
      handleJsonPayload(data, "application/json");
  }
}

void McpClient::handleHttpReadyRead(QNetworkReply *reply)
{
  auto it = httpReplies_.find(reply);
  if (it == httpReplies_.end()) {
    reply->readAll();
    return;
  }
  HttpContext &ctx = it.value();
  if (!ctx.sseStream) {
    const QByteArray contentType =
        reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower().toLatin1();
    if (contentType.contains("text/event-stream")) {
      ctx.sseStream = true;
    } else {
      // JSON replies stay buffered by QNetworkReply and are read in full on
      // finished. Draining here would discard the response body.
      return;
    }
  }
  ctx.sseBuffer.append(reply->readAll());
  if (ctx.sseBuffer.size() > 32 * 1024 * 1024) {
    logWarn(QStringLiteral("mcp[%1]: oversized SSE buffer dropped").arg(config_.name));
    ctx.sseBuffer.clear();
    return;
  }
  int newline = ctx.sseBuffer.indexOf('\n');
  while (newline >= 0) {
    QByteArray line = ctx.sseBuffer.left(newline);
    ctx.sseBuffer.remove(0, newline + 1);
    if (line.endsWith('\r')) line.chop(1);
    if (line.isEmpty()) {
      processSseEvent(ctx);
      // processSseEvent can open/replace replies; re-find context only if the
      // same reply still exists (long-lived streams stay mapped).
      if (!httpReplies_.contains(reply)) return;
      it = httpReplies_.find(reply);
      if (it == httpReplies_.end()) return;
      ctx = it.value();
    } else if (line.startsWith("event:")) {
      ctx.sseEvent = line.mid(6).trimmed();
    } else if (line.startsWith("data:")) {
      QByteArray value = line.mid(5);
      if (value.startsWith(' ')) value.remove(0, 1);
      if (!ctx.sseData.isEmpty()) ctx.sseData += '\n';
      ctx.sseData += value;
    }
    newline = ctx.sseBuffer.indexOf('\n');
  }
}

void McpClient::handleUnauthorized(const QByteArray &challenge)
{
  authChallenge_ = QString::fromUtf8(challenge).trimmed();
  probingFallback_ = false;
  legacyInitializeStarted_ = false;
  lifecycle_ = Lifecycle::Stopped;
  setReady(false);
  setStatus(QStringLiteral("needs-auth"),
            authChallenge_.isEmpty() ? QStringLiteral("Sign in required")
                                     : QStringLiteral("Sign in required: %1").arg(authChallenge_));
  failAllPending(QStringLiteral("MCP server requires authentication"));
  if (!authNotified_) {
    authNotified_ = true;
    emit authRequired(config_.name, authChallenge_);
  }
}

void McpClient::handleHttpFinished(QNetworkReply *reply)
{
  auto mapIt = httpReplies_.find(reply);
  if (mapIt == httpReplies_.end()) {
    reply->deleteLater();
    return;
  }
  HttpContext ctx = mapIt.value();
  httpReplies_.erase(mapIt);
  if (sseStreamReply_ == reply) sseStreamReply_ = nullptr;
  if (modernSubscriptionReply_ == reply) modernSubscriptionReply_ = nullptr;
  const QByteArray body = reply->readAll();
  const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  const QString networkError =
      reply->error() == QNetworkReply::NoError ? QString() : reply->errorString();
  const QByteArray contentType =
      reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower().toLatin1();
  const QByteArray session = reply->rawHeader("Mcp-Session-Id");
  if (!session.isEmpty() && !modern_) httpSessionId_ = QString::fromUtf8(session);
  const QByteArray challenge = reply->rawHeader("WWW-Authenticate");
  reply->deleteLater();
  if (stopping_) return;

  if (status == 401) {
    handleUnauthorized(challenge);
    return;
  }

  if (ctx.sseStream || contentType.contains("text/event-stream")
      || body.trimmed().startsWith("data:")) {
    if (!body.isEmpty()) {
      ctx.sseBuffer.append(body);
      int newline = ctx.sseBuffer.indexOf('\n');
      while (newline >= 0) {
        QByteArray line = ctx.sseBuffer.left(newline);
        ctx.sseBuffer.remove(0, newline + 1);
        if (line.endsWith('\r')) line.chop(1);
        if (line.isEmpty()) processSseEvent(ctx);
        else if (line.startsWith("event:")) ctx.sseEvent = line.mid(6).trimmed();
        else if (line.startsWith("data:")) {
          QByteArray value = line.mid(5);
          if (value.startsWith(' ')) value.remove(0, 1);
          if (!ctx.sseData.isEmpty()) ctx.sseData += '\n';
          ctx.sseData += value;
        }
        newline = ctx.sseBuffer.indexOf('\n');
      }
    }
    if (ctx.legacySseStream && status >= 400) {
      emit failed(config_.name,
                  QStringLiteral("MCP SSE stream failed (status %1)").arg(status));
      if (!stopping_) {
        QTimer::singleShot(qMin(15000, 500 * (1 << qMin(restartAttempt_++, 5))), this, [this] {
          if (!stopping_ && transport_ == Transport::Sse && !httpStarted_) return;
          if (!ready_ && !stopping_ && postUrl_.isEmpty()) {
            if (network_) startSseStream();
          }
        });
      }
    } else if (ctx.legacySseStream && networkError.isEmpty() && !stopping_
               && transport_ == Transport::Sse && !ready_) {
      // SSE stream closed unexpectedly before the session became ready.
      QTimer::singleShot(qMin(15000, 500 * (1 << qMin(restartAttempt_++, 5))), this, [this] {
        if (!stopping_ && transport_ == Transport::Sse && !ready_) {
          postUrl_.clear();
          legacyInitializeStarted_ = false;
          startSseStream();
        }
      });
    }
    if (ctx.expectsResponse && ctx.requestId >= 0 && pending_.contains(ctx.requestId)) {
      const QString method = pending_.value(ctx.requestId).method;
      if (method != QStringLiteral("subscriptions/listen")) {
        if (status >= 400)
          finishPending(ctx.requestId, false, QJsonObject{},
                        QStringLiteral("MCP HTTP request failed (status %1)").arg(status));
        else if (!networkError.isEmpty())
          finishPending(ctx.requestId, false, QJsonObject{},
                        QStringLiteral("MCP HTTP request failed: ") + networkError);
        else
          finishPending(ctx.requestId, false, QJsonObject{},
                        QStringLiteral("MCP HTTP stream closed without a response"));
      }
    }
    if (ctx.requestId >= 0 && ctx.requestId == subscriptionRequestId_)
      subscriptionsOpened_ = false;
    return;
  }

  if (status >= 400) {
    QJsonParseError parseError;
    const QJsonDocument errorDoc = QJsonDocument::fromJson(body, &parseError);
    if (errorDoc.isObject() && errorDoc.object().contains(QStringLiteral("error"))) {
      QJsonObject errorMessage = errorDoc.object();
      if (!errorMessage.contains(QStringLiteral("id")) && ctx.requestId >= 0)
        errorMessage[QStringLiteral("id")] = ctx.requestId;
      handleMessage(errorMessage);
      if (ctx.requestId >= 0 && pending_.contains(ctx.requestId)) {
        const QString method = pending_.value(ctx.requestId).method;
        if (method == QStringLiteral("server/discover") && probingFallback_) {
          pending_.remove(ctx.requestId);
          fallbackToLegacy();
        } else {
          finishPending(ctx.requestId, false, QJsonObject{},
                        QStringLiteral("MCP HTTP request failed (status %1)").arg(status));
        }
      }
    } else if (ctx.requestId >= 0) {
      const QString detail = QString::fromUtf8(body).trimmed().left(300);
      const QString message = detail.isEmpty()
          ? QStringLiteral("MCP HTTP request failed (status %1)").arg(status)
          : QStringLiteral("MCP HTTP request failed (status %1): %2").arg(status).arg(detail);
      handleMessage(rpcErrorForId(ctx.requestId, message));
    } else if (ctx.legacySseStream) {
      emit failed(config_.name,
                  QStringLiteral("MCP SSE stream failed (status %1)").arg(status));
    }
    return;
  }
  if (!networkError.isEmpty()) {
    if (ctx.requestId >= 0) {
      const QString message = QStringLiteral("MCP HTTP request failed: ") + networkError;
      if (pending_.contains(ctx.requestId)) {
        const QString method = pending_.value(ctx.requestId).method;
        if (method == QStringLiteral("server/discover") && probingFallback_) {
          pending_.remove(ctx.requestId);
          fallbackToLegacy();
        } else {
          finishPending(ctx.requestId, false, QJsonObject{}, message);
        }
      }
    }
    return;
  }
  if (!body.trimmed().isEmpty()) handleJsonPayload(body, contentType);
  if (ctx.requestId >= 0 && pending_.contains(ctx.requestId)) {
    const QString method = pending_.value(ctx.requestId).method;
    if (method == QStringLiteral("subscriptions/listen")) return;
    if (method == QStringLiteral("server/discover") && probingFallback_) {
      pending_.remove(ctx.requestId);
      fallbackToLegacy();
      return;
    }
    if (transport_ == Transport::Sse && (status == 202 || body.trimmed().isEmpty())) return;
    finishPending(ctx.requestId, false, QJsonObject{},
                  body.trimmed().isEmpty()
                      ? QStringLiteral("MCP HTTP server returned an empty response")
                      : QStringLiteral("MCP HTTP response did not contain a JSON-RPC result"));
  }
}

void McpClient::handleJsonPayload(const QByteArray &payload, const QByteArray &contentType)
{
  const QByteArray trimmed = payload.trimmed();
  if (trimmed.isEmpty()) return;
  if (contentType.contains("text/event-stream") || trimmed.startsWith("data:")
      || trimmed.contains("\ndata:")) {
    QString data;
    const auto flush = [this, &data] {
      if (data.trimmed().isEmpty()) {
        data.clear();
        return;
      }
      const QJsonDocument doc = QJsonDocument::fromJson(data.trimmed().toUtf8());
      data.clear();
      if (doc.isObject()) handleMessage(doc.object());
      else if (doc.isArray()) handleJsonValue(doc.array());
    };
    const QList<QByteArray> lines = trimmed.split('\n');
    for (QByteArray line : lines) {
      if (line.endsWith('\r')) line.chop(1);
      if (line.isEmpty()) flush();
      else if (line.startsWith("data:")) {
        if (!data.isEmpty()) data += QLatin1Char('\n');
        data += QString::fromUtf8(line.mid(5)).trimmed();
      }
    }
    flush();
    return;
  }
  const QJsonDocument doc = QJsonDocument::fromJson(trimmed);
  if (doc.isObject()) handleMessage(doc.object());
  else if (doc.isArray()) handleJsonValue(doc.array());
}

void McpClient::handleJsonValue(const QJsonValue &value)
{
  if (value.isObject()) handleMessage(value.toObject());
  else if (value.isArray()) {
    for (const QJsonValue &entry : value.toArray()) handleJsonValue(entry);
  }
}

void McpClient::handleMessage(const QJsonObject &message)
{
  // Server-initiated request (legacy protocol): method + id, no result/error.
  if (message.contains(QStringLiteral("method")) && message.contains(QStringLiteral("id"))
      && !message.contains(QStringLiteral("result")) && !message.contains(QStringLiteral("error"))) {
    const QString method = message.value(QStringLiteral("method")).toString();
    const QJsonValue id = message.value(QStringLiteral("id"));
    if (method == QStringLiteral("ping")) {
      transmit(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                           {QStringLiteral("id"), id},
                           {QStringLiteral("result"), QJsonObject{}}});
      return;
    }
    const int localId = nextServerRequestId_--;
    ServerRequestState state;
    state.method = method;
    state.params = message.value(QStringLiteral("params")).toObject();
    state.legacyId = id;
    state.legacy = true;
    serverRequests_.insert(localId, state);
    emit serverRequest(config_.name, localId, method, state.params);
    return;
  }
  if (message.contains(QStringLiteral("method"))) {
    // Notification (no id).
    const QString method = message.value(QStringLiteral("method")).toString();
    const QJsonObject params = message.value(QStringLiteral("params")).toObject();
    if (method == QStringLiteral("notifications/progress")) {
      emit progress(config_.name, progressTokenString(params.value(QStringLiteral("progressToken"))),
                    params.value(QStringLiteral("progress")).toDouble(),
                    params.value(QStringLiteral("total")).toDouble(-1),
                    params.value(QStringLiteral("message")).toString());
    } else if (method == QStringLiteral("notifications/tools/list_changed")) {
      emit listChanged(config_.name, QStringLiteral("tools"));
      if (ready_) requestTools();
    } else if (method == QStringLiteral("notifications/resources/list_changed")) {
      emit listChanged(config_.name, QStringLiteral("resources"));
      if (ready_) {
        requestResources();
        requestResourceTemplates();
      }
    } else if (method == QStringLiteral("notifications/prompts/list_changed")) {
      emit listChanged(config_.name, QStringLiteral("prompts"));
      if (ready_) requestPrompts();
    } else if (method == QStringLiteral("notifications/resources/updated")) {
      emit listChanged(config_.name,
                       QStringLiteral("resource:") + params.value(QStringLiteral("uri")).toString());
    } else if (method == QStringLiteral("notifications/message")) {
      const QJsonValue data = params.value(QStringLiteral("data"));
      emit logMessage(config_.name, params.value(QStringLiteral("level")).toString(),
                      jsonValueToText(data));
    } else if (method == QStringLiteral("notifications/elicitation/complete")) {
      emit elicitationCompleted(config_.name,
                                params.value(QStringLiteral("elicitationId")).toString());
    }
    return;
  }
  if (!message.contains(QStringLiteral("id"))) return;
  const QJsonValue idValue = message.value(QStringLiteral("id"));
  const int id = idValue.isString() ? idValue.toString().toInt() : idValue.toInt();
  if (!pending_.contains(id)) return;
  if (message.contains(QStringLiteral("error"))) {
    const QJsonObject err = message.value(QStringLiteral("error")).toObject();
    const QString error = err.value(QStringLiteral("message")).toString();
    PendingRequest pending = pending_.value(id);
    if (pending.method == QStringLiteral("server/discover") && probingFallback_) {
      pending_.remove(id);
      settleTimer(pending);
      probingFallback_ = false;
      fallbackToLegacy();
      return;
    }
    finishPending(id, false, QJsonObject{},
                  error.isEmpty() ? QStringLiteral("MCP request failed") : error);
    return;
  }
  QJsonObject result = message.value(QStringLiteral("result")).toObject();
  const QString resultType = result.value(QStringLiteral("resultType")).toString();
  if (resultType == QStringLiteral("input_required")) {
    PendingRequest pending = pending_.value(id);
    pending_.remove(id);
    settleTimer(pending);
    handleInputRequired(id, pending, result);
    return;
  }
  finishPending(id, true, result, QString());
}

void McpClient::handleInputRequired(int originalId, const PendingRequest &pending,
                                    const QJsonObject &result)
{
  Q_UNUSED(originalId);
  if (pending.retries >= 4) {
    if (pending.callback)
      pending.callback(false, QJsonObject{},
                       QStringLiteral("MCP server requested too many input rounds"));
    return;
  }
  const QJsonObject inputRequests = result.value(QStringLiteral("inputRequests")).toObject();
  const QString requestState = result.value(QStringLiteral("requestState")).toString();
  const bool hasRequestState = result.contains(QStringLiteral("requestState"))
      && result.value(QStringLiteral("requestState")).isString();
  struct Batch {
    PendingRequest pending;
    QJsonObject responses;
    QString requestState;
    bool hasRequestState = false;
    int remaining = 0;
    bool failed = false;
    QString error;
  };
  auto batch = std::make_shared<Batch>();
  batch->pending = pending;
  batch->pending.retries += 1;
  batch->requestState = requestState;
  batch->hasRequestState = hasRequestState;
  auto retry = std::make_shared<std::function<void()>>();
  *retry = [this, batch]() {
    if (stopping_) return;
    if (batch->failed) {
      if (batch->pending.callback)
        batch->pending.callback(false, QJsonObject{},
                                batch->error.isEmpty() ? QStringLiteral("MCP input request failed")
                                                       : batch->error);
      return;
    }
    QJsonObject params = batch->pending.originalParams;
    if (!batch->responses.isEmpty())
      params[QStringLiteral("inputResponses")] = batch->responses;
    if (batch->hasRequestState)
      params[QStringLiteral("requestState")] = batch->requestState;
    const int newId = nextId_++;
    batch->pending.retries += 0; // already incremented on the copied pending
    sendPrepared(newId, batch->pending, params, 120000);
  };
  if (inputRequests.isEmpty()) {
    (*retry)();
    return;
  }
  const QStringList keys = inputRequests.keys();
  batch->remaining = keys.size();
  for (const QString &key : keys) {
    const QJsonObject request = inputRequests.value(key).toObject();
    const QString method = request.value(QStringLiteral("method")).toString();
    const QJsonObject params = request.value(QStringLiteral("params")).toObject();
    dispatchServerRequest(method, params,
                          [this, batch, key, retry](bool ok, const QJsonObject &response,
                                                    const QJsonObject &error) {
                            if (!ok) {
                              batch->failed = true;
                              batch->error = error.value(QStringLiteral("message")).toString(
                                  QStringLiteral("MCP input request failed"));
                            } else {
                              batch->responses[key] = response;
                            }
                            batch->remaining -= 1;
                            if (batch->remaining == 0) {
                              if (stopping_) return;
                              (*retry)();
                            }
                          });
  }
}

void McpClient::dispatchServerRequest(
    const QString &method, const QJsonObject &params,
    std::function<void(bool, const QJsonObject &, const QJsonObject &)> completion)
{
  if (method == QStringLiteral("roots/list")) {
    if (completion)
      completion(true, QJsonObject{{QStringLiteral("roots"), rootObjects_}}, QJsonObject{});
    return;
  }
  const int localId = nextServerRequestId_--;
  ServerRequestState state;
  state.method = method;
  state.params = params;
  state.legacy = false;
  state.completion = std::move(completion);
  serverRequests_.insert(localId, state);
  emit serverRequest(config_.name, localId, method, params);
}

void McpClient::respondServerRequest(int requestId, const QJsonObject &result,
                                     const QJsonObject &error)
{
  auto it = serverRequests_.find(requestId);
  if (it == serverRequests_.end()) return;
  ServerRequestState state = it.value();
  serverRequests_.erase(it);
  const bool hasError = !error.isEmpty();
  if (state.legacy) {
    QJsonObject response{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                         {QStringLiteral("id"), state.legacyId}};
    if (hasError) response[QStringLiteral("error")] = error;
    else response[QStringLiteral("result")] = result;
    transmit(response);
    return;
  }
  if (state.completion) state.completion(!hasError, result, error);
}

void McpClient::respondElicitation(int requestId, const QString &action,
                                   const QJsonObject &content)
{
  QJsonObject result{{QStringLiteral("action"), action}};
  if (!content.isEmpty()) result[QStringLiteral("content")] = content;
  respondServerRequest(requestId, result);
}

void McpClient::setRoots(const QJsonArray &roots)
{
  rootObjects_ = roots;
  roots_.clear();
  for (const QJsonValue &value : roots) {
    const QString uri = value.toObject().value(QStringLiteral("uri")).toString();
    if (!uri.isEmpty()) roots_ << uri;
  }
}

void McpClient::cancelRequest(int requestId, const QString &reason)
{
  auto it = pending_.find(requestId);
  if (it == pending_.end()) return;
  PendingRequest pending = it.value();
  pending_.erase(it);
  settleTimer(pending);
  QJsonObject params{{QStringLiteral("requestId"), requestId}};
  if (!reason.isEmpty()) params[QStringLiteral("reason")] = reason;
  transmit(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                       {QStringLiteral("method"), QStringLiteral("notifications/cancelled")},
                       {QStringLiteral("params"), decorateParams(
                            QStringLiteral("notifications/cancelled"), params, false, QString())}});
  if (pending.callback)
    pending.callback(false, QJsonObject{},
                     reason.isEmpty() ? QStringLiteral("MCP request cancelled") : reason);
}

void McpClient::requestTools()
{
  if (!ready_) return;
  struct Collector {
    QVector<McpTool> tools;
    int pages = 0;
  };
  auto collector = std::make_shared<Collector>();
  auto fetch = std::make_shared<std::function<void(const QString &)>>();
  *fetch = [this, collector, fetch](const QString &cursor) {
    QJsonObject params;
    if (!cursor.isEmpty()) params[QStringLiteral("cursor")] = cursor;
    sendRequest(QStringLiteral("tools/list"), params,
                [this, collector, fetch](bool ok, const QJsonObject &result,
                                         const QString &error) {
                  if (!ok) {
                    logWarn(QStringLiteral("mcp[%1]: tools/list failed: %2")
                                .arg(config_.name, error));
                    return;
                  }
                  for (const QJsonValue &value :
                       result.value(QStringLiteral("tools")).toArray()) {
                    const QJsonObject entry = value.toObject();
                    McpTool tool;
                    tool.server = config_.name;
                    tool.name = entry.value(QStringLiteral("name")).toString();
                    tool.title = entry.value(QStringLiteral("title")).toString();
                    tool.description = entry.value(QStringLiteral("description")).toString();
                    tool.inputSchema = entry.value(QStringLiteral("inputSchema")).toObject();
                    tool.outputSchema = entry.value(QStringLiteral("outputSchema")).toObject();
                    if (!tool.name.isEmpty()) collector->tools.append(tool);
                  }
                  ++collector->pages;
                  const QString next = result.value(QStringLiteral("nextCursor")).toString();
                  if (!next.isEmpty() && collector->pages < 1000) (*fetch)(next);
                  else emit toolsListed(config_.name, collector->tools);
                },
                30000);
  };
  (*fetch)(QString());
}

void McpClient::requestResources()
{
  if (!ready_) return;
  auto resources = std::make_shared<QVector<McpResource>>();
  auto fetch = std::make_shared<std::function<void(const QString &)>>();
  auto pages = std::make_shared<int>(0);
  *fetch = [this, resources, fetch, pages](const QString &cursor) {
    QJsonObject params;
    if (!cursor.isEmpty()) params[QStringLiteral("cursor")] = cursor;
    sendRequest(QStringLiteral("resources/list"), params,
                [this, resources, fetch, pages](bool ok, const QJsonObject &result,
                                                const QString &) {
                  if (!ok) return;
                  for (const QJsonValue &value :
                       result.value(QStringLiteral("resources")).toArray()) {
                    const QJsonObject entry = value.toObject();
                    McpResource resource;
                    resource.uri = entry.value(QStringLiteral("uri")).toString();
                    resource.name = entry.value(QStringLiteral("name")).toString();
                    resource.title = entry.value(QStringLiteral("title")).toString();
                    resource.description =
                        entry.value(QStringLiteral("description")).toString();
                    resource.mimeType = entry.value(QStringLiteral("mimeType")).toString();
                    if (!resource.uri.isEmpty()) resources->append(resource);
                  }
                  ++*pages;
                  const QString next = result.value(QStringLiteral("nextCursor")).toString();
                  if (!next.isEmpty() && *pages < 1000) (*fetch)(next);
                  else emit resourcesListed(config_.name, *resources);
                });
  };
  (*fetch)(QString());
}

void McpClient::requestResourceTemplates()
{
  if (!ready_) return;
  auto templates = std::make_shared<QVector<McpResourceTemplate>>();
  auto fetch = std::make_shared<std::function<void(const QString &)>>();
  auto pages = std::make_shared<int>(0);
  *fetch = [this, templates, fetch, pages](const QString &cursor) {
    QJsonObject params;
    if (!cursor.isEmpty()) params[QStringLiteral("cursor")] = cursor;
    sendRequest(QStringLiteral("resources/templates/list"), params,
                [this, templates, fetch, pages](bool ok, const QJsonObject &result,
                                                const QString &) {
                  if (!ok) return;
                  for (const QJsonValue &value :
                       result.value(QStringLiteral("resourceTemplates")).toArray()) {
                    const QJsonObject entry = value.toObject();
                    McpResourceTemplate templ;
                    templ.uriTemplate =
                        entry.value(QStringLiteral("uriTemplate")).toString();
                    templ.name = entry.value(QStringLiteral("name")).toString();
                    templ.title = entry.value(QStringLiteral("title")).toString();
                    templ.description =
                        entry.value(QStringLiteral("description")).toString();
                    templ.mimeType = entry.value(QStringLiteral("mimeType")).toString();
                    if (!templ.uriTemplate.isEmpty()) templates->append(templ);
                  }
                  ++*pages;
                  const QString next = result.value(QStringLiteral("nextCursor")).toString();
                  if (!next.isEmpty() && *pages < 1000) (*fetch)(next);
                  else emit resourceTemplatesListed(config_.name, *templates);
                });
  };
  (*fetch)(QString());
}

void McpClient::requestPrompts()
{
  if (!ready_) return;
  auto prompts = std::make_shared<QVector<McpPrompt>>();
  auto fetch = std::make_shared<std::function<void(const QString &)>>();
  auto pages = std::make_shared<int>(0);
  *fetch = [this, prompts, fetch, pages](const QString &cursor) {
    QJsonObject params;
    if (!cursor.isEmpty()) params[QStringLiteral("cursor")] = cursor;
    sendRequest(QStringLiteral("prompts/list"), params,
                [this, prompts, fetch, pages](bool ok, const QJsonObject &result,
                                              const QString &) {
                  if (!ok) return;
                  for (const QJsonValue &value :
                       result.value(QStringLiteral("prompts")).toArray()) {
                    const QJsonObject entry = value.toObject();
                    McpPrompt prompt;
                    prompt.name = entry.value(QStringLiteral("name")).toString();
                    prompt.description =
                        entry.value(QStringLiteral("description")).toString();
                    for (const QJsonValue &arg :
                         entry.value(QStringLiteral("arguments")).toArray()) {
                      const QJsonObject a = arg.toObject();
                      McpPromptArgument pa;
                      pa.name = a.value(QStringLiteral("name")).toString();
                      pa.description = a.value(QStringLiteral("description")).toString();
                      pa.required = a.value(QStringLiteral("required")).toBool();
                      if (!pa.name.isEmpty()) prompt.arguments.append(pa);
                    }
                    if (!prompt.name.isEmpty()) prompts->append(prompt);
                  }
                  ++*pages;
                  const QString next = result.value(QStringLiteral("nextCursor")).toString();
                  if (!next.isEmpty() && *pages < 1000) (*fetch)(next);
                  else emit promptsListed(config_.name, *prompts);
                });
  };
  (*fetch)(QString());
}

int McpClient::readResource(const QString &uri)
{
  if (!ready_) return -1;
  auto holder = std::make_shared<int>(-1);
  const int id = sendRequest(
      QStringLiteral("resources/read"), QJsonObject{{QStringLiteral("uri"), uri}},
      [this, uri, holder](bool ok, const QJsonObject &result, const QString &error) {
        if (!ok) {
          emit resourceRead(config_.name, uri, error, QString(), QByteArray(), false, *holder);
          return;
        }
        QStringList text;
        QString mime;
        QByteArray blob;
        for (const QJsonValue &value : result.value(QStringLiteral("contents")).toArray()) {
          const QJsonObject content = value.toObject();
          if (mime.isEmpty()) mime = content.value(QStringLiteral("mimeType")).toString();
          if (content.value(QStringLiteral("text")).isString())
            text << content.value(QStringLiteral("text")).toString();
          else if (content.value(QStringLiteral("blob")).isString() && blob.isEmpty())
            blob = QByteArray::fromBase64(
                content.value(QStringLiteral("blob")).toString().toLatin1());
        }
        emit resourceRead(config_.name, uri, text.join(QLatin1Char('\n')), mime, blob, true,
                          *holder);
      },
      30000);
  *holder = id;
  return id;
}

int McpClient::getPrompt(const QString &name, const QJsonObject &arguments)
{
  if (!ready_) return -1;
  QJsonObject params{{QStringLiteral("name"), name}};
  if (!arguments.isEmpty()) params[QStringLiteral("arguments")] = arguments;
  auto holder = std::make_shared<int>(-1);
  const int id = sendRequest(
      QStringLiteral("prompts/get"), params,
      [this, name, holder](bool ok, const QJsonObject &result, const QString &error) {
        if (!ok) {
          emit promptResult(config_.name, name, error, QJsonArray(), false, *holder);
          return;
        }
        emit promptResult(config_.name, name,
                          result.value(QStringLiteral("description")).toString(),
                          result.value(QStringLiteral("messages")).toArray(), true, *holder);
      },
      30000);
  *holder = id;
  return id;
}

int McpClient::callTool(const QString &tool, const QJsonObject &arguments)
{
  if (!ready_) return -1;
  if (transport_ == Transport::Stdio && process_.state() != QProcess::Running) return -2;
  auto holder = std::make_shared<int>(-1);
  const int id = sendRequest(
      QStringLiteral("tools/call"),
      QJsonObject{{QStringLiteral("name"), tool}, {QStringLiteral("arguments"), arguments}},
      [this, tool, holder](bool ok, const QJsonObject &result, const QString &error) {
        if (!ok) {
          emit toolResult(config_.name, tool, error, false, *holder, QByteArray(), QString());
          emit toolContent(config_.name, tool, QJsonArray(),
                           QJsonObject{{QStringLiteral("error"), error}}, *holder, false);
          return;
        }
        QStringList text;
        QByteArray imageData;
        QString imageMime;
        const QJsonArray content = result.value(QStringLiteral("content")).toArray();
        for (const QJsonValue &value : content) {
          const QJsonObject block = value.toObject();
          const QString type = block.value(QStringLiteral("type")).toString();
          if (type == QStringLiteral("text")) {
            text << block.value(QStringLiteral("text")).toString();
          } else if (type == QStringLiteral("image")) {
            if (imageData.isEmpty()) {
              imageData = QByteArray::fromBase64(
                  block.value(QStringLiteral("data")).toString().toLatin1());
              imageMime = block.value(QStringLiteral("mimeType")).toString();
              if (imageMime.isEmpty()) imageMime = QStringLiteral("image/png");
            }
            text << QStringLiteral("[image %1]")
                        .arg(block.value(QStringLiteral("mimeType")).toString(
                            QStringLiteral("image/png")));
          } else if (type == QStringLiteral("audio")) {
            text << QStringLiteral("[audio %1]")
                        .arg(block.value(QStringLiteral("mimeType")).toString(
                            QStringLiteral("audio")));
          } else if (type == QStringLiteral("resource")) {
            const QJsonObject resource = block.value(QStringLiteral("resource")).toObject();
            if (resource.value(QStringLiteral("text")).isString())
              text << resource.value(QStringLiteral("text")).toString();
            else
              text << QStringLiteral("[resource %1%2]")
                           .arg(resource.value(QStringLiteral("uri")).toString(),
                                resource.value(QStringLiteral("mimeType")).toString().isEmpty()
                                    ? QString()
                                    : QStringLiteral(" (")
                                          + resource.value(QStringLiteral("mimeType")).toString()
                                          + QLatin1Char(')'));
          } else if (type == QStringLiteral("resource_link")) {
            const QString label = block.value(QStringLiteral("title")).toString(
                block.value(QStringLiteral("name")).toString(
                    QStringLiteral("resource")));
            const QString uri = block.value(QStringLiteral("uri")).toString();
            text << (uri.isEmpty() ? label : label + QLatin1Char('\n') + uri);
          } else if (type == QStringLiteral("text") || block.contains(QStringLiteral("text"))) {
            text << block.value(QStringLiteral("text")).toString();
          }
        }
        QString output = text.join(QLatin1Char('\n'));
        const QJsonValue structured = result.value(QStringLiteral("structuredContent"));
        if (output.isEmpty() && !structured.isUndefined() && !structured.isNull()) {
          if (structured.isString()) output = structured.toString();
          else if (structured.isObject())
            output = QString::fromUtf8(
                QJsonDocument(structured.toObject()).toJson(QJsonDocument::Compact));
          else if (structured.isArray())
            output = QString::fromUtf8(
                QJsonDocument(structured.toArray()).toJson(QJsonDocument::Compact));
          else output = jsonValueToText(structured);
        }
        const bool isError = result.value(QStringLiteral("isError")).toBool(false);
        emit toolResult(config_.name, tool, output, !isError, *holder, imageData, imageMime);
        emit toolContent(config_.name, tool, content, structured, *holder, !isError);
      },
      120000, true);
  *holder = id;
  return id;
}

void McpClient::subscribeResource(const QString &uri)
{
  if (uri.isEmpty()) return;
  subscribedResources_.insert(uri);
  if (!ready_) return;
  if (modern_) {
    if (subscriptionsOpened_) {
      if (subscriptionRequestId_ >= 0 && pending_.contains(subscriptionRequestId_))
        cancelRequest(subscriptionRequestId_, QStringLiteral("Re-subscribing resources"));
      subscriptionsOpened_ = false;
    }
    openModernSubscriptions();
    return;
  }
  sendRequest(QStringLiteral("resources/subscribe"), QJsonObject{{QStringLiteral("uri"), uri}},
              [](bool, const QJsonObject &, const QString &) {}, 30000);
}

void McpClient::unsubscribeResource(const QString &uri)
{
  if (uri.isEmpty()) return;
  subscribedResources_.remove(uri);
  if (!ready_) return;
  if (modern_) {
    if (subscriptionsOpened_) {
      if (subscriptionRequestId_ >= 0 && pending_.contains(subscriptionRequestId_))
        cancelRequest(subscriptionRequestId_, QStringLiteral("Updating resource subscriptions"));
      subscriptionsOpened_ = false;
    }
    openModernSubscriptions();
    return;
  }
  sendRequest(QStringLiteral("resources/unsubscribe"), QJsonObject{{QStringLiteral("uri"), uri}},
              [](bool, const QJsonObject &, const QString &) {}, 30000);
}

} // namespace lazycoder
