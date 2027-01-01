#include "cliapp.h"

#include "service/serviceclient.h"

#include "agent/context.h"
#include "agent/externalagent.h"
#include "agent/mcpclient.h"
#include "agent/mcpmanager.h"
#include "agent/skillrequirements.h"
#include "agent/skills.h"
#include "agent/swarm.h"
#include "agent/tools.h"
#include "authcli.h"
#include "core/logger.h"
#include "core/modelpresets.h"
#include "core/paths.h"
#include "agent/skills.h"
#include "core/tokens.h"
#include "core/update.h"
#include "core/usagelimit.h"
#include "platform/updater.h"
#include "platform/usageservice.h"
#include "platform/workspace.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QMimeDatabase>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTimer>
#include <QCoreApplication>
#include <QtConcurrentRun>
#include <QUuid>

namespace lazycoder {
namespace {

qint64 nowMs()
{
  return QDateTime::currentMSecsSinceEpoch();
}
QString uuid()
{
  return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

template <typename T>
const T &pendingFor(const QHash<QString, T> &map, const QString &sessionId)
{
  static const T empty;
  for (auto it = map.constBegin(); it != map.constEnd(); ++it) {
    if (it.value().sessionId == sessionId) return it.value();
  }
  return empty;
}

QString titleFromText(const QString &content)
{
  return content.simplified().left(60);
}

bool isExistingDir(const QString &path)
{
  return !path.isEmpty() && QFileInfo(path).isDir();
}

} // namespace

CliApp::CliApp(const CliOptions &options, QObject *parent)
    : QObject(parent), opts_(options), usageWatcher_(new QFutureWatcher<UsageSummary>(this))
{
  catalog_ = new ModelCatalog(this);
  signIn_ = new WebsiteSignIn(this);
  connect(signIn_, &WebsiteSignIn::ready, this, [this](const QUrl &url) { emit signInUrlReady(url); });
  connect(signIn_, &WebsiteSignIn::succeeded, this, [this](const QString &token) {
    SecretStore::put(QStringLiteral("websiteToken"), token, paths::secretsFile());
    settings_.signedIn = true;
    applyWebsiteTokenIdentityCli(settings_, true);
    saveSettings();
    emit signedInChanged();
    const QString who = settings_.profileEmail.isEmpty() ? settings_.profileName
                                                           : settings_.profileEmail;
    emit toast(who.isEmpty() ? QStringLiteral("Signed in to LazyCode")
                             : QStringLiteral("Signed in as %1").arg(who));
  });
  connect(signIn_, &WebsiteSignIn::failed, this, [this](const QString &message) {
    emit toast(message, true);
  });
  connect(catalog_, &ModelCatalog::catalogChanged, this, [this] { emit catalogChanged(); });
  connect(usageWatcher_, &QFutureWatcher<UsageSummary>::finished, this, &CliApp::onUsageFinished);
}

CliApp::~CliApp()
{
  if (usageWatcher_) {
    usageWatcher_->disconnect(this);
    if (usageWatcher_->isRunning()) usageWatcher_->waitForFinished();
  }
  delete store_; // plain (non-QObject) store; its dtor flushes pending saves
}

void CliApp::flushForExit()
{
  // Synchronous final save before an immediate process exit (the event
  // loop will not run again to flush the coalesced async save).
  if (store_) store_->save();
}

bool CliApp::init(QString *error)
{
  settings_ = AppSettings::load(paths::settingsFile());
  installBundledSkills();
  ensureSkillPythonRuntime();
  const bool wasChosen = settings_.modelChosen;
  settings_.applyDefaultHouseModel();
  apiKey_ = SecretStore::get(QStringLiteral("apiKey"), paths::secretsFile());

  bool changed = settings_.modelChosen != wasChosen;
  if (!opts_.engine.isEmpty() && opts_.engine != settings_.agentEngine) {
    // Migration aliases for the removed LazyHarness engine map to OpenCode.
    settings_.agentEngine = (opts_.engine == QStringLiteral("lazyharness")
                             || opts_.engine == QStringLiteral("langchain"))
        ? QStringLiteral("opencode")
        : opts_.engine;
    settings_.modelChosen = true;
    changed = true;
  }
  if (!opts_.model.isEmpty()) {
    settings_.modelChosen = true;
    changed = true;
    if (settings_.agentEngine == QStringLiteral("claude")) settings_.claudeModel = opts_.model;
    else if (settings_.agentEngine == QStringLiteral("opencode")) settings_.opencodeModel = opts_.model;
    else if (settings_.agentEngine == QStringLiteral("antigravity")) settings_.antigravityModel = opts_.model;
    else settings_.model = opts_.model;
  }
  if (!opts_.effort.isEmpty() && opts_.effort != settings_.reasoningEffort) {
    settings_.reasoningEffort = opts_.effort;
    changed = true;
  }
  if (!opts_.baseUrl.isEmpty() && opts_.baseUrl != settings_.baseUrl) {
    settings_.baseUrl = opts_.baseUrl;
    changed = true;
  }
  if (!opts_.apiKey.isEmpty()) {
    apiKey_ = opts_.apiKey;
    SecretStore::put(QStringLiteral("apiKey"), apiKey_, paths::secretsFile());
  }
  if (changed) saveSettings();

  workspaceRoot_ = opts_.workspace;
  // The directory the CLI is launched from wins: a stale lastWorkspace from
  // an earlier project must not hijack the session. --workspace still wins
  // over both, and lastWorkspace remains the fallback when the cwd is unusable.
  if (!isExistingDir(workspaceRoot_)) workspaceRoot_ = QDir::currentPath();
  if (!isExistingDir(workspaceRoot_)) workspaceRoot_ = settings_.lastWorkspace;
  if (!isExistingDir(workspaceRoot_)) {
    if (error) *error = QStringLiteral("workspace does not exist: %1").arg(workspaceRoot_);
    return false;
  }
  workspaceRoot_ = QDir(workspaceRoot_).absolutePath();
  settings_.lastWorkspace = workspaceRoot_;
  saveSettings();

  store_ = new ConversationStore(paths::userDataDir());
  store_->load();
  catalog_->loadLimitsCache();

  agent_ = new AgentLoop(store_, &settings_, this);
  agent_->setModelProvider([this] { return modelConfig(); });
  if (!opts_.agentsFile.isEmpty()) {
    definitionWarnings_ = agent_->setSessionAgentDefinitionsFile(opts_.agentsFile);
  }
  agent_->restoreGoalWakeups();
  if (SwarmManager *swarm = agent_->swarm()) {
    connect(swarm, &SwarmManager::agentSpawned, this, [this](const QString &) { emit stateChanged(); });
    connect(swarm, &SwarmManager::agentStateChanged, this, [this](const QString &, AgentState) { emit stateChanged(); });
    connect(swarm, &SwarmManager::agentUsageChanged, this, [this](const QString &, const TokenUsage &) { emit stateChanged(); });
    connect(swarm, &SwarmManager::agentFinished, this, [this](const AgentResult &) { emit stateChanged(); });
    connect(swarm, &SwarmManager::swarmFinished, this, [this](const QString &) { emit stateChanged(); });
  }

  mcp_ = new McpManager(settings_.mcpServers, this);
  agent_->setMcpManager(mcp_);
  connect(mcp_, &McpManager::toolsChanged, this, [this] { emit stateChanged(); });
  connect(mcp_, &McpManager::serverFailed, this,
          [this](const QString &server, const QString &message) {
            emit toast(QStringLiteral("MCP server %1: %2").arg(server, message), true);
          });

  // AgentLoop signal wiring (mirrors MainWindow's streaming routing).
  connect(agent_, &AgentLoop::userMessageAdded, this, [this](const QString &sessionId, const Message &message) {
    if (Transcript *target = transcriptForSession(sessionId)) {
      target->appendUser(message.id, message.content);
      emit transcriptChanged();
    }
  });
  connect(agent_, &AgentLoop::assistantStarted, this,
          [this](const QString &sessionId, const QString &requestId, const QString &messageId) {
            requestSession_.insert(requestId, sessionId);
            requestMessage_.insert(requestId, messageId);
            Live live;
            live.sessionId = sessionId;
            live.startedMs = nowMs();
            live.lastDeltaMs = live.startedMs;
            live_.insert(requestId, live);
            emit stateChanged();
          });
  const auto noteDelta = [this](const QString &requestId, qint64 chars) {
    auto it = live_.find(requestId);
    if (it == live_.end()) return;
    const qint64 count = qMax<qint64>(0, chars);
    it.value().outputChars += count;
    it.value().streamedChars += count;
    const qint64 now = nowMs();
    if (it.value().sawDelta) it.value().generationMs += qMin<qint64>(now - it.value().lastDeltaMs, 1000);
    it.value().sawDelta = true;
    it.value().lastDeltaMs = now;
  };
  connect(agent_, &AgentLoop::textDelta, this, [this, noteDelta](const QString &requestId, const QString &delta) {
    noteDelta(requestId, delta.size());
    emit streamedText(requestId, delta);
    if (Transcript *target = transcriptForSession(requestSession_.value(requestId))) {
      target->appendAssistantText(requestMessage_.value(requestId), delta);
      emit transcriptChanged();
    }
  });
  connect(agent_, &AgentLoop::reasoningDelta, this,
          [this, noteDelta](const QString &requestId, const QString &delta) {
            noteDelta(requestId, delta.size());
            emit streamedReasoning(requestId, delta);
            if (Transcript *target = transcriptForSession(requestSession_.value(requestId))) {
              target->appendReasoning(requestMessage_.value(requestId), delta);
              emit transcriptChanged();
            }
          });
  connect(agent_, &AgentLoop::toolStarted, this, [this](const QString &requestId, const ToolCall &call) {
    // Tool arguments are model output too - usually the bulk of an agent
    // turn (file contents, patches, commands) - so they feed the live token
    // estimate even though they never render as streamed text.
    if (auto it = live_.find(requestId); it != live_.end()) {
      const QString arguments = call.extra.value(QStringLiteral("argumentsText")).toString();
      it.value().outputChars += arguments.isEmpty()
          ? QJsonDocument(call.input).toJson(QJsonDocument::Compact).size()
          : arguments.size();
    }
    emit streamedToolStarted(requestId, call);
    if (Transcript *target = transcriptForSession(requestSession_.value(requestId))) {
      target->upsertTool(requestMessage_.value(requestId), call);
      emit transcriptChanged();
    }
  });
  connect(agent_, &AgentLoop::toolUpdated, this, [this](const QString &requestId, const ToolCall &call) {
    if (Transcript *target = transcriptForSession(requestSession_.value(requestId))) {
      target->upsertTool(requestMessage_.value(requestId), call);
      emit transcriptChanged();
    }
  });
  connect(agent_, &AgentLoop::toolFinished, this, [this](const QString &requestId, const ToolCall &call) {
    emit streamedToolFinished(requestId, call);
    if (Transcript *target = transcriptForSession(requestSession_.value(requestId))) {
      target->upsertTool(requestMessage_.value(requestId), call);
      emit transcriptChanged();
    }
  });
  connect(agent_, &AgentLoop::retryStatus, this,
          [this](const QString &requestId, int attempt, const QString &message, qint64) {
            if (Transcript *target = transcriptForSession(requestSession_.value(requestId))) {
              target->appendRetry(requestMessage_.value(requestId), attempt, message);
              emit transcriptChanged();
            }
          });
  connect(agent_, &AgentLoop::turnFinished, this, [this](const QString &sessionId, const QString &requestId) {
    const QString messageId = requestMessage_.value(requestId);
    if (Transcript *target = transcriptForSession(sessionId)) {
      target->finishMessage(messageId);
      emit transcriptChanged();
    }
    live_.remove(requestId);
    requestSession_.remove(requestId);
    requestMessage_.remove(requestId);
    emit turnDone(sessionId, requestId);
    emit stateChanged();
    flushQueue(sessionId);
  });
  connect(agent_, &AgentLoop::turnFailed, this,
          [this](const QString &sessionId, const QString &requestId, const QString &message, bool aborted) {
            const QString messageId = requestMessage_.value(requestId);
            if (Transcript *target = transcriptForSession(sessionId)) {
              target->finishMessage(messageId);
              if (!aborted) target->appendError(message);
              emit transcriptChanged();
            }
            if (!aborted) noteUsageLimit(sessionId, message);
            live_.remove(requestId);
            requestSession_.remove(requestId);
            requestMessage_.remove(requestId);
            emit turnError(sessionId, requestId, message, aborted);
            emit stateChanged();
            flushQueue(sessionId);
          });
  connect(agent_, &AgentLoop::sessionChanged, this, [this](const QString &sessionId) {
    if (sessionId == activeSessionId_) emit stateChanged();
  });
  connect(agent_, &AgentLoop::systemNote, this, [this](const QString &sessionId, const QString &text) {
    if (Transcript *target = transcriptForSession(sessionId)) {
      target->appendSystem(text);
      emit transcriptChanged();
    }
  });
  connect(agent_, &AgentLoop::goalChanged, this, [this](const QString &sessionId) {
    if (sessionId == activeSessionId_) emit stateChanged();
  });
  connect(agent_, &AgentLoop::todosChanged, this, [this](const QString &sessionId) {
    if (sessionId == activeSessionId_) emit stateChanged();
  });
  connect(agent_, &AgentLoop::compactionStarted, this,
          [this](const QString &sessionId, bool) {
            compactingSince_.insert(sessionId, nowMs());
            if (sessionId == activeSessionId_) emit stateChanged();
          });
  connect(agent_, &AgentLoop::compactionFinished, this,
          [this](const QString &sessionId, bool automatic, int removed, bool summarized) {
            compactingSince_.remove(sessionId);
            if (sessionId == activeSessionId_ && removed > 0) {
              if (const Session *current = activeSession()) transcript_.seed(*current);
              emit transcriptChanged();
            }
            if (removed > 0) {
              const QString text = automatic
                  ? QStringLiteral("Conversation auto-compacted (%1 messages removed)").arg(removed)
                  : QStringLiteral("Conversation compacted (%1 messages removed%2)").arg(removed)
                        .arg(summarized ? QStringLiteral(", summarized") : QString());
              emit toast(text);
            }
            emit stateChanged();
          });
  connect(agent_, &AgentLoop::approvalRequested, this,
          [this](const QString &sessionId, const QString &toolCallId, const QString &kind,
                 const QString &description) {
            PendingApprovalUi pending;
            pending.sessionId = sessionId;
            pending.toolCallId = toolCallId;
            pending.kind = kind;
            pending.description = description;
            approvals_.insert(toolCallId, pending);
            emit pendingChanged();
            emit stateChanged();
          });
  connect(agent_, &AgentLoop::questionAsked, this,
          [this](const QString &sessionId, const QString &toolCallId, const QJsonArray &questions) {
            PendingQuestionUi pending;
            pending.sessionId = sessionId;
            pending.toolCallId = toolCallId;
            pending.questions = questions;
            questions_.insert(toolCallId, pending);
            emit pendingChanged();
            emit stateChanged();
          });
  connect(agent_, &AgentLoop::planProposed, this,
          [this](const QString &sessionId, const QString &toolCallId, const QString &planMarkdown) {
            PendingPlanUi pending;
            pending.sessionId = sessionId;
            pending.toolCallId = toolCallId;
            pending.planMarkdown = planMarkdown;
            plans_.insert(toolCallId, pending);
            emit pendingChanged();
            emit stateChanged();
          });
  applyProxy(settings_);
  return true;
}

void CliApp::startDeferred()
{
  for (const QString &warning : definitionWarnings_) emit toast(warning, true);
  definitionWarnings_.clear();
  if (mcp_) mcp_->start();
  catalog_->refresh(settings_.baseUrl, endpointApiKey(), settings_.opencodePath,
                    settings_.antigravityPath);
  recoverInterruptedTask();
  QTimer::singleShot(800, this, &CliApp::startAutoUpdate);
}

void CliApp::startAutoUpdate()
{
  if (!qEnvironmentVariable("LAZYCODER_USER_DATA").isEmpty()) return;
  if (qEnvironmentVariable("LAZYCODER_NO_AUTO_UPDATE") == QStringLiteral("1")) return;
  if (updater_) return;

  const QString manifestUrl = qEnvironmentVariable("LAZYCODER_UPDATE_URL", settings_.updateUrl);
  if (manifestUrl.isEmpty()) return;

  updater_ = new Updater(this);
  connect(updater_, &Updater::checked, this, [this, manifestUrl](const UpdateManifest &manifest) {
    if (compareVersions(manifest.version, QStringLiteral(LAZYCODER_VERSION)) <= 0) return;
#if defined(Q_OS_WIN)
    const QString platform = QStringLiteral("win32");
#elif defined(Q_OS_MAC)
    const QString platform = QStringLiteral("darwin");
#else
    const QString platform = QStringLiteral("linux");
#endif
    const QString arch = QSysInfo::currentCpuArchitecture().contains(QStringLiteral("arm64"))
        || QSysInfo::currentCpuArchitecture().contains(QStringLiteral("aarch64"))
        ? QStringLiteral("arm64")
        : QStringLiteral("x64");
    const UpdateFile file = selectUpdateFile(manifest, platform, arch);
    if (!file.usable()) {
      logInfo(QStringLiteral("cli auto-update: %1 available but no usable %2/%3 asset")
                  .arg(manifest.version, platform, arch));
      return;
    }
    pendingUpdateVersion_ = manifest.version;
#ifdef Q_OS_WIN
    const QString dest = QDir::tempPath() + QStringLiteral("/lazycoder-cli-update-%1.exe").arg(manifest.version);
#else
    const QString dest = QDir::tempPath() + QStringLiteral("/lazycoder-cli-update-%1.deb").arg(manifest.version);
#endif
    updater_->download(file, manifestUrl, dest);
  });
  connect(updater_, &Updater::checkFailed, this, [](const QString &message) {
    logInfo(QStringLiteral("cli auto-update check skipped: %1").arg(message));
  });
  connect(updater_, &Updater::downloaded, this, [this](const QString &path) {
    installCliUpdate(pendingUpdateVersion_, path);
  });
  connect(updater_, &Updater::downloadFailed, this, [](const QString &message) {
    logWarn(QStringLiteral("cli auto-update download failed: %1").arg(message));
  });
  updater_->check(manifestUrl);
}

void CliApp::installCliUpdate(const QString &version, const QString &packagePath)
{
  if (version.isEmpty() || version.contains(QLatin1Char('/')) || version.contains(QLatin1Char('\\'))
      || version.contains(QStringLiteral("..")) || packagePath.isEmpty() || !QFileInfo::exists(packagePath)) {
    return;
  }
#ifdef Q_OS_WIN
  if (QProcess::startDetached(packagePath, {QStringLiteral("/S")})) {
    updatedVersion_ = version;
    emit toast(QStringLiteral("LazyCode v%1 installing — restart to use the updated version").arg(version), false);
    emit stateChanged();
  } else {
    logWarn(QStringLiteral("cli auto-update: failed to launch installer %1").arg(packagePath));
  }
#elif defined(Q_OS_UNIX)
  const QString dpkgDeb = QStandardPaths::findExecutable(QStringLiteral("dpkg-deb"));
  if (dpkgDeb.isEmpty()) {
    QFile::remove(packagePath);
    logWarn(QStringLiteral("cli auto-update: dpkg-deb not found; skipping automatic install of %1").arg(version));
    return;
  }
  const QString prefix = qEnvironmentVariable("LAZYCODER_PREFIX", QDir::homePath() + QStringLiteral("/.local"));
  const QString dest = prefix + QStringLiteral("/opt/lazycoder/") + version;
  if (!QDir().mkpath(dest)) {
    QFile::remove(packagePath);
    logWarn(QStringLiteral("cli auto-update: cannot create %1").arg(dest));
    return;
  }
  auto *process = new QProcess(this);
  connect(process, &QProcess::errorOccurred, this, [process, packagePath](QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart) {
      QFile::remove(packagePath);
      process->deleteLater();
      logWarn(QStringLiteral("cli auto-update: failed to start dpkg-deb"));
    }
  });
  connect(process, &QProcess::finished, this,
          [this, process, version, prefix, dest, packagePath](int exitCode, QProcess::ExitStatus status) {
            process->deleteLater();
            QFile::remove(packagePath);
            if (status != QProcess::NormalExit || exitCode != 0) {
              logWarn(QStringLiteral("cli auto-update: dpkg-deb failed (code %1)").arg(exitCode));
              return;
            }
            const QString currentLink = prefix + QStringLiteral("/opt/lazycoder/current");
            QProcess::execute(QStringLiteral("ln"), {QStringLiteral("-sfn"), dest, currentLink});

            const QString binDir = prefix + QStringLiteral("/bin");
            QDir().mkpath(binDir);
            const QString wrapperPath = binDir + QStringLiteral("/lazycode");
            QSaveFile wrapper(wrapperPath);
            if (wrapper.open(QIODevice::WriteOnly)) {
              const QByteArray script = QByteArrayLiteral(
                  "#!/usr/bin/env bash\n"
                  "# LazyCode CLI launcher (installed by install-cli.sh / auto-updater)\n"
                  "root=\"$(dirname \"$(readlink -f \"$0\")\")/../opt/lazycoder/current\"\n"
                  "lib=\"$root/usr/lib/x86_64-linux-gnu\"\n"
                  "export LD_LIBRARY_PATH=\"$lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}\"\n"
                  "export QT_PLUGIN_PATH=\"$lib/qt6/plugins${QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}\"\n"
                  "exec \"$root/usr/bin/lazycoder-cli\" \"$@\"\n");
              wrapper.write(script);
              wrapper.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner
                                     | QFileDevice::ReadGroup | QFileDevice::ExeGroup
                                     | QFileDevice::ReadOther | QFileDevice::ExeOther);
              wrapper.commit();
            }
            updatedVersion_ = version;
            emit toast(QStringLiteral("LazyCode v%1 installed — restart to run the updated version").arg(version), false);
            emit stateChanged();
          });
  process->start(dpkgDeb, {QStringLiteral("-x"), packagePath, dest});
#else
  QFile::remove(packagePath);
#endif
}

// The previous process died mid-turn (the resume marker survived). Launch is
// always a new chat: never reopen or auto-continue a session (the old
// auto-resume hijacked the launch with another project's task). The
// interrupted task stays available through /resume, where it is marked.
void CliApp::recoverInterruptedTask()
{
  if (!agent_ || !store_ || !opts_.prompt.isEmpty()) return;
  QStringList titles;
  for (const QString &sessionId : agent_->pendingResumeSessionIds()) {
    const Session *session = store_->find(sessionId);
    if (!session) continue;
    // Only this workspace's tasks: an interrupted task in another project
    // must not leak into this one.
    const QString workspace = session->workspace.isEmpty()
        ? QString()
        : QDir(session->workspace).absolutePath();
    if (workspace != workspaceRoot_) continue;
    titles.append(session->title.isEmpty() ? QStringLiteral("(untitled)") : session->title);
  }
  if (titles.isEmpty()) return;
  noteSystem(QStringLiteral("Interrupted task available: %1 — /resume to open it, /retry to continue it.")
                 .arg(titles.join(QStringLiteral(", "))));
}

void CliApp::saveSettings()
{
  settings_.lastWorkspace = workspaceRoot_;
  settings_.save(paths::settingsFile());
}

// --------------------------------------------------------------- model routing

QString CliApp::endpointApiKey() const
{
  if (settings_.baseUrl.contains(QStringLiteral("chat.lazyconverter.space"))
      || settings_.baseUrl.contains(QStringLiteral("127.0.0.1:8787"))) {
    return SecretStore::get(QStringLiteral("websiteToken"), paths::secretsFile());
  }
  if (!apiKey_.trimmed().isEmpty()) return apiKey_.trimmed();
  if (settings_.baseUrl.contains(QStringLiteral("api.flyrouter.ai"))) {
    const QString key = defaultFlyRouterApiKey();
    if (!key.isEmpty()) return key;
  }
  return apiKey_;
}

bool CliApp::endpointReady() const
{
  if (!endpointApiKey().isEmpty()) return true;
  return settings_.baseUrl.contains(QStringLiteral("127.0.0.1"))
      || settings_.baseUrl.contains(QStringLiteral("localhost"));
}

namespace {

int contextLimitFor(const ModelCatalog *catalog, const QString &model)
{
  const QString bare = model.section(QLatin1Char('#'), 0, 0);
  if (catalog) {
    if (catalog->limits().contains(bare)) return catalog->limits().value(bare);
    const QString tail = bare.section(QLatin1Char('/'), -1);
    if (catalog->limits().contains(tail)) return catalog->limits().value(tail);
  }
  return contextLimitHintFromModelId(bare);
}

} // namespace

ModelConfig CliApp::modelConfig() const
{
  ModelConfig config;
  config.baseUrl = settings_.baseUrl;
  config.apiKey = endpointApiKey();
  config.model = settings_.model;
  config.providerHint = settings_.baseUrl.contains(QStringLiteral("anthropic"))
                            ? QStringLiteral("anthropic")
                            : QStringLiteral("openai");
  config.temperature = settings_.temperature;
  config.maxTokens = settings_.maxTokens;
  const QString &engine = settings_.agentEngine;
  const QString effective = engine == QStringLiteral("claude") ? settings_.claudeModel
      : engine == QStringLiteral("opencode") ? settings_.opencodeModel
      : engine == QStringLiteral("antigravity") ? settings_.antigravityModel
      : engine == QStringLiteral("cli") ? QString()
                                        : settings_.model;
  config.contextLimit = contextLimitFor(catalog_, effective);
  return config;
}

bool CliApp::ensureModelReady(QString *error) const
{
  const auto fail = [error](const QString &message) {
    if (error) *error = message;
    return false;
  };
  if (settings_.agentEngine == QStringLiteral("cli")) {
    if (!settings_.cliEngineCommand.trimmed().isEmpty()) return true;
    return fail(QStringLiteral("No CLI command configured (Settings → Engines in the desktop app)."));
  }
  if (settings_.agentEngine == QStringLiteral("claude") || settings_.agentEngine == QStringLiteral("opencode")
      || settings_.agentEngine == QStringLiteral("antigravity")) {
    const ExternalAgent::Kind kind = ExternalAgent::kindFromEngine(settings_.agentEngine);
    const QString path = settings_.agentEngine == QStringLiteral("claude") ? settings_.claudePath
        : settings_.agentEngine == QStringLiteral("opencode") ? settings_.opencodePath
                                                               : settings_.antigravityPath;
    if (!ExternalAgent::resolveExecutable(kind, path).isEmpty()) return true;
    if (settings_.agentEngine == QStringLiteral("opencode") && endpointReady()) return true;
    return fail(QStringLiteral("%1 CLI not found. Install it or set its path in Settings → Engines "
                               "(desktop app).")
                    .arg(ExternalAgent::label(kind)));
  }
  if (endpointReady()) return true;
  if (settings_.baseUrl.contains(QStringLiteral("chat.lazyconverter.space"))) {
    return fail(QStringLiteral("Not signed in to LazyCode. Run /login to sign in, or configure a "
                               "custom endpoint with --base-url/--api-key."));
  }
  return fail(QStringLiteral("No API key for %1. Set one with --api-key or in desktop Settings → Models.")
                  .arg(settings_.baseUrl));
}

QString CliApp::sessionModelDisplay(const Session &session) const
{
  const QString raw = session.model.trimmed();
  const QString display = houseDisplayForModel(raw);
  return display.isEmpty() ? raw : display;
}

QString CliApp::effectiveModelDisplay() const
{
  const QString &engine = settings_.agentEngine;
  const QString raw = engine == QStringLiteral("claude") ? settings_.claudeModel
      : engine == QStringLiteral("opencode") ? settings_.opencodeModel
      : engine == QStringLiteral("antigravity") ? settings_.antigravityModel
      : settings_.model;
  const QString display = houseDisplayForModel(raw);
  return display.isEmpty() ? raw : display;
}

QString CliApp::engineDisplay() const
{
  const QString &engine = settings_.agentEngine;
  if (engine == QStringLiteral("claude")) return QStringLiteral("Claude Agent");
  if (engine == QStringLiteral("opencode")) return QStringLiteral("OpenCode");
  if (engine == QStringLiteral("antigravity")) return QStringLiteral("Antigravity");
  if (engine == QStringLiteral("cli")) return QStringLiteral("CLI");
  if (settings_.baseUrl.contains(QStringLiteral("anthropic"))) return QStringLiteral("Anthropic");
  return QStringLiteral("Local endpoint");
}

QStringList CliApp::effortsForCurrent() const
{
  if (isHouseModel(settings_.agentEngine, settings_.opencodeModel)) {
    return cliEffortsFor(QStringLiteral("website"), houseDisplayForModel(settings_.opencodeModel),
                         catalog_->providerEfforts(), catalog_->endpointEfforts());
  }
  const QString engineId = settings_.agentEngine;
  const QString model = effectiveModelDisplay() == settings_.model && engineId == QStringLiteral("local")
                            ? settings_.model
                            : (engineId == QStringLiteral("claude") ? settings_.claudeModel
                               : engineId == QStringLiteral("opencode") ? settings_.opencodeModel
                               : engineId == QStringLiteral("antigravity") ? settings_.antigravityModel
                                                                           : settings_.model);
  return cliEffortsFor(engineId, model, catalog_->providerEfforts(), catalog_->endpointEfforts());
}

// ------------------------------------------------------------------- sessions

QString CliApp::mode() const
{
  if (const Session *session = activeSession()) return session->mode;
  return QStringLiteral("agent");
}

QVector<Session *> CliApp::workspaceSessions() const
{
  if (!store_) return {};
  QVector<Session *> out;
  for (Session *session : store_->orderedForWorkspace(workspaceRoot_)) {
    if (!session->archived) out.append(session);
  }
  return out;
}

QVector<SubagentRow> CliApp::activeSubagents() const
{
  QVector<SubagentRow> rows;
  if (!store_ || activeSessionId_.isEmpty()) return rows;
  QSet<QString> seenSessions;
  // 1. Swarm workers belonging to the active session.
  if (agent_ && agent_->swarm()) {
    SwarmManager *swarm = agent_->swarm();
    QString swarmId;
    if (const Session *active = activeSession()) {
      swarmId = active->extra.value(QStringLiteral("swarmId")).toString();
    }
    const SwarmSnapshot snap = swarm->snapshot(swarmId);
    for (const AgentSnapshot &agent : snap.agents) {
      // Only show agents belonging to this session's swarm/parent.
      const Session *child = !agent.sessionId.isEmpty() ? store_->find(agent.sessionId) : nullptr;
      const QString parentId = child ? child->extra.value(QStringLiteral("subagentParent")).toString() : QString();
      const QString rootId = child ? child->extra.value(QStringLiteral("swarmRoot")).toString() : QString();
      if (!swarmId.isEmpty()) {
        // Already filtered by swarmId.
      } else if (parentId != activeSessionId_ && rootId != activeSessionId_) {
        continue;
      }
      SubagentRow row;
      row.id = agent.id;
      row.sessionId = agent.sessionId;
      row.label = agent.label.isEmpty() ? agent.id : agent.label;
      row.role = agent.role;
      row.state = agentStateName(agent.state);
      row.action = agent.currentAction;
      row.tokens = agent.usage.total();
      row.elapsedMs = agent.elapsedMs;
      row.active = !agentStateIsTerminal(agent.state);
      row.isSwarm = true;
      if (!row.sessionId.isEmpty()) seenSessions.insert(row.sessionId);
      rows.append(row);
    }
  }
  // 2. Foreground/background `task` child sessions for this parent.
  for (const Session &candidate : store_->sessions()) {
    if (seenSessions.contains(candidate.id)) continue;
    if (candidate.extra.value(QStringLiteral("subagentParent")).toString() != activeSessionId_) continue;
    if (candidate.extra.contains(QStringLiteral("btwParent"))) continue;
    SubagentRow row;
    row.id = candidate.id;
    row.sessionId = candidate.id;
    row.label = candidate.title.isEmpty() ? QStringLiteral("Subagent") : candidate.title;
    row.role = candidate.extra.value(QStringLiteral("swarmRole")).toString(QStringLiteral("task"));
    const bool running = agent_ && agent_->isRunning(candidate.id);
    const bool failed = !candidate.messages.isEmpty() && !candidate.messages.last().error.isEmpty();
    QString state = candidate.extra.value(QStringLiteral("subagentStatus")).toString();
    if (running) state = QStringLiteral("running");
    else if (state.isEmpty()) state = failed ? QStringLiteral("failed") : QStringLiteral("completed");
    row.active = running;
    row.state = state;
    const QString doing = candidate.extra.value(QStringLiteral("subagentCurrentTool")).toString();
    if (!doing.isEmpty()) {
      row.action = doing;
    } else if (failed) {
      row.action = candidate.messages.last().error.simplified().left(80);
    } else {
      row.action = !candidate.messages.isEmpty()
          ? candidate.messages.last().content.simplified().left(80) : QString();
    }
    TokenUsage usage;
    for (const Message &message : candidate.messages) {
      if (message.isAssistant()) usage += tokenUsageFromJson(message.usage);
    }
    row.tokens = usage.total();
    row.elapsedMs = candidate.updatedAt > candidate.createdAt ? candidate.updatedAt - candidate.createdAt : 0;
    row.isSwarm = false;
    rows.append(row);
  }
  // Live agents first, then failed/waiting, then settled (T3 Code order).
  std::stable_sort(rows.begin(), rows.end(), [](const SubagentRow &a, const SubagentRow &b) {
    if (a.active != b.active) return a.active;
    const bool aFail = a.state == QStringLiteral("failed");
    const bool bFail = b.state == QStringLiteral("failed");
    if (aFail != bFail) return aFail;
    return false;
  });
  return rows;
}

bool CliApp::cancelSubagent(const QString &agentId)
{
  if (!agent_ || agentId.isEmpty()) return false;
  if (agent_->swarm() && !agent_->swarm()->childSessionIdForAgent(agentId).isEmpty()) {
    return agent_->swarm()->cancel(agentId);
  }
  if (agent_->isRunning(agentId)) {
    agent_->cancelSession(agentId);
    emit stateChanged();
    return true;
  }
  return false;
}

bool CliApp::isViewingSubagent() const
{
  return !subagentParentSessionId().isEmpty();
}

QString CliApp::subagentParentSessionId() const
{
  const Session *session = activeSession();
  if (!session) return {};
  return session->extra.value(QStringLiteral("subagentParent")).toString();
}

bool CliApp::returnToParentSession()
{
  const QString parent = subagentParentSessionId();
  if (parent.isEmpty()) return false;
  return openSession(parent);
}

bool CliApp::openSession(const QString &sessionId)
{
  Session *session = store_ ? store_->find(sessionId) : nullptr;
  if (!session) return false;
  if (sessionId != activeSessionId_) {
    closeBtw(); // side pane follows its parent
    pendingSkillName_.clear();
    pendingSkillBody_.clear();
  }
  activeSessionId_ = sessionId;
  if (!session->workspace.isEmpty() && isExistingDir(session->workspace)) {
    workspaceRoot_ = QDir(session->workspace).absolutePath();
    settings_.lastWorkspace = workspaceRoot_;
    saveSettings();
  }
  transcript_.seed(*session);
  if (session->extra.contains(QStringLiteral("resumePending"))) {
    // The previous process died mid-turn. Mark the tail continuable (a new
    // turn resets the stale engine session) and say how to pick it back up.
    if (!session->messages.isEmpty() && session->messages.last().isAssistant()) {
      session->messages.last().canContinue = true;
    }
    transcript_.appendSystem(
        QStringLiteral("This task was interrupted by an unexpected exit — /retry continues it, "
                       "or send a message to take it from here."));
  }
  emit sessionOpened(sessionId);
  emit transcriptChanged();
  emit pendingChanged();
  emit stateChanged();
  return true;
}

void CliApp::newSession()
{
  closeBtw(); // a side pane belongs to the previous task's context
  activeSessionId_.clear();
  pendingSkillName_.clear();
  pendingSkillBody_.clear();
  transcript_.clear();
  emit sessionOpened(QString());
  emit transcriptChanged();
  emit pendingChanged();
  emit stateChanged();
}

Transcript *CliApp::transcriptForSession(const QString &sessionId)
{
  if (sessionId.isEmpty()) return nullptr;
  if (sessionId == activeSessionId_) return &transcript_;
  if (!sideSessionId_.isEmpty() && sessionId == sideSessionId_) return &sideTranscript_;
  return nullptr;
}

QString CliApp::sideContextLabel() const
{
  const Session *parent = activeSession();
  if (!parent) return QString();
  return parent->title.isEmpty() ? QStringLiteral("Untitled task") : parent->title;
}

bool CliApp::sideIsRunning() const
{
  return !sideSessionId_.isEmpty() && agent_ && agent_->isRunning(sideSessionId_);
}

// Mirrors MainWindow::openBtwPane/btwContextFor: a hidden "ask" session
// linked to the active task, seeded with a snapshot of its recent turns.
void CliApp::openBtw(const QString &question)
{
  if (!store_) return;
  // /btw on the welcome screen: the side chat needs a parent task, so
  // start one exactly like a first message would.
  if (!activeSession()) ensureSessionForSubmit(QStringLiteral("Side question"));
  Session *parent = activeSession();
  if (!parent) return;
  Session *side = sideSession();
  if (!side) {
    // Reuse a persisted side session for this parent (survives restarts).
    for (Session &candidate : store_->sessions()) {
      if (candidate.extra.value(QStringLiteral("btwParent")).toString() == parent->id) {
        side = &candidate;
        break;
      }
    }
  }
  if (!side) {
    Session &created = store_->create(QStringLiteral("Side question"), parent->workspace,
                                      QStringLiteral("ask"), sessionModelDisplay(*parent));
    created.archived = true; // hidden from the session list
    created.extra[QStringLiteral("btwParent")] = parent->id;
    side = &created;
    store_->save();
  }
  sideSessionId_ = side->id;
  // Fresh parent snapshot on every open: side answers see current work.
  // Tool calls and results are most of an agentic task's context, so the
  // snapshot mirrors the compaction transcript (prose + reasoning + tools)
  // instead of only message prose.
  QString liveTail;
  if (activeSessionId_ == parent->id) {
    for (const TranscriptBlock &block : transcript_.blocks()) {
      if (!block.streaming || block.kind == TranscriptBlock::Kind::Tool) continue;
      liveTail = block.text; // the latest streaming block is the live tail
    }
  }
  side->extra[QStringLiteral("btwContext")] = btwContextSnapshot(parent->messages, liveTail);
  store_->saveSoon();
  sideTranscript_.clear();
  sideTranscript_.seed(*side);
  emit stateChanged();
  emit transcriptChanged();
  if (!question.trimmed().isEmpty()) submitSide(question);
}

void CliApp::closeBtw()
{
  if (sideSessionId_.isEmpty()) return;
  const QString closing = sideSessionId_;
  queues_.remove(closing);
  if (agent_ && (agent_->isRunning(closing) || agent_->isCompacting(closing))) {
    agent_->cancelSession(closing);
  }
  sideSessionId_.clear();
  sideTranscript_.clear();
  emit stateChanged();
  emit transcriptChanged();
}

bool CliApp::submitSide(const QString &content, const QJsonArray &attachments)
{
  if (sideSessionId_.isEmpty() || content.trimmed().isEmpty()) return false;
  Session *side = sideSession();
  if (!side) return false;
  if (agent_->isRunning(side->id)) {
    if (agent_->steer(side->id, content, attachments)) return true;
    queues_[side->id].append(Queued{content, side->mode, attachments});
    return true;
  }
  return startTurn(side->id, content, side->mode, attachments);
}

bool CliApp::continueLastSession()
{
  // Workspace-scoped only: falling back to "most recent session anywhere"
  // would reopen another project's task from here (the GUI can do that
  // because its session list is global; the CLI launches per project).
  const QVector<Session *> sessions = workspaceSessions();
  if (sessions.isEmpty()) return false;
  return openSession(sessions.first()->id);
}

Session *CliApp::ensureSessionForSubmit(const QString &content)
{
  if (Session *session = activeSession()) return session;
  Session &created = store_->create(titleFromText(content), workspaceRoot_, QStringLiteral("agent"),
                                    [&] {
                                      const QString display = effectiveModelDisplay();
                                      return display;
                                    }());
  for (const QString &evicted : store_->takeEvictedSessionIds()) {
    agent_->revokeBridgeSession(evicted);
    queues_.remove(evicted);
  }
  activeSessionId_ = created.id;
  emit sessionOpened(created.id);
  return &created;
}

bool CliApp::isRunning() const
{
  return agent_ && agent_->isRunning(activeSessionId_);
}

bool CliApp::isCompacting() const
{
  return agent_ && agent_->isCompacting(activeSessionId_);
}

qint64 CliApp::compactionElapsedMs() const
{
  const auto it = compactingSince_.constFind(activeSessionId_);
  return it == compactingSince_.constEnd() ? 0 : qMax<qint64>(0, nowMs() - it.value());
}

QString CliApp::runningRequestId() const
{
  return agent_ ? agent_->requestIdFor(activeSessionId_) : QString();
}

int CliApp::queuedCount() const
{
  const int waiters = agent_ ? agent_->compactionWaiterCount(activeSessionId_) : 0;
  return queues_.value(activeSessionId_).size() + waiters;
}

QVector<CliApp::QueuedMessage> CliApp::queuedMessages() const
{
  QVector<QueuedMessage> out;
  const QVector<Queued> items = queues_.value(activeSessionId_);
  out.reserve(items.size());
  for (const Queued &q : items) {
    out.append(QueuedMessage{q.content, q.mode, q.attachments});
  }
  return out;
}

bool CliApp::sendQueuedNow(int index)
{
  if (activeSessionId_.isEmpty()) return false;
  auto it = queues_.find(activeSessionId_);
  if (it == queues_.end() || index < 0 || index >= it->size()) return false;
  const Queued item = it->takeAt(index);
  if (it->isEmpty()) queues_.erase(it);
  if (agent_ && agent_->isRunning(activeSessionId_)) {
    if (agent_->steer(activeSessionId_, item.content, item.attachments)) {
      emit toast(QStringLiteral("Steering sent — picked up at the next step"));
      emit stateChanged();
      return true;
    }
    queues_[activeSessionId_].prepend(item);
    emit stateChanged();
    agent_->cancelSession(activeSessionId_);
    return true;
  }
  emit stateChanged();
  return startTurn(activeSessionId_, item.content, item.mode, item.attachments);
}

bool CliApp::takeQueued(int index, QueuedMessage *out)
{
  if (activeSessionId_.isEmpty()) return false;
  auto it = queues_.find(activeSessionId_);
  if (it == queues_.end() || index < 0 || index >= it->size()) return false;
  const Queued item = it->takeAt(index);
  if (it->isEmpty()) queues_.erase(it);
  if (out) *out = QueuedMessage{item.content, item.mode, item.attachments};
  emit stateChanged();
  return true;
}

QString CliApp::popQueuedForEditing()
{
  auto it = queues_.find(activeSessionId_);
  if (it == queues_.end()) return {};
  QStringList texts;
  for (int i = it->size() - 1; i >= 0; --i) {
    if (!it.value().at(i).attachments.isEmpty()) continue; // image would be lost
    texts.prepend(it.value().at(i).content);
    it.value().removeAt(i);
  }
  if (it->isEmpty()) queues_.erase(it);
  if (texts.isEmpty()) return {};
  emit stateChanged();
  return texts.join(QStringLiteral("\n\n"));
}

bool CliApp::removeQueued(int index)
{
  if (activeSessionId_.isEmpty()) return false;
  auto it = queues_.find(activeSessionId_);
  if (it == queues_.end() || index < 0 || index >= it->size()) return false;
  it->removeAt(index);
  if (it->isEmpty()) queues_.erase(it);
  emit stateChanged();
  return true;
}

// ---------------------------------------------------------------------- turns

bool CliApp::submit(const QString &contentIn, const QJsonArray &attachments)
{
  QString content = contentIn;
  if (!pendingSkillBody_.isEmpty()) {
    content = QStringLiteral("[Skill loaded: %1]\n\n%2\n\n---\n\n%3")
                  .arg(pendingSkillName_, pendingSkillBody_, content);
    pendingSkillName_.clear();
    pendingSkillBody_.clear();
  }
  if (content.trimmed().isEmpty() && attachments.isEmpty()) return false;
  QString error;
  if (!ensureModelReady(&error)) {
    emit toast(error, true);
    transcript_.appendError(error);
    emit transcriptChanged();
    return false;
  }
  Session *session = ensureSessionForSubmit(content);
  if (!session) return false;
  if (agent_->isRunning(session->id) || agent_->isCompacting(session->id)) {
    queues_[session->id].append(Queued{content, session->mode, attachments});
    emit stateChanged();
    return true;
  }
  if (auto it = queues_.find(session->id); it != queues_.end() && !it.value().isEmpty()) {
    it.value().append(Queued{content, session->mode, attachments});
    flushQueue(session->id);
    return true;
  }
  return startTurn(session->id, content, session->mode, attachments);
}

void CliApp::flushQueue(const QString &sessionId)
{
  auto it = queues_.find(sessionId);
  if (it == queues_.end() || it.value().isEmpty()) return;
  if (agent_->isRunning(sessionId)) return;
  const Queued next = it.value().takeFirst();
  if (it.value().isEmpty()) queues_.remove(sessionId);
  startTurn(sessionId, next.content, next.mode, next.attachments);
}

bool CliApp::startTurn(const QString &sessionId, const QString &content, const QString &mode,
                       const QJsonArray &attachments, bool retry)
{
  QString error;
  if (!ensureModelReady(&error)) {
    emit toast(error, true);
    return false;
  }
  AgentLoop::Request request;
  request.sessionId = sessionId;
  request.requestId = uuid();
  request.content = content;
  request.mode = mode;
  request.attachments = attachments;
  request.model = modelConfig();
  request.isRetry = retry;
  if (!agent_->start(request)) {
    emit toast(QStringLiteral("Could not start this task"), true);
    return false;
  }
  if (agent_->isCompacting(sessionId)) {
    emit toast(QStringLiteral("Compacting context — your message will send next"));
  }
  catalog_->refresh(settings_.baseUrl, endpointApiKey(), settings_.opencodePath,
                    settings_.antigravityPath);
  emit stateChanged();
  return true;
}

void CliApp::cancelActive()
{
  if (activeSessionId_.isEmpty()) return;
  agent_->cancelSession(activeSessionId_);
  emit toast(QStringLiteral("Stopping…"));
  emit stateChanged();
}

void CliApp::retryActive()
{
  Session *session = activeSession();
  if (!session || agent_->isRunning(session->id)) return;
  for (const QString &field : {QStringLiteral("claudeSessionId"), QStringLiteral("opencodeSessionId"),
                               QStringLiteral("antigravitySessionId"),
                               QStringLiteral("opencodeAcpSessionId"),
                               QStringLiteral("antigravityAcpSessionId")}) {
    session->extra.remove(field);
  }
  store_->save();
  startTurn(session->id, QString(), session->mode, QJsonArray(), true);
}

// T3 usage-limit recovery: remember the reset time from the provider error
// and offer "/resume-at-reset" (auto retry when the window rolls over) and
// "/snooze-until-reset" (drop the reminder) instead of a dead error line.
void CliApp::noteUsageLimit(const QString &sessionId, const QString &message)
{
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  const UsageLimitInfo info = parseUsageLimit(message, now);
  if (!info.limited) return;
  LimitRecovery &state = limitRecovery_[sessionId];
  state.resetAtMs = info.resetAtMs;
  state.autoResume = false;
  state.snoozed = false;
  QString hint = usageResetDescription(info.resetAtMs, now);
  if (info.resetAtMs > now) {
    hint += QStringLiteral(" · /resume-at-reset to continue automatically, /snooze-until-reset to dismiss");
  }
  if (Transcript *target = transcriptForSession(sessionId)) {
    target->appendSystem(QStringLiteral("Usage limit reached - %1").arg(hint));
    emit transcriptChanged();
  }
}

void CliApp::armLimitReset(const QString &sessionId, qint64 atMs)
{
  const qint64 delay = atMs - QDateTime::currentMSecsSinceEpoch();
  if (delay <= 0) {
    handleLimitReset(sessionId);
    return;
  }
  QTimer::singleShot(int(qMin<qint64>(delay, 24LL * 3600 * 1000)), this, [this, sessionId, atMs] {
    auto it = limitRecovery_.find(sessionId);
    if (it == limitRecovery_.end() || it->resetAtMs != atMs) return;
    if (QDateTime::currentMSecsSinceEpoch() < atMs) { // capped early
      armLimitReset(sessionId, atMs);
      return;
    }
    handleLimitReset(sessionId);
  });
}

void CliApp::handleLimitReset(const QString &sessionId)
{
  auto it = limitRecovery_.find(sessionId);
  if (it == limitRecovery_.end()) return;
  const bool resume = it->autoResume;
  it->snoozed = false;
  it->autoResume = false;
  if (!resume) return;
  if (sessionId == activeSessionId_) {
    noteSystem(QStringLiteral("Usage window reset - resuming the last turn."));
  }
  resumeLimitTurn(sessionId);
}

void CliApp::resumeLimitTurn(const QString &sessionId)
{
  Session *session = store_->find(sessionId);
  if (!session || agent_->isRunning(sessionId)) return;
  for (const QString &field : {QStringLiteral("claudeSessionId"), QStringLiteral("opencodeSessionId"),
                               QStringLiteral("antigravitySessionId"),
                               QStringLiteral("opencodeAcpSessionId"),
                               QStringLiteral("antigravityAcpSessionId")}) {
    session->extra.remove(field);
  }
  store_->save();
  startTurn(sessionId, QString(), session->mode, QJsonArray(), true);
}

qint64 CliApp::liveOutputTokens() const
{
  const QString requestId = agent_ ? agent_->requestIdFor(activeSessionId_) : QString();
  const auto it = live_.constFind(requestId);
  if (it == live_.constEnd()) return 0;
  // The provider's usage for this message is authoritative once a round has
  // reported it (it covers tool calls and reasoning, which never stream as
  // transcript text); the character estimate keeps the counter moving while
  // the model is still generating.
  qint64 usageTokens = 0;
  const QString messageId = requestMessage_.value(requestId);
  if (const Session *session = activeSession(); session && !messageId.isEmpty()) {
    for (const Message &message : session->messages) {
      if (message.id != messageId) continue;
      usageTokens = qint64(message.usage.value(QStringLiteral("outputTokens")).toDouble());
      break;
    }
  }
  return qMax(usageTokens, (it.value().outputChars + 2) / 4);
}

double CliApp::liveTokensPerSecond() const
{
  if (live_.isEmpty()) return 0.0;
  const QString requestId = agent_ ? agent_->requestIdFor(activeSessionId_) : QString();
  const auto it = live_.constFind(requestId);
  if (it == live_.constEnd()) return 0.0;
  // Generation-active time is the honest burst rate, but some engines stream
  // a whole round in one delta (or only report provider usage), leaving it
  // zero - fall back to the turn's wall clock so a speed always shows.
  const qint64 elapsedMs = qMax<qint64>(1, nowMs() - it.value().startedMs);
  if (it.value().generationMs >= 250) {
    // Only streamed text/reasoning counts here: they are the deltas that
    // produced generationMs (tool arguments arrive in one flush).
    const qint64 streamed = (it.value().streamedChars + 2) / 4;
    if (streamed <= 0) return 0.0;
    return double(streamed) / (double(it.value().generationMs) / 1000.0);
  }
  const qint64 tokens = liveOutputTokens();
  if (tokens <= 0) return 0.0;
  return double(tokens) / (double(elapsedMs) / 1000.0);
}

qint64 CliApp::turnElapsedMs() const
{
  const QString requestId = agent_ ? agent_->requestIdFor(activeSessionId_) : QString();
  const auto it = live_.constFind(requestId);
  return it == live_.constEnd() ? 0 : nowMs() - it.value().startedMs;
}

qint64 CliApp::sideElapsedMs() const
{
  const QString requestId =
      agent_ && !sideSessionId_.isEmpty() ? agent_->requestIdFor(sideSessionId_) : QString();
  const auto it = live_.constFind(requestId);
  return it == live_.constEnd() ? 0 : nowMs() - it.value().startedMs;
}

QJsonObject CliApp::sessionUsage(const Session &session) const
{
  QJsonObject total;
  for (const Message &message : session.messages) {
    if (!message.usage.isEmpty()) total = mergeUsage(total, message.usage);
  }
  return total;
}

// ------------------------------------------------------------------- mentions

MentionExpansion CliApp::expandMentions(const QString &content) const
{
  MentionExpansion out;
  out.content = content;
  QStringList found;
  // @path tokens at word boundaries (path chars exclude whitespace).
  int cursor = 0;
  while (cursor < content.size()) {
    const int at = content.indexOf(QLatin1Char('@'), cursor);
    if (at < 0) break;
    if (at > 0 && !content.at(at - 1).isSpace()) {
      cursor = at + 1;
      continue;
    }
    int end = at + 1;
    while (end < content.size() && !content.at(end).isSpace()) ++end;
    QString token = content.mid(at + 1, end - at - 1);
    while (!token.isEmpty() && QStringLiteral(".,;:!?)]}\"'>").contains(token.right(1))) {
      token.chop(1);
    }
    if (!token.isEmpty() && !found.contains(token)) found.append(token);
    cursor = end;
  }
  if (found.isEmpty()) return out;

  static const QMimeDatabase mimeDb;
  for (const QString &token : found) {
    const QString resolved = ToolRegistry::resolveInside(workspaceRoot_, token);
    const QFileInfo info(resolved.isEmpty() ? token : resolved);
    if (resolved.isEmpty() || !info.exists() || info.isDir()) {
      out.content += QStringLiteral("\n\n[@%1 — not found in the workspace]").arg(token);
      continue;
    }
    const QString path = info.absoluteFilePath();
    const QString name = info.fileName();
    const QString mime = mimeDb.mimeTypeForFile(path).name();
    if (mime.startsWith(QStringLiteral("image/"))) {
      QFile file(path);
      if (file.open(QIODevice::ReadOnly) && file.size() <= 8 * 1024 * 1024) {
        const QByteArray bytes = file.readAll();
        out.attachments.append(QJsonObject{
            {QStringLiteral("name"), name},
            {QStringLiteral("path"), path},
            {QStringLiteral("mime"), mime},
            {QStringLiteral("dataUrl"),
             QStringLiteral("data:%1;base64,%2").arg(mime, QString::fromLatin1(bytes.toBase64()))}});
        out.content += QStringLiteral("\n\n[Attached image: %1]").arg(name);
      } else {
        out.content += QStringLiteral("\n\n[Attached image: %1 — too large to send inline]").arg(name);
      }
      continue;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
      out.content += QStringLiteral("\n\n[@%1 — could not be read]").arg(token);
      continue;
    }
    QByteArray data = file.read(200 * 1024 + 1);
    const bool truncated = data.size() > 200 * 1024;
    if (truncated) data.resize(200 * 1024);
    if (!data.contains('\0')) {
      out.attachments.append(QJsonObject{{QStringLiteral("name"), name},
                                          {QStringLiteral("mime"), QStringLiteral("text/plain")},
                                          {QStringLiteral("text"), QString::fromUtf8(data)}});
      out.content += QStringLiteral("\n\n[Attached file: %1]\n```\n%2\n```")
                         .arg(name, QString::fromUtf8(data));
      if (truncated) {
        out.content +=
            QStringLiteral("\n[truncated at 200 KiB — read the rest of %1 with your file tools]").arg(path);
      }
    } else {
      out.content += QStringLiteral("\n\n[Attached binary file: %1 — not included]").arg(name);
    }
  }
  return out;
}

// ---------------------------------------------------------------- picker picks

void CliApp::selectProviderModel(const QString &provider, const QString &model)
{
  if (model.trimmed().isEmpty()) return;
  settings_.modelChosen = true;
  QString toastText;
  if (provider == QStringLiteral("website") || provider == QStringLiteral("flyrouter")) {
    const QString target = defaultFlyRouterModel();
    settings_.agentEngine = QStringLiteral("local");
    settings_.baseUrl = defaultFlyRouterBaseUrl();
    settings_.model = target;
    settings_.recentModels.removeAll(target);
    settings_.recentModels.prepend(target);
    while (settings_.recentModels.size() > 8) settings_.recentModels.removeLast();
    toastText = QStringLiteral("FlyRouter model: %1").arg(target);
  } else if (provider == QStringLiteral("claude")) {
    settings_.agentEngine = QStringLiteral("claude");
    settings_.claudeModel = model;
    toastText = QStringLiteral("Claude Agent: %1").arg(model);
    if (settings_.claudeApiKey.isEmpty()) {
      toastText += QStringLiteral(" — add an Anthropic API key in desktop Settings if the CLI asks for one");
    }
  } else if (provider == QStringLiteral("opencode")) {
    settings_.agentEngine = QStringLiteral("opencode");
    settings_.opencodeModel = model;
    toastText = QStringLiteral("OpenCode: %1").arg(model);
  } else if (provider == QStringLiteral("antigravity")) {
    settings_.agentEngine = QStringLiteral("antigravity");
    settings_.antigravityModel = model;
    toastText = QStringLiteral("Antigravity: %1").arg(model);
  } else {
    // Endpoint models run through the native local loop (for
    // non-house, non-Antigravity models).
    settings_.agentEngine = QStringLiteral("local");
    settings_.model = model;
    settings_.recentModels.removeAll(model);
    settings_.recentModels.prepend(model);
    while (settings_.recentModels.size() > 8) settings_.recentModels.removeLast();
    toastText = QStringLiteral("Endpoint model: %1").arg(model);
  }
  saveSettings();
  applyProxy(settings_);
  catalog_->refresh(settings_.baseUrl, endpointApiKey(), settings_.opencodePath,
                    settings_.antigravityPath);
  emit toast(toastText);
  emit stateChanged();
}

void CliApp::selectEffort(const QString &level)
{
  settings_.reasoningEffort = level.isEmpty() ? QStringLiteral("auto") : level;
  saveSettings();
  emit toast(QStringLiteral("Reasoning effort: %1").arg(settings_.reasoningEffort));
  emit stateChanged();
}

void CliApp::setMode(const QString &mode)
{
  Session *session = activeSession();
  if (!session) {
    emit toast(QStringLiteral("Open a task first (/new starts one)"), true);
    return;
  }
  session->mode = mode;
  store_->saveSoon();
  emit toast(QStringLiteral("Mode: %1").arg(mode == QStringLiteral("ask") ? QStringLiteral("Ask")
                                              : mode == QStringLiteral("plan") ? QStringLiteral("Plan")
                                                                               : QStringLiteral("Agent")));
  emit stateChanged();
}

void CliApp::setPermissions(bool read, bool write, bool commands)
{
  settings_.permissionRead = read;
  settings_.permissionWrite = write;
  settings_.permissionCommands = commands;
  saveSettings();
  emit stateChanged();
}

// ---------------------------------------------------------------------- pendings

const PendingApprovalUi &CliApp::pendingApproval() const
{
  return pendingFor(approvals_, activeSessionId_);
}
const PendingQuestionUi &CliApp::pendingQuestion() const
{
  return pendingFor(questions_, activeSessionId_);
}
const PendingPlanUi &CliApp::pendingPlan() const
{
  return pendingFor(plans_, activeSessionId_);
}
bool CliApp::hasPendingApproval() const
{
  return !pendingApproval().toolCallId.isEmpty();
}
bool CliApp::hasPendingQuestion() const
{
  return !pendingQuestion().toolCallId.isEmpty();
}
bool CliApp::hasPendingPlan() const
{
  return !pendingPlan().toolCallId.isEmpty();
}

void CliApp::answerApproval(AgentLoop::ApprovalDecision decision)
{
  const PendingApprovalUi pending = pendingApproval();
  if (pending.toolCallId.isEmpty()) return;
  approvals_.remove(pending.toolCallId);
  agent_->answerApproval(pending.toolCallId, decision);
  emit pendingChanged();
}

void CliApp::answerQuestion(const QJsonObject &answers, bool dismissed)
{
  const PendingQuestionUi pending = pendingQuestion();
  if (pending.toolCallId.isEmpty()) return;
  questions_.remove(pending.toolCallId);
  agent_->answerQuestion(pending.toolCallId, answers, dismissed);
  emit pendingChanged();
}

void CliApp::answerPlan(bool approved, const QString &feedback)
{
  const PendingPlanUi pending = pendingPlan();
  if (pending.toolCallId.isEmpty()) return;
  plans_.remove(pending.toolCallId);
  agent_->answerPlan(pending.toolCallId, approved, feedback);
  emit pendingChanged();
}

// ----------------------------------------------------------------------- sign-in

void CliApp::beginSignIn()
{
  if (hasWebsiteToken()) {
    emit toast(QStringLiteral("Already signed in to LazyCode"));
    return;
  }
  signIn_->start();
}

bool CliApp::completeSignInWithToken(const QString &token)
{
  const QString trimmed = token.trimmed();
  if (trimmed.isEmpty()) return false;
  cancelSignIn();
  SecretStore::put(QStringLiteral("websiteToken"), trimmed, paths::secretsFile());
  settings_.signedIn = true;
  applyWebsiteTokenIdentityCli(settings_, true);
  saveSettings();
  emit signedInChanged();
  emit toast(settings_.profileEmail.isEmpty()
                 ? QStringLiteral("Signed in to LazyCode")
                 : QStringLiteral("Signed in as %1").arg(settings_.profileEmail));
  return true;
}

void CliApp::noteSystem(const QString &text)
{
  transcript_.appendSystem(text);
  emit transcriptChanged();
}

bool CliApp::signInActive() const
{
  return signIn_ && signIn_->active();
}

QUrl CliApp::signInUrl() const
{
  return signIn_ ? signIn_->url() : QUrl();
}

bool CliApp::hasWebsiteToken() const
{
  return !SecretStore::get(QStringLiteral("websiteToken"), paths::secretsFile()).isEmpty();
}

void CliApp::signOut()
{
  cancelSignIn();
  SecretStore::put(QStringLiteral("websiteToken"), QString(), paths::secretsFile());
  settings_.signedIn = false;
  settings_.profileName.clear();
  settings_.profileEmail.clear();
  settings_.profilePhotoUrl.clear();
  saveSettings();
  emit signedInChanged();
  emit toast(QStringLiteral("Signed out of LazyCode (/login to sign in again)"));
}

// ------------------------------------------------------------------------ slash

QStringList CliApp::slashCommands()
{
  return {
      QStringLiteral("/help"), QStringLiteral("/model"), QStringLiteral("/effort"),
      QStringLiteral("/engine"), QStringLiteral("/mode"), QStringLiteral("/agent"),
      QStringLiteral("/ask"), QStringLiteral("/plan"), QStringLiteral("/new"),
      QStringLiteral("/clear"), QStringLiteral("/resume"), QStringLiteral("/continue"),
      QStringLiteral("/sessions"), QStringLiteral("/compact"), QStringLiteral("/uncompact"),
      QStringLiteral("/goal"), QStringLiteral("/diff"), QStringLiteral("/changes"),
      QStringLiteral("/status"), QStringLiteral("/cost"), QStringLiteral("/usage"),
      QStringLiteral("/tools"), QStringLiteral("/mcp"), QStringLiteral("/doctor"),
      QStringLiteral("/login"), QStringLiteral("/logout"), QStringLiteral("/permissions"),
      QStringLiteral("/theme"), QStringLiteral("/files"), QStringLiteral("/settings"),
      QStringLiteral("/review"), QStringLiteral("/retry"),
      QStringLiteral("/resume-at-reset"), QStringLiteral("/snooze-until-reset"),
      QStringLiteral("/pin"),
      QStringLiteral("/rename"), QStringLiteral("/skill"), QStringLiteral("/agents"),
      QStringLiteral("/tasks"), QStringLiteral("/swarm"), QStringLiteral("/subagents"), QStringLiteral("/back"),
      QStringLiteral("/exit"), QStringLiteral("/quit"), QStringLiteral("/btw"), QStringLiteral("/close"),
      QStringLiteral("/inbox"), QStringLiteral("/approvals"), QStringLiteral("/approve"),
      QStringLiteral("/deny"), QStringLiteral("/service"),
  };
}

TrailingSlashCommand CliApp::splitTrailingSlashCommand(const QString &text)
{
  TrailingSlashCommand out;
  const QString trimmed = text.trimmed();
  const int lastNl = trimmed.lastIndexOf(QLatin1Char('\n'));
  if (lastNl <= 0) return out; // empty or single-line (the leading-slash path owns it)

  const QStringList lines = trimmed.split(QLatin1Char('\n'));
  // A command-looking line inside an unclosed ``` fence is draft content.
  bool inFence = false;
  for (int i = 0; i + 1 < lines.size(); ++i) {
    if (lines.at(i).trimmed().startsWith(QStringLiteral("```"))) inFence = !inFence;
  }
  if (inFence) return out;

  const QString tail = lines.last().trimmed();
  if (!tail.startsWith(QLatin1Char('/'))) return out;
  int end = 0;
  while (end < tail.size() && !tail.at(end).isSpace()) ++end;
  const QString token = tail.left(end);

  QString command;
  for (const QString &known : slashCommands()) {
    if (known.compare(token, Qt::CaseInsensitive) == 0) {
      command = known;
      break;
    }
  }
  if (command.isEmpty() && token.startsWith(QStringLiteral("/skill:"), Qt::CaseInsensitive)
      && token.size() > 7) {
    command = QStringLiteral("/skill:") + token.mid(7);
  }
  if (command.isEmpty()) return out;

  out.found = true;
  out.body = trimmed.left(lastNl).trimmed();
  out.command = command;
  out.argument = tail.mid(end).trimmed();
  return out;
}

QString CliApp::slashCommandDescription(const QString &command)
{
  static const QHash<QString, QString> catalog{
      {QStringLiteral("/help"), QStringLiteral("Show commands and keys")},
      {QStringLiteral("/model"), QStringLiteral("Pick model")},
      {QStringLiteral("/effort"), QStringLiteral("Reasoning effort level")},
      {QStringLiteral("/engine"), QStringLiteral("Switch engine")},
      {QStringLiteral("/mode"), QStringLiteral("agent | ask | plan")},
      {QStringLiteral("/agent"), QStringLiteral("Agent mode")},
      {QStringLiteral("/ask"), QStringLiteral("Ask mode (no edits)")},
      {QStringLiteral("/plan"), QStringLiteral("Plan mode")},
      {QStringLiteral("/new"), QStringLiteral("Start a new task")},
      {QStringLiteral("/clear"), QStringLiteral("Start a new task")},
      {QStringLiteral("/resume"), QStringLiteral("Open a session")},
      {QStringLiteral("/continue"), QStringLiteral("Reopen the last session")},
      {QStringLiteral("/sessions"), QStringLiteral("List sessions in this workspace")},
      {QStringLiteral("/compact"), QStringLiteral("Compact this conversation")},
      {QStringLiteral("/uncompact"), QStringLiteral("Undo the last compaction")},
      {QStringLiteral("/goal"), QStringLiteral("Set or manage a goal")},
      {QStringLiteral("/diff"), QStringLiteral("Files changed in this task")},
      {QStringLiteral("/changes"), QStringLiteral("Files changed in this task")},
      {QStringLiteral("/status"), QStringLiteral("Engine, model, mode, context")},
      {QStringLiteral("/cost"), QStringLiteral("Session token totals")},
      {QStringLiteral("/usage"), QStringLiteral("Usage across LazyCode + CLIs (30d)")},
      {QStringLiteral("/tools"), QStringLiteral("Tool list (built-in + MCP)")},
      {QStringLiteral("/mcp"), QStringLiteral("MCP servers and their tools")},
      {QStringLiteral("/doctor"), QStringLiteral("Engine, endpoint, vault diagnostics")},
      {QStringLiteral("/login"), QStringLiteral("Sign in to LazyCode")},
      {QStringLiteral("/logout"), QStringLiteral("Sign out of LazyCode")},
      {QStringLiteral("/permissions"), QStringLiteral("Read/write/command permissions")},
      {QStringLiteral("/theme"), QStringLiteral("Toggle dark/light theme")},
      {QStringLiteral("/files"), QStringLiteral("List workspace files")},
      {QStringLiteral("/settings"), QStringLiteral("Print effective settings")},
      {QStringLiteral("/review"), QStringLiteral("Read-only review of git changes")},
      {QStringLiteral("/retry"), QStringLiteral("Retry the last turn")},
      {QStringLiteral("/resume-at-reset"), QStringLiteral("Auto-continue when the usage limit resets")},
      {QStringLiteral("/snooze-until-reset"), QStringLiteral("Dismiss the usage-limit reminder")},
      {QStringLiteral("/pin"), QStringLiteral("Pin/unpin this task")},
      {QStringLiteral("/rename"), QStringLiteral("Rename this task")},
      {QStringLiteral("/agents"), QStringLiteral("List agent definitions (built-in, user, project)")},
      {QStringLiteral("/tasks"), QStringLiteral("List/inspect running and finished child agents")},
      {QStringLiteral("/swarm"), QStringLiteral("Alias for /tasks")},
      {QStringLiteral("/subagents"), QStringLiteral("Alias for /tasks")},
      {QStringLiteral("/back"), QStringLiteral("Return to parent task from a subagent")},
      {QStringLiteral("/exit"), QStringLiteral("Leave LazyCode CLI")},
      {QStringLiteral("/quit"), QStringLiteral("Leave LazyCode CLI")},
      {QStringLiteral("/btw"), QStringLiteral("Side question in a split pane")},
      {QStringLiteral("/close"), QStringLiteral("Close the btw split pane")},
      {QStringLiteral("/inbox"), QStringLiteral("Background service Inbox (waiting and finished tasks)")},
      {QStringLiteral("/approvals"), QStringLiteral("Pending approvals from the background service")},
      {QStringLiteral("/approve"), QStringLiteral("Approve a pending service approval: /approve <id>")},
      {QStringLiteral("/deny"), QStringLiteral("Deny a pending service approval: /deny <id>")},
      {QStringLiteral("/service"), QStringLiteral("Queue a background task: /service <prompt>")},
  };
  if (catalog.contains(command)) return catalog.value(command);
  if (command.startsWith(QStringLiteral("/skill:"))) return QStringLiteral("Load a skill");
  return QString();
}

QString CliApp::slashHelpText()
{
  return QStringLiteral(
      "Commands:\n"
      "  /model [name]      Pick model (LazyCode / endpoint / Claude / OpenCode / Antigravity)\n"
      "  /effort [level]    Reasoning effort: auto minimal low medium high xhigh max\n"
      "  /engine <name>     local | claude | opencode | antigravity | cli (opens /model)\n"
      "  /mode <mode>       agent | ask | plan   (/agent /ask /plan switch directly)\n"
      "  /new, /clear       Start a new task\n"
      "  /resume [id]       Open a session (picker when omitted)\n"
      "  /continue          Reopen the last session in this workspace\n"
      "  /sessions          List sessions in this workspace\n"
      "  /compact           Compact this conversation (model summary + facts)\n"
      "  /uncompact         Undo the last compaction\n"
      "  /goal <text>       Set a goal the agent works toward (/goal clear|status)\n"
      "  /diff, /changes    Files changed in this task, with diffs\n"
      "  /status            Engine, model, mode, context and token usage\n"
      "  /cost              Session token totals\n"
      "  /usage             Usage across LazyCode + Claude/OpenCode/Antigravity (30d)\n"
      "  /tools             Tool list (built-in + MCP)\n"
      "  /mcp               MCP servers and their tools\n"
      "  /doctor            Engine paths, endpoint, vault and profile diagnostics\n"
      "  /login [paste]     Sign in to LazyCode (/login paste enters a token manually)\n"
      "  /logout            Sign out of LazyCode\n"
      "  /permissions       Read/write/command permission toggles\n"
      "  /theme             Toggle charcoal dark/light\n"
      "  /files             List workspace files (one level)\n"
      "  /settings          Print effective settings\n"
      "  /review [scope]    Read-only review of git changes (staged|branch|commit|worktree)\n"
      "  /retry             Retry the last turn (fresh engine sessions)\n"
      "  /resume-at-reset   Auto-continue the last turn when the usage limit resets\n"
      "  /snooze-until-reset  Dismiss the usage-limit reminder until reset\n"
      "  /pin               Pin/unpin this task\n"
      "  /rename <title>    Rename this task\n"
      "  /skill:<name> [text]  Load a skill (workspace/user SKILL.md) for this/next message\n"
      "  /inbox             Background service Inbox (lazycoderd)\n"
      "  /approvals         Pending approvals; /approve <id> or /deny <id> answers one\n"
      "  /service <prompt>  Queue a task in the background service\n"
      "  /help              This list\n"
      "  /exit, /quit       Leave LazyCode CLI\n"
      "\nKeys: Enter send · Shift+Enter newline · Ctrl+C stop/clear · Ctrl+R reasoning\n"
      "  Ctrl+O expand tool output · PgUp/PgDn scroll · Tab cycle mode (empty editor)\n"
      "  @path mentions attach workspace files (text inline, images as attachments)");
}

SlashOutcome CliApp::dispatchSlash(const QString &command, const QString &argument)
{
  SlashOutcome out;
  out.handled = true;
  const QString arg = argument.trimmed();

  if (command == QStringLiteral("/exit") || command == QStringLiteral("/quit")) {
    out.exitRequested = true;
    return out;
  }
  if (command == QStringLiteral("/help")) {
    out.showHelp = true;
    return out;
  }
  if (command == QStringLiteral("/model")) {
    if (arg.isEmpty()) {
      out.picker = SlashOutcome::Picker::Model;
      return out;
    }
    // /model <id>: route by engine prefix or current engine field.
    struct Route {
      QString prefix;
      QString provider;
    };
    const Route routes[] = {{QStringLiteral("website:"), QStringLiteral("website")},
                            {QStringLiteral("claude:"), QStringLiteral("claude")},
                            {QStringLiteral("opencode:"), QStringLiteral("opencode")},
                            {QStringLiteral("antigravity:"), QStringLiteral("antigravity")},
                            {QStringLiteral("local:"), QStringLiteral("local")}};
    for (const Route &route : routes) {
      if (arg.startsWith(route.prefix)) {
        selectProviderModel(route.provider, arg.mid(route.prefix.size()));
        return out;
      }
    }
    if (!houseUpstreamForDisplay(arg).isEmpty()) {
      selectProviderModel(QStringLiteral("website"), arg);
    } else if (arg.startsWith(QStringLiteral("claude-"))) {
      selectProviderModel(QStringLiteral("claude"), arg);
    } else if (settings_.agentEngine == QStringLiteral("local")) {
      selectProviderModel(QStringLiteral("local"), arg);
    } else {
      selectProviderModel(settings_.agentEngine, arg);
    }
    return out;
  }
  if (command == QStringLiteral("/effort")) {
    if (arg.isEmpty()) {
      out.picker = SlashOutcome::Picker::Effort;
      return out;
    }
    const QString level = arg.toLower();
    static const QStringList levels = {QStringLiteral("auto"), QStringLiteral("minimal"),
                                       QStringLiteral("low"), QStringLiteral("medium"),
                                       QStringLiteral("high"), QStringLiteral("xhigh"),
                                       QStringLiteral("max")};
    if (!levels.contains(level)) {
      emit toast(QStringLiteral("Effort levels: auto minimal low medium high xhigh max"), true);
      return out;
    }
    selectEffort(level);
    return out;
  }
  if (command == QStringLiteral("/engine")) {
    static const QStringList engines = {QStringLiteral("local"), QStringLiteral("claude"),
                                        QStringLiteral("opencode"), QStringLiteral("antigravity"),
                                        QStringLiteral("cli")};
    if (arg.isEmpty()) {
      out.picker = SlashOutcome::Picker::Model;
      return out;
    }
    const QString engine = arg.toLower();
    if (!engines.contains(engine)) {
      emit toast(QStringLiteral("Engines: local claude opencode antigravity cli"), true);
      return out;
    }
    settings_.agentEngine = engine;
    settings_.modelChosen = true;
    saveSettings();
    emit toast(QStringLiteral("Engine: %1 — %2").arg(engine).arg(engineDisplay()));
    out.picker = SlashOutcome::Picker::Model;
    emit stateChanged();
    return out;
  }
  if (command == QStringLiteral("/mode") || command == QStringLiteral("/agent")
      || command == QStringLiteral("/ask") || command == QStringLiteral("/plan")) {
    const QString mode = command == QStringLiteral("/mode") ? arg.toLower()
                                                             : command.mid(1);
    if (mode == QStringLiteral("agent") || mode == QStringLiteral("ask")
        || mode == QStringLiteral("plan")) {
      setMode(mode);
    } else {
      emit toast(QStringLiteral("Modes: agent ask plan"), true);
    }
    return out;
  }
  if (command == QStringLiteral("/new") || command == QStringLiteral("/clear")) {
    newSession();
    emit toast(QStringLiteral("New task — type a message to begin"));
    return out;
  }
  if (command == QStringLiteral("/resume")) {
    if (arg.isEmpty() || arg == QStringLiteral("picker")) {
      out.picker = SlashOutcome::Picker::Session;
      return out;
    }
    if (arg == QStringLiteral("last")) {
      if (!continueLastSession()) emit toast(QStringLiteral("No previous session in this workspace"), true);
      return out;
    }
    for (Session *session : workspaceSessions()) {
      if (session->id.startsWith(arg) || session->id == arg
          || session->title.contains(arg, Qt::CaseInsensitive)) {
        openSession(session->id);
        return out;
      }
    }
    if (Session *session = store_->find(arg)) {
      openSession(session->id);
      return out;
    }
    emit toast(QStringLiteral("No session matching: %1").arg(arg), true);
    return out;
  }
  if (command == QStringLiteral("/continue")) {
    if (!continueLastSession()) emit toast(QStringLiteral("No previous session in this workspace"), true);
    return out;
  }
  if (command == QStringLiteral("/sessions")) {
    out.picker = SlashOutcome::Picker::Session;
    return out;
  }
  if (command == QStringLiteral("/compact")) {
    if (!activeSession()) {
      emit toast(QStringLiteral("Open a task first"), true);
      return out;
    }
    compactNow();
    return out;
  }
  if (command == QStringLiteral("/uncompact")) {
    uncompactNow();
    return out;
  }
  if (command == QStringLiteral("/goal")) {
    Session *session = activeSession();
    if (!session) {
      emit toast(QStringLiteral("Open a task first"), true);
      return out;
    }
    if (arg.isEmpty() || arg == QStringLiteral("status")) {
      out.payloadText = session->hasGoal
          ? QStringLiteral("Goal (%1, round %2/%3): %4%5")
                .arg(session->goal.phase)
                .arg(session->goal.roundsStarted)
                .arg(session->goal.maxRounds)
                .arg(session->goal.objective)
                .arg(session->goal.completionSummary.isEmpty()
                         ? QString()
                         : QStringLiteral("\nSummary: %1").arg(session->goal.completionSummary))
          : QStringLiteral("No goal on this task. Set one with /goal <objective>.");
      return out;
    }
    if (arg == QStringLiteral("clear") || arg == QStringLiteral("off")) {
      store_->clearGoal(session->id);
      agent_->setGoalArmed(session->id, false);
      emit toast(QStringLiteral("Goal cleared"));
      emit stateChanged();
      return out;
    }
    const Goal goal = store_->setGoal(session->id, arg, settings_.maxGoalRounds);
    agent_->setGoalArmed(session->id, true);
    out.payloadText =
        QStringLiteral("Goal set (round limit %1): %2").arg(goal.maxRounds).arg(goal.objective);
    emit stateChanged();
    return out;
  }
  if (command == QStringLiteral("/diff") || command == QStringLiteral("/changes")) {
    out.payloadText = changesText();
    return out;
  }
  if (command == QStringLiteral("/status")) {
    out.payloadText = statusText();
    return out;
  }
  if (command == QStringLiteral("/cost")) {
    out.payloadText = costText();
    return out;
  }
  if (command == QStringLiteral("/usage")) {
    emit toast(QStringLiteral("Collecting usage (own + Claude/OpenCode/Antigravity)…"));
    requestUsage();
    return out;
  }
  if (command == QStringLiteral("/tools")) {
    out.payloadText = toolsText();
    return out;
  }
  if (command == QStringLiteral("/mcp")) {
    out.payloadText = mcpText();
    return out;
  }
  if (command == QStringLiteral("/doctor")) {
    out.payloadText = doctorText();
    return out;
  }
  if (command == QStringLiteral("/login")) {
    if (arg == QStringLiteral("paste")) {
      // Front-ends implement the hidden prompt; signal via payload marker.
      out.payloadText = QStringLiteral("\x01login-paste");
      return out;
    }
    beginSignIn();
    return out;
  }
  if (command == QStringLiteral("/logout")) {
    signOut();
    return out;
  }
  if (command == QStringLiteral("/permissions")) {
    out.picker = SlashOutcome::Picker::Permissions;
    return out;
  }
  if (command == QStringLiteral("/theme")) {
    const bool toLight = settings_.theme != QStringLiteral("quantum-light");
    settings_.theme = toLight ? QStringLiteral("quantum-light") : QStringLiteral("quantum-dark");
    saveSettings();
    emit toast(toLight ? QStringLiteral("Theme: charcoal light")
                       : QStringLiteral("Theme: charcoal dark"));
    emit stateChanged();
    return out;
  }
  if (command == QStringLiteral("/files")) {
    out.payloadText = filesText();
    return out;
  }
  if (command == QStringLiteral("/settings")) {
    out.payloadText = settingsText();
    return out;
  }
  if (command == QStringLiteral("/review")) {
    Session *session = activeSession();
    if (!session) {
      emit toast(QStringLiteral("Open a task first"), true);
      return out;
    }
    if (agent_->isRunning(session->id)) {
      emit toast(QStringLiteral("Stop the running response before starting a review."), true);
      return out;
    }
    const QString scopeWord = arg.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts)
                                  .value(0)
                                  .toLower();
    QString statCommand;
    QString diffCommand;
    QString scopeLabel;
    if (scopeWord == QStringLiteral("staged")) {
      scopeLabel = QStringLiteral("staged changes");
      statCommand = QStringLiteral("git diff --cached --stat");
      diffCommand = QStringLiteral("git diff --cached");
    } else if (scopeWord == QStringLiteral("branch")) {
      scopeLabel = QStringLiteral("branch changes");
      const QString base = QStringLiteral(
          "$(git merge-base HEAD @{upstream} 2>/dev/null || git merge-base HEAD origin/main 2>/dev/null "
          "|| git merge-base HEAD main)");
      statCommand = QStringLiteral("git diff %1 --stat").arg(base);
      diffCommand = QStringLiteral("git diff %1").arg(base);
    } else if (scopeWord == QStringLiteral("commit")) {
      scopeLabel = QStringLiteral("last commit");
      statCommand = QStringLiteral("git show --stat HEAD");
      diffCommand = QStringLiteral("git show HEAD");
    } else {
      scopeLabel = QStringLiteral("working tree changes");
      statCommand = QStringLiteral("git status --short && git diff --stat");
      diffCommand = QStringLiteral("git diff HEAD");
    }
    out.submitContent =
        QStringLiteral(
            "Review the %1 in this repository. Run these commands first:\n"
            "  %2\n"
            "  %3\n"
            "Report only high-confidence issues (bugs, security risks, data loss,\n"
            "broken behaviour) with file:line references, then a one-line summary.\n"
            "Do not modify any files.")
            .arg(scopeLabel, statCommand, diffCommand);
    out.submitMode = QStringLiteral("ask");
    return out;
  }
  if (command == QStringLiteral("/retry")) {
    retryActive();
    return out;
  }
  if (command == QStringLiteral("/resume-at-reset")) {
    auto it = limitRecovery_.find(activeSessionId_);
    if (it == limitRecovery_.end()) {
      emit toast(QStringLiteral("No usage limit to resume from"), true);
      return out;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (it->resetAtMs > 0 && it->resetAtMs <= now) {
      resumeLimitTurn(activeSessionId_);
      return out;
    }
    it->autoResume = !it->autoResume;
    if (it->autoResume) it->snoozed = false;
    emit toast(it->autoResume
                   ? QStringLiteral("Will resume at reset - %1").arg(usageResetDescription(it->resetAtMs, now))
                   : QStringLiteral("Auto-resume cancelled"));
    if (it->autoResume) armLimitReset(activeSessionId_, it->resetAtMs);
    return out;
  }
  if (command == QStringLiteral("/snooze-until-reset")) {
    auto it = limitRecovery_.find(activeSessionId_);
    if (it == limitRecovery_.end()) {
      emit toast(QStringLiteral("No usage limit to snooze"), true);
      return out;
    }
    it->snoozed = !it->snoozed;
    if (it->snoozed) it->autoResume = false;
    emit toast(it->snoozed ? QStringLiteral("Snoozed until reset")
                           : QStringLiteral("Usage-limit reminder restored"));
    return out;
  }
  if (command == QStringLiteral("/pin")) {
    Session *session = activeSession();
    if (!session) {
      emit toast(QStringLiteral("Open a task first"), true);
      return out;
    }
    session->pinned = !session->pinned;
    store_->saveSoon();
    emit toast(session->pinned ? QStringLiteral("Task pinned") : QStringLiteral("Task unpinned"));
    return out;
  }
  if (command == QStringLiteral("/rename")) {
    Session *session = activeSession();
    if (!session || arg.isEmpty()) {
      emit toast(QStringLiteral("Usage: /rename <title>"), true);
      return out;
    }
    session->title = arg.left(120);
    session->updatedAt = nowMs();
    store_->saveSoon();
    emit toast(QStringLiteral("Task renamed"));
    return out;
  }
  if (command.startsWith(QStringLiteral("/skill:")) || command == QStringLiteral("/skill")) {
    const QString name = command.startsWith(QStringLiteral("/skill:"))
                             ? command.mid(7)
                             : arg.section(QLatin1Char(' '), 0, 0);
    const QString skillArg = command.startsWith(QStringLiteral("/skill:")) ? arg
                               : arg.section(QLatin1Char(' '), 1).trimmed();
    const QVector<Skill> skills = discoverSkills(workspaceRoot_);
    const Skill *found = nullptr;
    for (const Skill &skill : skills) {
      if (skill.name.compare(name, Qt::CaseInsensitive) == 0) {
        found = &skill;
        break;
      }
    }
    if (!found) {
      const QStringList names = [&] {
        QStringList list;
        for (const Skill &skill : skills) list.append(skill.name);
        return list;
      }();
      emit toast(names.isEmpty() ? QStringLiteral("Unknown skill: %1 (no skills discovered)").arg(name)
                                 : QStringLiteral("Unknown skill: %1. Available: %2")
                                       .arg(name, names.join(QStringLiteral(", "))),
                 true);
      return out;
    }
    const QString body = loadSkillBody(*found);
    if (body.trimmed().isEmpty()) {
      emit toast(QStringLiteral("Skill %1 has no readable body").arg(found->name), true);
      return out;
    }
    if (!skillArg.isEmpty()) {
      out.submitContent = QStringLiteral("[Skill loaded: %1]\n\n%2\n\n---\n\n%3")
                              .arg(found->name, body, skillArg);
      return out;
    }
    // No argument: the front-end keeps the body as pending context and the
    // next submitted message is prefixed with it (CliApp has no composer
    // owner, so surface it through the payload and let the front-end hold
    // it — pendingSkillBody below is consumed by submit()).
    pendingSkillName_ = found->name;
    pendingSkillBody_ = body;
    emit toast(QStringLiteral("Skill loaded: %1 — type your message").arg(found->name));
    return out;
  }

  if (command == QStringLiteral("/agents")) {
    const RoleRegistry roles = agent_->agentDefinitions(workspaceRoot_);
    QStringList lines{QStringLiteral("Agent definitions (highest priority wins: session > project .lazycoder/agents > user ~/.lazycoder/agents > built-ins):")};
    for (const AgentRole &role : roles.roles()) {
      const QString tools = role.allowedTools.isEmpty()
          ? (role.canWrite ? QStringLiteral("all allowed tools") : QStringLiteral("inherited read-only tools"))
          : role.allowedTools.join(QStringLiteral(", "));
      lines.append(QStringLiteral("- %1: %2\n    tools: %3 · model: %4%5%6")
                       .arg(role.name, role.description, tools,
                            role.model.isEmpty() || role.model == QStringLiteral("inherit")
                                ? QStringLiteral("inherit") : role.model,
                            role.permissionMode.isEmpty() ? QString()
                                                          : QStringLiteral(" · mode: ") + role.permissionMode,
                            role.background ? QStringLiteral(" · background") : QString()));
    }
    for (const QString &warning : roles.warnings()) {
      lines.append(QStringLiteral("warning: %1").arg(warning));
    }
    out.handled = true;
    out.payloadText = lines.join(QLatin1Char('\n'));
    return out;
  }
  if (command == QStringLiteral("/tasks") || command == QStringLiteral("/swarm")
      || command == QStringLiteral("/subagents")) {
    out.picker = SlashOutcome::Picker::Agents;
    return out;
  }
  if (command == QStringLiteral("/back")) {
    if (!returnToParentSession()) emit toast(QStringLiteral("Not viewing a subagent transcript"));
    return out;
  }
  // ---- background service (lazycoderd) --------------------------------------
  if (command == QStringLiteral("/inbox") || command == QStringLiteral("/approvals") ||
      command == QStringLiteral("/approve") || command == QStringLiteral("/deny") ||
      command == QStringLiteral("/service")) {
    lazycoder::service::ServiceClient service;
    if (!service.connectToService(300)) {
      emit toast(QStringLiteral("lazycoderd is not running — start the background service first"),
                 true);
      return out;
    }
    bool ok = false;
    if (command == QStringLiteral("/inbox")) {
      const QJsonObject res = service.requestSync(QStringLiteral("inbox"), {}, 3000, &ok);
      if (!ok) {
        emit toast(QStringLiteral("Service did not answer"), true);
        return out;
      }
      QStringList lines;
      for (const QJsonValue &value : res.value(QStringLiteral("result")).toObject()
                                        .value(QStringLiteral("tasks")).toArray()) {
        const QJsonObject task = value.toObject();
        lines << QStringLiteral("#%1  %2  %3")
                     .arg(task.value(QStringLiteral("id")).toString().right(4),
                          task.value(QStringLiteral("status")).toString(),
                          task.value(QStringLiteral("title")).toString());
      }
      out.payloadText = lines.isEmpty() ? QStringLiteral("Inbox is empty.") : lines.join(QLatin1Char('\n'));
      return out;
    }
    if (command == QStringLiteral("/approvals")) {
      const QJsonObject res = service.requestSync(QStringLiteral("list_approvals"), {}, 3000, &ok);
      if (!ok) {
        emit toast(QStringLiteral("Service did not answer"), true);
        return out;
      }
      QStringList lines;
      for (const QJsonValue &value : res.value(QStringLiteral("result")).toObject()
                                        .value(QStringLiteral("approvals")).toArray()) {
        const QJsonObject approval = value.toObject();
        lines << QStringLiteral("%1  [%2] %3")
                     .arg(approval.value(QStringLiteral("id")).toString(),
                          approval.value(QStringLiteral("kind")).toString(),
                          approval.value(QStringLiteral("description")).toString());
      }
      out.payloadText = lines.isEmpty() ? QStringLiteral("No pending approvals.")
                                        : lines.join(QLatin1Char('\n'));
      return out;
    }
    if (command == QStringLiteral("/approve") || command == QStringLiteral("/deny")) {
      if (arg.isEmpty()) {
        emit toast(QStringLiteral("Usage: %1 <approval-id>").arg(command), true);
        return out;
      }
      const QJsonObject res = service.requestSync(
          QStringLiteral("answer_approval"),
          QJsonObject{{QStringLiteral("id"), arg},
                      {QStringLiteral("decision"),
                       command == QStringLiteral("/approve") ? QStringLiteral("approve")
                                                             : QStringLiteral("deny")},
                      {QStringLiteral("by"), QStringLiteral("cli")}},
          3000, &ok);
      if (!ok) {
        emit toast(res.value(QStringLiteral("error")).toString(QStringLiteral("Answer failed")), true);
        return out;
      }
      const QString status = res.value(QStringLiteral("result")).toObject()
                                 .value(QStringLiteral("approval")).toObject()
                                 .value(QStringLiteral("status")).toString();
      out.payloadText = command == QStringLiteral("/approve")
          ? QStringLiteral("Approved %1").arg(status.isEmpty() ? arg : status)
          : QStringLiteral("Denied %1").arg(status.isEmpty() ? arg : status);
      return out;
    }
    if (arg.isEmpty()) {
      emit toast(QStringLiteral("Usage: /service <prompt> — queue a background task"), true);
      return out;
    }
    const QJsonObject res = service.requestSync(
        QStringLiteral("run_task"),
        QJsonObject{{QStringLiteral("prompt"), arg},
                    {QStringLiteral("project"), workspaceRoot_},
                    {QStringLiteral("origin"), QStringLiteral("cli")},
                    {QStringLiteral("deliver"), QStringLiteral("inbox")}},
        5000, &ok);
    if (!ok) {
      emit toast(res.value(QStringLiteral("error")).toString(QStringLiteral("Could not queue task")),
                 true);
      return out;
    }
    const QJsonObject task = res.value(QStringLiteral("result")).toObject()
                                 .value(QStringLiteral("task")).toObject();
    out.payloadText = QStringLiteral("Queued background task #%1 — see /inbox")
                          .arg(task.value(QStringLiteral("id")).toString().right(4));
    return out;
  }
  emit toast(QStringLiteral("Unknown command: %1 — /help lists commands").arg(command), true);
  return out;
}

// --------------------------------------------------------------- payload texts

QString CliApp::doctorText() const
{
  QStringList lines;
  lines.append(QStringLiteral("LazyCode CLI diagnostics"));
  lines.append(QStringLiteral("  profile:   %1").arg(paths::userDataDir()));
  lines.append(QStringLiteral("  settings:  %1").arg(paths::settingsFile()));
  lines.append(QStringLiteral("  secrets:   %1 (vault %2)")
                   .arg(paths::secretsFile(),
                        SecretStore::vaultExists(paths::secretsFile()) ? QStringLiteral("present")
                                                                        : QStringLiteral("absent")));
  lines.append(QStringLiteral("  workspace: %1").arg(workspaceRoot_));
  lines.append(QStringLiteral("  engine:    %1 (%2)")
                   .arg(settings_.agentEngine, engineDisplay()));
  const auto engineLine = [&lines](const QString &label, ExternalAgent::Kind kind,
                                   const QString &configured) {
    const QString exe = ExternalAgent::resolveExecutable(kind, configured);
    lines.append(QStringLiteral("  %1 %2")
                     .arg(label.leftJustified(11),
                          exe.isEmpty() ? QStringLiteral("not found") : exe));
  };
  engineLine(QStringLiteral("claude"), ExternalAgent::Claude, settings_.claudePath);
  engineLine(QStringLiteral("opencode"), ExternalAgent::OpenCode, settings_.opencodePath);
  engineLine(QStringLiteral("antigravity"), ExternalAgent::Antigravity, settings_.antigravityPath);
  lines.append(QStringLiteral("  cli cmd:   %1")
                   .arg(settings_.cliEngineCommand.isEmpty() ? QStringLiteral("(not configured)")
                                                             : settings_.cliEngineCommand));
  lines.append(QStringLiteral("  endpoint:  %1 (%2)")
                   .arg(settings_.baseUrl, endpointReady() ? QStringLiteral("key present")
                                                           : QStringLiteral("no key — /login or --api-key")));
  lines.append(QStringLiteral("  model:     %1").arg(effectiveModelDisplay()));
  lines.append(QStringLiteral("  effort:    %1").arg(settings_.reasoningEffort));
  lines.append(QStringLiteral("  signed in: %1")
                   .arg(settings_.signedIn && hasWebsiteToken()
                            ? (settings_.profileEmail.isEmpty() ? QStringLiteral("LazyCode") : settings_.profileEmail)
                            : QStringLiteral("no")));
  lines.append(QStringLiteral("  sessions:  %1 total, %2 in this workspace")
                   .arg(store_ ? store_->sessions().size() : 0)
                   .arg(workspaceSessions().size()));
  lines.append(QStringLiteral("  mcp:       %1 server(s) in settings").arg(settings_.mcpServers.size()));
  lines.append(QStringLiteral("  acp host:  %1").arg(settings_.acpHost ? QStringLiteral("on") : QStringLiteral("off")));
  lines.append(QStringLiteral("  sandbox:   %1").arg(settings_.sandbox ? QStringLiteral("on") : QStringLiteral("off")));
  return lines.join(QLatin1Char('\n'));
}

QString CliApp::settingsText() const
{
  const QStringList lines = {
      QStringLiteral("Effective settings (shared with the desktop app)"),
      QStringLiteral("  theme:      %1").arg(settings_.theme),
      QStringLiteral("  engine:     %1").arg(settings_.agentEngine),
      QStringLiteral("  endpoint:   %1").arg(settings_.baseUrl),
      QStringLiteral("  model:      %1").arg(settings_.model),
      QStringLiteral("  claude:     %1").arg(settings_.claudeModel),
      QStringLiteral("  opencode:   %1").arg(settings_.opencodeModel),
      QStringLiteral("  antigravity:%1").arg(settings_.antigravityModel),
      QStringLiteral("  effort:     %1").arg(settings_.reasoningEffort),
      QStringLiteral("  temp/max:   %1 / %2").arg(settings_.temperature).arg(settings_.maxTokens),
      QStringLiteral("  tools:      %1 (%2)")
          .arg(settings_.enableTools ? QStringLiteral("on") : QStringLiteral("off"),
               settings_.tools.isEmpty() ? QStringLiteral("all") : settings_.tools.join(QStringLiteral(", "))),
      QStringLiteral("  permissions: read=%1 write=%2 commands=%3")
          .arg(settings_.permissionRead ? QStringLiteral("on") : QStringLiteral("off"),
               settings_.permissionWrite ? QStringLiteral("on") : QStringLiteral("off"),
               settings_.permissionCommands ? QStringLiteral("on") : QStringLiteral("off")),
      QStringLiteral("  subagents:  %1 (depth %2, max %3)")
          .arg(settings_.subagents ? QStringLiteral("on") : QStringLiteral("off"))
          .arg(settings_.subagentDepth)
          .arg(settings_.maxLiveSubagents),
      QStringLiteral("  swarm:      %1 (concurrent %2, depth %3, budget %4k)")
          .arg(settings_.swarmEnabled ? QStringLiteral("on") : QStringLiteral("off"))
          .arg(settings_.swarmMaxConcurrent)
          .arg(settings_.swarmMaxDepth)
          .arg(settings_.swarmTokenBudget / 1000),
      QStringLiteral("  max rounds: %1 tool, %2 goal").arg(settings_.maxToolRounds).arg(settings_.maxGoalRounds),
      QStringLiteral("  send key:   %1").arg(settings_.sendKey),
      QStringLiteral("  proxy:      %1 %2").arg(settings_.proxyMode, settings_.proxyUrl),
      QStringLiteral("  files:      settings=%1\n              secrets=%2\n              sessions=%3")
          .arg(paths::settingsFile())
          .arg(paths::secretsFile())
          .arg(paths::conversationsFile()),
  };
  return lines.join(QLatin1Char('\n'));
}

QString CliApp::statusText() const
{
  const Session *session = activeSession();
  QStringList lines;
  lines.append(session ? QStringLiteral("Task: %1").arg(session->title)
                       : QStringLiteral("No open task (/new or type to start one)"));
  lines.append(QStringLiteral("Engine: %1 · Model: %2 · Effort: %3 · Mode: %4")
                   .arg(engineDisplay(), effectiveModelDisplay(), settings_.reasoningEffort, mode()));
  lines.append(QStringLiteral("Workspace: %1").arg(workspaceRoot_));
  if (session) {
    const QJsonObject usage = sessionUsage(*session);
    lines.append(QStringLiteral("Messages: %1 · Changes: %2 · Tokens: %3 in / %4 out")
                     .arg(session->messages.size())
                     .arg(session->changes.size())
                     .arg(formatTokens(qint64(usage.value(QStringLiteral("inputTokens")).toDouble())))
                     .arg(formatTokens(qint64(usage.value(QStringLiteral("outputTokens")).toDouble()))));
    const AgentLoop::ContextBreakdown breakdown = agent_->contextBreakdown(*session);
    const ModelConfig cfg = modelConfig();
    const int limit = cfg.contextLimit;
    // Accurate occupancy only (engine prompt or a plausible provider prompt);
    // the breakdown below stays explicitly an estimate.
    const int exact = contextPromptTokens(session->messages, limit);
    const QString usedText = exact > 0 ? formatTokens(exact) : QStringLiteral("unknown");
    lines.append(limit > 0
                     ? QStringLiteral("Context: %1 / %2 tokens (est. system %3 · tools %4 · messages %5)")
                           .arg(usedText, formatTokens(limit), formatTokens(breakdown.system),
                                formatTokens(breakdown.tools), formatTokens(breakdown.messages))
                     : QStringLiteral("Context: %1 tokens (window unknown)").arg(usedText));
    if (session->hasGoal) {
      lines.append(QStringLiteral("Goal: %1 — %2 (round %3/%4)")
                       .arg(session->goal.phase, session->goal.objective)
                       .arg(session->goal.roundsStarted)
                       .arg(session->goal.maxRounds));
    }
  }
  lines.append(QStringLiteral("Running: %1 · Queued: %2")
                   .arg(isRunning() ? QStringLiteral("yes") : QStringLiteral("no"))
                   .arg(queuedCount()));
  return lines.join(QLatin1Char('\n'));
}

QString CliApp::costText() const
{
  const Session *session = activeSession();
  if (!session) return QStringLiteral("No open task.");
  const QJsonObject usage = sessionUsage(*session);
  const auto num = [&usage](const QString &key) {
    return formatExactTokens(qint64(usage.value(key).toDouble()));
  };
  return QStringLiteral("Session usage\n"
                        "  input:            %1\n"
                        "  cache read:       %2\n"
                        "  cache write:      %3\n"
                        "  output:           %4\n"
                        "  reasoning:        %5\n"
                        "  total:            %6\n"
                        "  cost:             $%7")
      .arg(num(QStringLiteral("inputTokens")), num(QStringLiteral("cacheReadTokens")),
           num(QStringLiteral("cacheWriteTokens")), num(QStringLiteral("outputTokens")),
           num(QStringLiteral("reasoningTokens")), num(QStringLiteral("totalTokens")),
           QString::number(usage.value(QStringLiteral("costUsd")).toDouble(), 'f', 4));
}

QString CliApp::toolsText() const
{
  QStringList lines;
  lines.append(QStringLiteral("Built-in tools (%1):").arg(ToolRegistry::schemas().size()));
  for (const ToolSchema &schema : ToolRegistry::schemas()) {
    lines.append(QStringLiteral("  %1  %2")
                     .arg(schema.name.leftJustified(18), schema.description.left(72)));
  }
  const QVector<McpTool> mcpTools = mcp_ ? mcp_->tools() : QVector<McpTool>();
  lines.append(QStringLiteral("MCP tools (%1):").arg(mcpTools.size()));
  for (const McpTool &tool : mcpTools) {
    lines.append(QStringLiteral("  %1  %2")
                     .arg(tool.qualifiedName().leftJustified(28), tool.description.left(60)));
  }
  if (mcpTools.isEmpty()) lines.append(QStringLiteral("  (none loaded — configure MCP servers in desktop Settings)"));
  return lines.join(QLatin1Char('\n'));
}

QString CliApp::mcpText() const
{
  QStringList lines;
  if (settings_.mcpServers.isEmpty()) {
    lines.append(QStringLiteral("No MCP servers configured. Add them in the desktop app's "
                                "Settings → MCP servers (shared profile)."));
    return lines.join(QLatin1Char('\n'));
  }
  const QVector<McpTool> tools = mcp_ ? mcp_->tools() : QVector<McpTool>();
  for (auto it = settings_.mcpServers.constBegin(); it != settings_.mcpServers.constEnd(); ++it) {
    int count = 0;
    for (const McpTool &tool : tools) {
      if (tool.server == it.key()) ++count;
    }
    const QString command = it.value().toObject().value(QStringLiteral("command")).toString();
    lines.append(QStringLiteral("%1: %2 — %3 tool(s)%4")
                     .arg(it.key(), command.isEmpty() ? QStringLiteral("(no command)") : command)
                     .arg(count)
                     .arg(count == 0 ? QStringLiteral(" (not loaded yet?)") : QString()));
  }
  return lines.join(QLatin1Char('\n'));
}

QString CliApp::changesText() const
{
  const Session *session = activeSession();
  if (!session || session->changes.isEmpty()) return QStringLiteral("No file changes recorded in this task yet.");
  QStringList lines;
  for (const Change &change : session->changes) {
    lines.append(QStringLiteral("%1%2").arg(change.reverted ? QStringLiteral("(reverted) ") : QString(),
                                       change.path));
  }
  lines.append(QString());
  lines.append(QStringLiteral("Use the desktop app's Environment panel or `git diff` for full diffs."));
  return lines.join(QLatin1Char('\n'));
}

QString CliApp::filesText() const
{
  WorkspaceService workspace;
  workspace.setRoot(workspaceRoot_);
  const QStringList entries = workspace.tree(QString(), 200);
  if (entries.isEmpty()) return QStringLiteral("(empty workspace)");
  return QStringLiteral("%1 (one level)\n%2").arg(workspaceRoot_, entries.join(QLatin1Char('\n')));
}

QJsonArray CliApp::todos() const
{
  const Session *session = activeSession();
  if (!session) return {};
  return session->extra.value(QStringLiteral("todos")).toArray();
}

bool CliApp::compactNow()
{
  Session *session = activeSession();
  if (!session || agent_->isRunning(session->id) || agent_->isCompacting(session->id)) return false;
  const QString targetId = session->id;
  QPointer<CliApp> self(this);
  agent_->compactSession(targetId, modelConfig(), false,
                         [self, targetId](bool compacted, int removed, bool summarized) {
    if (!self || !compacted || self->activeSessionId_ != targetId) return;
    if (const Session *current = self->activeSession()) self->transcript_.seed(*current);
    emit self->transcriptChanged();
    Q_UNUSED(summarized);
    Q_UNUSED(removed);
  });
  return true;
}

bool CliApp::uncompactNow()
{
  Session *session = activeSession();
  if (!session) {
    emit toast(QStringLiteral("Open a task first"), true);
    return false;
  }
  const int restored = agent_->restoreLastCompaction(session->id);
  if (restored > 0) {
    transcript_.seed(*activeSession());
    emit transcriptChanged();
  }
  emit toast(restored > 0 ? QStringLiteral("Compaction undone — %1 earlier messages restored").arg(restored)
                          : QStringLiteral("Nothing to restore: no compaction archive for this task"),
             restored == 0);
  return restored > 0;
}

// ------------------------------------------------------------------------ usage

void CliApp::requestUsage()
{
  if (!usageWatcher_ || usageWatcher_->isRunning()) return;
  UsageService service(store_);
  const UsageService::OwnSnapshot own = service.snapshotOwn(30);
  auto *watcher = usageWatcher_;
  // computeSummary() only reads own + external transcripts/stats; never touch store_ off-thread.
  QFuture<UsageSummary> future = QtConcurrent::run([own, days = 30]() {
    UsageService worker(nullptr);
    return worker.computeSummary(days, own);
  });
  watcher->setFuture(future);
}

void CliApp::onUsageFinished()
{
  const UsageSummary summary = usageWatcher_->future().result();
  QStringList lines;
  lines.append(QStringLiteral("Usage — last %1 days: %2 tokens (in %3 · out %4 · cache read %5)")
                   .arg(summary.days)
                   .arg(formatTokens(summary.totals.tokens),
                        formatTokens(summary.totals.input), formatTokens(summary.totals.output),
                        formatTokens(summary.totals.cacheRead)));
  int shown = 0;
  for (const UsageModelRow &row : summary.models) {
    if (++shown > 12) break;
    lines.append(QStringLiteral("  %1  %2 tokens (%3%)")
                     .arg(QStringLiteral("%1 / %2").arg(row.provider, row.model).leftJustified(44),
                          formatTokens(row.tokens), QString::number(qRound(row.share * 100.0))));
  }
  emit usageReady(lines.join(QLatin1Char('\n')));
}

QString CliApp::titleFrom(const QString &content) const
{
  return titleFromText(content);
}

} // namespace lazycoder
