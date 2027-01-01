#include "core/settings.h"

#include "core/theme.h"

#include "core/logger.h"
#include "core/paths.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QNetworkProxy>
#include <QNetworkProxyFactory>
#include <QCryptographicHash>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QScopedPointer>
#include <QSet>
#include <QUuid>
#include <QUrl>
#include <QStandardPaths>
#include "agent/mcpauth.h"
#include "agent/skills.h"

#include <cmath>

namespace lazycoder {

namespace {
QString str(const QJsonObject &obj, const char *key, const QString &fallback)
{
  const QJsonValue value = obj.value(QLatin1String(key));
  return value.isString() ? value.toString() : fallback;
}
bool boolean(const QJsonObject &obj, const char *key, bool fallback)
{
  const QJsonValue value = obj.value(QLatin1String(key));
  return value.isBool() ? value.toBool() : fallback;
}
int integer(const QJsonObject &obj, const char *key, int fallback)
{
  const QJsonValue value = obj.value(QLatin1String(key));
  return value.isDouble() ? value.toInt() : fallback;
}
double number(const QJsonObject &obj, const char *key, double fallback)
{
  const QJsonValue value = obj.value(QLatin1String(key));
  return value.isDouble() ? value.toDouble() : fallback;
}
QJsonArray stringArray(const QJsonObject &obj, const char *key)
{
  const QJsonValue value = obj.value(QLatin1String(key));
  return value.isArray() ? value.toArray() : QJsonArray();
}
} // namespace

AppSettings::AppSettings() = default;

AppSettings AppSettings::load(const QString &file)
{
  AppSettings settings;
  QFile handle(file);
  if (!handle.open(QIODevice::ReadOnly)) return settings;
  const QJsonDocument doc = QJsonDocument::fromJson(handle.readAll());
  if (!doc.isObject()) return settings;
  const QJsonObject raw = doc.object();

  settings.theme = str(raw, "theme", settings.theme);
  settings.fontSize = integer(raw, "fontSize", settings.fontSize);
  settings.uiDensity = str(raw, "uiDensity", settings.uiDensity);
  settings.timelineDetail = str(raw, "timelineDetail", settings.timelineDetail);
  settings.animations = boolean(raw, "animations", settings.animations);
  settings.language = str(raw, "language", settings.language);
  settings.backgroundImage = str(raw, "backgroundImage", settings.backgroundImage);
  settings.backgroundDim = integer(raw, "backgroundDim", settings.backgroundDim);
  settings.backgroundBlur = integer(raw, "backgroundBlur", settings.backgroundBlur);
  settings.backgroundFocused = boolean(raw, "backgroundFocused", settings.backgroundFocused);
  settings.customBackground = str(raw, "customBackground", settings.customBackground);
  settings.backgroundImageModel = str(raw, "backgroundImageModel", settings.backgroundImageModel);
  settings.backgroundImageBaseUrl = str(raw, "backgroundImageBaseUrl", settings.backgroundImageBaseUrl);
  settings.backgroundImagePrompt = str(raw, "backgroundImagePrompt", settings.backgroundImagePrompt);
  settings.baseUrl = str(raw, "baseUrl", settings.baseUrl);
  // Default endpoint is FlyRouter (OpenAI-compatible) with the free unlimited
  // deepseek-v4.1-flash-1214-free model. Migrate old untouched defaults only;
  // customized endpoints are preserved.
  if (settings.baseUrl == QStringLiteral("https://api.openai.com/v1")
      || settings.baseUrl == QStringLiteral("https://api.openai.com/v1/")
      || settings.baseUrl == QStringLiteral("https://chat.lazyconverter.space/v1")
      || settings.baseUrl == QStringLiteral("https://chat.lazyconverter.space/v1/")) {
    settings.baseUrl = QStringLiteral("https://api.flyrouter.ai/v1");
  }
  settings.model = str(raw, "model", settings.model);
  if (settings.model == QStringLiteral("gpt-4o-mini")
      || settings.model == QStringLiteral("opencode/muse-ember-1.1-free")
      || settings.model == QStringLiteral("opencode/subq-savant-1.4-free")
      || settings.model == QStringLiteral("muse-ember-1.1-free")
      || settings.model == QStringLiteral("subq-savant-1.4-free")) {
    settings.model = QStringLiteral("deepseek-v4.1-flash-1214-free");
  }
  settings.proxyMode = str(raw, "proxyMode", settings.proxyMode);
  settings.proxyUrl = str(raw, "proxyUrl", settings.proxyUrl);
  settings.proxyBypass = str(raw, "proxyBypass", settings.proxyBypass);
  settings.proxyUser = str(raw, "proxyUser", settings.proxyUser);
  settings.temperature = number(raw, "temperature", settings.temperature);
  settings.maxTokens = integer(raw, "maxTokens", settings.maxTokens);
  settings.systemPrompt = str(raw, "systemPrompt", settings.systemPrompt);
  settings.workspaceInstructions = boolean(raw, "workspaceInstructions", settings.workspaceInstructions);
  settings.readBeforeEdit = boolean(raw, "readBeforeEdit", settings.readBeforeEdit);
  settings.memoryBank = boolean(raw, "memoryBank", settings.memoryBank);
  settings.memoryPaused = boolean(raw, "memoryPaused", settings.memoryPaused);
  settings.memoryDisabledProjects.clear();
  for (const QJsonValue &value : raw.value(QStringLiteral("memoryDisabledProjects")).toArray()) {
    const QString path = value.toString().trimmed();
    if (!path.isEmpty()) settings.memoryDisabledProjects.append(QDir::cleanPath(path));
  }
  settings.commandRules = raw.value(QStringLiteral("commandRules")).toArray();
  settings.formatCommands = raw.value(QStringLiteral("formatCommands")).toObject();
  settings.diagnoseCommands.clear();
  for (const QJsonValue &value : raw.value(QStringLiteral("diagnoseCommands")).toArray()) {
    settings.diagnoseCommands.append(value.toString());
  }
  settings.reasoningEffort = str(raw, "reasoningEffort", settings.reasoningEffort);
  for (const QJsonValue &value : stringArray(raw, "recentModels")) {
    if (value.isString()) settings.recentModels << value.toString();
  }
  settings.favoriteModels.clear();
  for (const QJsonValue &value : stringArray(raw, "favoriteModels")) {
    if (value.isString()) settings.favoriteModels << value.toString();
  }
  settings.enableTools = boolean(raw, "enableTools", settings.enableTools);
  {
    const QJsonArray toolNames = raw.value(QStringLiteral("tools")).toArray();
    settings.tools.clear();
    for (const QJsonValue &value : toolNames) {
      if (value.isString()) settings.tools.append(value.toString());
    }
  }
  settings.sandbox = boolean(raw, "sandbox", settings.sandbox);
  for (const QJsonValue &value : stringArray(raw, "sandboxMasks")) {
    if (value.isString()) settings.sandboxMasks << value.toString();
  }
  settings.subagents = boolean(raw, "subagents", settings.subagents);
  settings.subagentDepth = integer(raw, "subagentDepth", settings.subagentDepth);
  settings.maxLiveSubagents = integer(raw, "maxLiveSubagents", settings.maxLiveSubagents);
  settings.subagentMaxTurns = integer(raw, "subagentMaxTurns", settings.subagentMaxTurns);
  settings.swarmEnabled = boolean(raw, "swarmEnabled", settings.swarmEnabled);
  settings.swarmMaxConcurrent = integer(raw, "swarmMaxConcurrent", settings.swarmMaxConcurrent);
  settings.swarmMaxDepth = integer(raw, "swarmMaxDepth", settings.swarmMaxDepth);
  settings.swarmMaxTotalAgents = integer(raw, "swarmMaxTotalAgents", settings.swarmMaxTotalAgents);
  settings.swarmTokenBudget = integer(raw, "swarmTokenBudget", settings.swarmTokenBudget);
  settings.swarmWorkerTimeoutSec = integer(raw, "swarmWorkerTimeoutSec", settings.swarmWorkerTimeoutSec);
  settings.acpHost = boolean(raw, "acpHost", settings.acpHost);
  settings.maxToolRounds = integer(raw, "maxToolRounds", settings.maxToolRounds);
  settings.maxGoalRounds = integer(raw, "maxGoalRounds", settings.maxGoalRounds);
  settings.goalBlockedAfterRounds = integer(raw, "goalBlockedAfterRounds", settings.goalBlockedAfterRounds);
  settings.agentEngine = str(raw, "agentEngine", settings.agentEngine);
  settings.cliEngineCommand = str(raw, "cliEngineCommand", settings.cliEngineCommand);
  settings.claudePath = str(raw, "claudePath", settings.claudePath);
  settings.opencodePath = str(raw, "opencodePath", settings.opencodePath);
  settings.antigravityPath = str(raw, "antigravityPath", settings.antigravityPath);
  settings.claudeModel = str(raw, "claudeModel", settings.claudeModel);
  settings.projectScripts = raw.value(QStringLiteral("projectScripts")).toObject();
  settings.modelPricing = raw.value(QStringLiteral("modelPricing")).toObject();
  settings.skillsInitialized = raw.value(QStringLiteral("skillsInitialized")).toBool(false);
  settings.skillsInstalledVersion = raw.value(QStringLiteral("skillsInstalledVersion")).toInt(0);
  for (const QJsonValue &v : raw.value(QStringLiteral("disabledSkills")).toArray()) {
    const QString name = v.toString().trimmed();
    if (!name.isEmpty()) settings.disabledSkills.append(name);
  }
  if (!settings.skillsInitialized) {
    settings.disabledSkills = defaultDisabledSkills();
    settings.skillsInitialized = true;
  }
  const QJsonObject secretsObj = SecretStore::load(paths::secretsFile());
  settings.claudeApiKey = secretsObj.value(QStringLiteral("claudeApiKey")).toString();
  settings.namedSecrets = secretsObj.value(QStringLiteral("secrets")).toObject();
  settings.opencodeApiKey = secretsObj.value(QStringLiteral("opencodeApiKey")).toString();
  settings.opencodeModel = str(raw, "opencodeModel", settings.opencodeModel);
  settings.modelChosen = boolean(raw, "modelChosen", settings.modelChosen);
  settings.termsAcceptedVersion = integer(raw, "termsAcceptedVersion", settings.termsAcceptedVersion);
  settings.antigravityModel = str(raw, "antigravityModel", settings.antigravityModel);
  settings.sendKey = str(raw, "sendKey", settings.sendKey);
  settings.sidebarWidth = integer(raw, "sidebarWidth", settings.sidebarWidth);
  settings.contextPanelWidth = integer(raw, "contextPanelWidth", settings.contextPanelWidth);
  settings.previewPanelWidth = integer(raw, "previewPanelWidth", settings.previewPanelWidth);
  settings.conversationWidth = integer(raw, "conversationWidth", settings.conversationWidth);
  settings.uiScale = integer(raw, "uiScale", settings.uiScale);
  settings.screenLogicalWidth = integer(raw, "screenLogicalWidth", settings.screenLogicalWidth);
  settings.screenLogicalHeight = integer(raw, "screenLogicalHeight", settings.screenLogicalHeight);
  settings.dockerPanelHeight = integer(raw, "dockerPanelHeight", settings.dockerPanelHeight);
  settings.onboarded = boolean(raw, "onboarded", settings.onboarded);
  settings.signedIn = boolean(raw, "signedIn", settings.signedIn);
  settings.loginSkipped = boolean(raw, "loginSkipped", settings.loginSkipped);
  settings.lastWorkspace = str(raw, "lastWorkspace", settings.lastWorkspace);
  settings.updateUrl = str(raw, "updateUrl", settings.updateUrl);

  const QJsonObject permissions = raw.value(QStringLiteral("permissions")).toObject();
  settings.permissionRead = boolean(permissions, "read", settings.permissionRead);
  settings.permissionWrite = boolean(permissions, "write", settings.permissionWrite);
  settings.permissionCommands = boolean(permissions, "commands", settings.permissionCommands);
  settings.notifications = boolean(raw, "notifications", settings.notifications);

  const QJsonObject profile = raw.value(QStringLiteral("profile")).toObject();
  settings.profileName = str(profile, "name", settings.profileName);
  settings.profileEmail = str(profile, "email", settings.profileEmail);
  settings.profilePhotoUrl = str(profile, "photoUrl", settings.profilePhotoUrl);
  settings.profileColor = str(profile, "color", settings.profileColor);

  // Migrate removed theme names: old light themes -> charcoal-light,
  // everything else (including system) -> charcoal-dark.
  settings.theme = Theme::migrateName(settings.theme);

  // Language-engine migration: the old LazyHarness ("langchain") engine was
  // removed. Move its provider/model/endpoint to OpenCode or the endpoint
  // configuration, keep keys in the secret store, and pick local only when
  // OpenCode is not installed. Never delete ~/.lazycoder/langchain here.
  {
    const QString oldProvider = str(raw, "langchainProvider", QString());
    const QString oldModel = str(raw, "langchainModel", QString());
    const QString oldBase = str(raw, "langchainBaseUrl", QString());
    const double oldTemperature = raw.value(QStringLiteral("langchainTemperature")).toDouble(settings.temperature);
    const int oldMaxTokens = raw.value(QStringLiteral("langchainMaxTokens")).toInt(settings.maxTokens);
    const QString oldKey = secretsObj.value(QStringLiteral("langchainApiKey")).toString();
    if (settings.agentEngine.compare(QStringLiteral("langchain"), Qt::CaseInsensitive) == 0) {
      QString explicitPath = str(raw, "opencodePath", QString());
      if (!explicitPath.isEmpty() && explicitPath.startsWith(QStringLiteral("~/")))
        explicitPath = QDir::homePath() + explicitPath.mid(1);
      bool installed = !explicitPath.isEmpty() && QFileInfo(explicitPath).isExecutable()
          && !QStandardPaths::findExecutable(QStringLiteral("opencode")).isEmpty();
      if (!explicitPath.isEmpty() && QFileInfo(explicitPath).isExecutable()) installed = true;
      if (QStandardPaths::findExecutable(QStringLiteral("opencode")).isEmpty()
          && QFileInfo(QDir::home().filePath(QStringLiteral(".opencode/bin/opencode"))).isExecutable())
        installed = true;
      const bool opencodeModelOld = oldProvider.compare(QStringLiteral("opencode"), Qt::CaseInsensitive) == 0
          || oldModel.startsWith(QStringLiteral("opencode/"));
      settings.agentEngine = installed ? QStringLiteral("opencode") : QStringLiteral("local");
      if (!oldBase.isEmpty()) {
        settings.baseUrl = oldBase;
        if (!opencodeModelOld) {
          settings.temperature = qBound(0.0, oldTemperature, 2.0);
          settings.maxTokens = qBound(128, oldMaxTokens, 128000);
        }
      }
      if (!oldModel.isEmpty()) {
        if (installed && (opencodeModelOld || settings.opencodeModel.isEmpty()))
          settings.opencodeModel = oldModel;
        else if (settings.model.isEmpty() || settings.model == QStringLiteral("gpt-4o-mini"))
          settings.model = oldModel;
      }
      if (!oldKey.isEmpty()) {
        if (installed && opencodeModelOld && settings.opencodeApiKey.isEmpty()) {
          settings.opencodeApiKey = oldKey;
          SecretStore::put(QStringLiteral("opencodeApiKey"), oldKey, paths::secretsFile());
        }
        settings.extra_ = raw;
      }
    }
  }
  settings.extra_ = raw;
  settings.extra_.remove(QStringLiteral("langchainProvider"));
  settings.extra_.remove(QStringLiteral("langchainModel"));
  settings.extra_.remove(QStringLiteral("langchainBaseUrl"));
  settings.extra_.remove(QStringLiteral("langchainTemperature"));
  settings.extra_.remove(QStringLiteral("langchainMaxTokens"));
  settings.extra_.remove(QStringLiteral("langchainApiKey"));
  settings.extra_.remove(QStringLiteral("snowTheme"));

  settings.mcpServers = raw.value(QStringLiteral("mcpServers")).toObject();
  if (!settings.mcpServers.isEmpty()) {
    McpOAuthStore store(paths::secretsFile());
    QStringList warnings;
    if (store.migratePlaintextSecrets(&settings.mcpServers, &warnings)) {
      for (const QString &warning : warnings)
        logWarn(QStringLiteral("settings: %1").arg(warning));
    }
  }
  settings.mcpAlwaysAllow.clear();
  for (const QJsonValue &value : raw.value(QStringLiteral("mcpAlwaysAllow")).toArray()) {
    const QString name = value.toString().trimmed();
    if (!name.isEmpty() && !settings.mcpAlwaysAllow.contains(name))
      settings.mcpAlwaysAllow.append(name);
  }
  settings.teamRoles = raw.value(QStringLiteral("teamRoles")).toArray();
  settings.teamAskBeforeCreatingRole = raw.value(QStringLiteral("teamAskBeforeCreatingRole")).toBool(false);
  settings.teamMemoryProvider = raw.value(QStringLiteral("teamMemoryProvider")).toString(settings.teamMemoryProvider);
  settings.teamMemoryBaseUrl = raw.value(QStringLiteral("teamMemoryBaseUrl")).toString(settings.teamMemoryBaseUrl);
  settings.teamMemoryApiKey = raw.value(QStringLiteral("teamMemoryApiKey")).toString();
  settings.extra_ = raw;
  settings.extra_.remove(QStringLiteral("langchainProvider"));
  settings.extra_.remove(QStringLiteral("langchainModel"));
  settings.extra_.remove(QStringLiteral("langchainBaseUrl"));
  settings.extra_.remove(QStringLiteral("langchainTemperature"));
  settings.extra_.remove(QStringLiteral("langchainMaxTokens"));
  settings.extra_.remove(QStringLiteral("snowTheme"));
  settings.sanitize();
  return settings;
}


void AppSettings::applyDefaultHouseModel()
{
  if (modelChosen) return;
  const bool legacyChosen = modelChosen
      || (model != QStringLiteral("gpt-4o-mini")
          && model != QStringLiteral("deepseek-v4.1-flash-1214-free"))
      || !opencodeModel.isEmpty() || !claudeModel.isEmpty() || !antigravityModel.isEmpty()
      || !recentModels.isEmpty();
  if (legacyChosen) {
    if (model != QStringLiteral("gpt-4o-mini")
        && model != QStringLiteral("deepseek-v4.1-flash-1214-free") && !modelChosen
        && agentEngine == QStringLiteral("opencode") && opencodeModel.isEmpty())
      agentEngine = QStringLiteral("local");
    modelChosen = true; // settle the flag; preserve the user's selection
    // Existing "local" users stay on local (explicit choice respected);
    // only the retired LazyHarness engine migrates (handled in load()).
    return;
  }
  // Fresh profile: FlyRouter OpenAI-compatible native loop with the free
  // unlimited deepseek-v4.1-flash-1214-free model.
  agentEngine = QStringLiteral("local");
  if (baseUrl.isEmpty()) baseUrl = QStringLiteral("https://api.flyrouter.ai/v1");
  if (model.isEmpty()) model = QStringLiteral("deepseek-v4.1-flash-1214-free");
  modelChosen = true;
}

void AppSettings::sanitize()
{
  // settings.js update() validation, applied defensively on load instead of
  // throwing: unknown enums fall back, numbers clamp, strings truncate.
  theme = Theme::migrateName(theme);
  // Backgrounds are app-managed files; reject paths, staged drafts, and any
  // other value that could escape the backgrounds directory.
  backgroundImage = backgroundImage.trimmed();
  static const QRegularExpression backgroundNamePattern(
      QStringLiteral("^bg-[0-9a-f]{24}\\.webp$"));
  if (!backgroundNamePattern.match(backgroundImage).hasMatch()) backgroundImage.clear();
  backgroundDim = qBound(20, backgroundDim, 80);
  backgroundBlur = qBound(0, backgroundBlur, 100);
  customBackground = customBackground.trimmed();
  if (!customBackground.isEmpty()) {
    const QFileInfo info(customBackground);
    if (!info.exists() || !info.isFile()) customBackground.clear();
  }
  backgroundImageModel = backgroundImageModel.trimmed().left(120);
  backgroundImageBaseUrl = backgroundImageBaseUrl.trimmed().left(500);
  while (backgroundImageBaseUrl.endsWith(QLatin1Char('/'))) backgroundImageBaseUrl.chop(1);
  backgroundImagePrompt = backgroundImagePrompt.trimmed().left(2000);
  while (baseUrl.endsWith(QLatin1Char('/'))) baseUrl.chop(1);
  model = model.trimmed().left(120);
  temperature = qBound(0.0, temperature, 2.0);
  maxTokens = maxTokens <= 0 ? 0 : qBound(128, maxTokens, 128000);
  fontSize = qBound(11, fontSize, 20);
  sidebarWidth = qBound(264, sidebarWidth, 420);
  if (contextPanelWidth > 0) contextPanelWidth = qBound(300, contextPanelWidth, 1400);
  if (previewPanelWidth > 0) previewPanelWidth = qBound(260, previewPanelWidth, 1400);
  if (conversationWidth > 0) conversationWidth = qBound(640, conversationWidth, 4000);
  // 0 means automatic (fit to the screen); anything else is a zoom percent.
  uiScale = uiScale <= 0 ? 0 : qBound(80, uiScale, 200);
  screenLogicalWidth = qBound(0, screenLogicalWidth, 20000);
  screenLogicalHeight = qBound(0, screenLogicalHeight, 20000);
  dockerPanelHeight = qBound(160, dockerPanelHeight, 800);
  if (uiDensity != QStringLiteral("comfortable") && uiDensity != QStringLiteral("compact")) {
    uiDensity = QStringLiteral("comfortable");
  }
  if (timelineDetail != QStringLiteral("detailed") && timelineDetail != QStringLiteral("compact")) {
    timelineDetail = QStringLiteral("detailed");
  }
  if (sendKey != QStringLiteral("enter") && sendKey != QStringLiteral("mod-enter")) {
    sendKey = QStringLiteral("enter");
  }
  language = language.left(12);
  if (agentEngine.isEmpty()) agentEngine = QStringLiteral("opencode");
  systemPrompt = systemPrompt.left(12000);
  // Provider-reported effort levels (models.dev / endpoint catalogs) go
  // beyond low/medium/high: minimal, xhigh and max are offered by current
  // models and must persist like the rest instead of resetting to auto.
  reasoningEffort = reasoningEffort.trimmed().toLower();
  if (reasoningEffort != QStringLiteral("auto") && reasoningEffort != QStringLiteral("minimal")
      && reasoningEffort != QStringLiteral("low") && reasoningEffort != QStringLiteral("medium")
      && reasoningEffort != QStringLiteral("high") && reasoningEffort != QStringLiteral("xhigh")
      && reasoningEffort != QStringLiteral("max")) {
    reasoningEffort = QStringLiteral("auto");
  }
  maxGoalRounds = qBound(1, maxGoalRounds, 100000);
  maxToolRounds = qBound(1, maxToolRounds, 5000);
  subagentDepth = qBound(0, subagentDepth, 5);
  maxLiveSubagents = qBound(1, maxLiveSubagents, 64);
  subagentMaxTurns = qBound(1, subagentMaxTurns, 500);
  swarmMaxConcurrent = qBound(1, swarmMaxConcurrent, 16);
  swarmMaxDepth = qBound(0, swarmMaxDepth, 3);
  swarmMaxTotalAgents = qBound(1, swarmMaxTotalAgents, 200);
  swarmTokenBudget = qBound(1000, swarmTokenBudget, 100000000);
  swarmWorkerTimeoutSec = qBound(1, swarmWorkerTimeoutSec, 86400);
  goalBlockedAfterRounds = qBound(1, goalBlockedAfterRounds, 50);
  profileName = profileName.trimmed().left(60);
  if (mcpAlwaysAllow.size() > 500) mcpAlwaysAllow = mcpAlwaysAllow.mid(0, 500);
  {
    QStringList cleaned;
    for (const QString &name : mcpAlwaysAllow) {
      const QString trimmed = name.trimmed();
      if (!trimmed.isEmpty() && !cleaned.contains(trimmed)) cleaned.append(trimmed);
    }
    mcpAlwaysAllow = cleaned;
  }
  if (profileName == QStringLiteral("Local user")) profileName.clear(); // legacy placeholder, not an identity
  profileEmail = profileEmail.trimmed().left(120);
  profilePhotoUrl = profilePhotoUrl.trimmed().left(512);
  if (!profilePhotoUrl.startsWith(QStringLiteral("http://"))
      && !profilePhotoUrl.startsWith(QStringLiteral("https://"))) {
    profilePhotoUrl.clear();
  }
  static const QRegularExpression colorPattern(QStringLiteral("^#[0-9a-f]{6}$"),
                                               QRegularExpression::CaseInsensitiveOption);
  if (!colorPattern.match(profileColor).hasMatch()) profileColor = QStringLiteral("#4d9c61");
  claudeModel = claudeModel.trimmed().left(120);
  opencodeModel = opencodeModel.trimmed().left(160);
  antigravityModel = antigravityModel.trimmed().left(160);
  {
    QStringList cleaned;
    for (const QString &name : disabledSkills) {
      const QString n = name.trimmed().toLower();
      if (!n.isEmpty() && !cleaned.contains(n)) cleaned.append(n);
    }
    disabledSkills = cleaned.mid(0, 200);
    if (!skillsInitialized) {
      disabledSkills = defaultDisabledSkills();
      skillsInitialized = true;
    }
  }
  {
    QStringList cleaned;
    for (const QString &project : memoryDisabledProjects) {
      const QString trimmed = project.trimmed();
      if (trimmed.isEmpty()) continue;
      const QString root = QDir::cleanPath(QFileInfo(trimmed).absoluteFilePath());
      if (!root.isEmpty() && !cleaned.contains(root) && cleaned.size() < 100)
        cleaned.append(root);
    }
    memoryDisabledProjects = cleaned;
  }
  if (agentEngine != QStringLiteral("local") && agentEngine != QStringLiteral("claude")
      && agentEngine != QStringLiteral("opencode") && agentEngine != QStringLiteral("antigravity")
      && agentEngine != QStringLiteral("cli")) {
    agentEngine = QStringLiteral("opencode");
  }
  if (recentModels.size() > 8) recentModels.resize(8);
  {
    QStringList cleaned;
    for (const QString &key : favoriteModels) {
      const QString trimmed = key.trimmed().left(240);
      if (!trimmed.isEmpty() && !cleaned.contains(trimmed) && cleaned.size() < 200)
        cleaned.append(trimmed);
    }
    favoriteModels = cleaned;
  }
  {
    QJsonObject cleaned;
    int roots = 0;
    for (auto it = projectScripts.constBegin(); it != projectScripts.constEnd() && roots < 50; ++it) {
      if (!it.value().isArray()) continue;
      QJsonArray list;
      for (const QJsonValue &entry : it.value().toArray()) {
        if (list.size() >= 20) break;
        const QString name = entry.toObject().value(QStringLiteral("name")).toString().trimmed().left(60);
        const QString command = entry.toObject().value(QStringLiteral("command")).toString().trimmed().left(500);
        if (name.isEmpty() || command.isEmpty()) continue;
        list.append(QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("command"), command}});
      }
      if (!list.isEmpty()) {
        cleaned[it.key().left(2000)] = list;
        ++roots;
      }
    }
    projectScripts = cleaned;
  }
  {
    QJsonObject cleaned;
    int entries = 0;
    for (auto it = modelPricing.constBegin(); it != modelPricing.constEnd() && entries < 200; ++it) {
      if (!it.value().isObject()) continue;
      const QString model = it.key().trimmed().left(160);
      if (model.isEmpty()) continue;
      const QJsonObject entry = it.value().toObject();
      const bool hasNumber = entry.value(QStringLiteral("input")).isDouble()
          || entry.value(QStringLiteral("output")).isDouble()
          || entry.value(QStringLiteral("cache")).isDouble();
      if (!hasNumber) continue;
      const auto price = [&entry](const char *name) {
        const double value = entry.value(QLatin1String(name)).toDouble(0.0);
        return std::isfinite(value) ? qBound(0.0, value, 1000000.0) : 0.0;
      };
      cleaned[model] = QJsonObject{{QStringLiteral("input"), price("input")},
                                   {QStringLiteral("output"), price("output")},
                                   {QStringLiteral("cache"), price("cache")}};
      ++entries;
    }
    modelPricing = cleaned;
  }
}

bool AppSettings::save(const QString &file) const
{
  // One batched vault transaction for all secret fields below: each
  // individual put/save rewrites (and re-encrypts) the whole vault.
  QJsonObject allSecrets = SecretStore::load(paths::secretsFile());
  const QJsonObject secretsBefore = allSecrets;
  const auto putSecret = [&allSecrets](const QString &key, const QString &value) {
    if (value.isEmpty()) allSecrets.remove(key);
    else allSecrets[key] = value;
  };
  putSecret(QStringLiteral("claudeApiKey"), claudeApiKey);
  putSecret(QStringLiteral("opencodeApiKey"), opencodeApiKey);
  {
    // settings.js secret-name sanitization: uppercase, invalid chars to '_',
    // digit-leading names get an S_ prefix, values capped at 8192 chars.
    QJsonObject cleaned;
    int count = 0;
    for (auto it = namedSecrets.constBegin(); it != namedSecrets.constEnd() && count < 100; ++it) {
      QString name = it.key().trimmed().toUpper();
      for (QChar &ch : name) {
        if (!((ch >= QLatin1Char('A') && ch <= QLatin1Char('Z'))
              || (ch >= QLatin1Char('0') && ch <= QLatin1Char('9')) || ch == QLatin1Char('_'))) {
          ch = QLatin1Char('_');
        }
      }
      if (!name.isEmpty() && name[0].isDigit()) name = QStringLiteral("S_") + name;
      name = name.left(40);
      const QString value = it.value().toString();
      if (name.isEmpty() || value.isEmpty()) continue;
      cleaned[name] = value.left(8192);
      ++count;
    }
    allSecrets[QStringLiteral("secrets")] = cleaned;
  }
  // Settings saves fire on every UI adjustment (theme, resize, model
  // pick): when no secret actually changed, skip the vault rewrite.
  // Same locked-vault guard as SecretStore::put: never save a partial
  // secret set built on a failed unlock.
  const bool vaultLockedOut = SecretStore::vaultExists(paths::secretsFile())
      && !SecretStore::vaultUnlocked(paths::secretsFile());
  if (!vaultLockedOut && allSecrets != secretsBefore)
    SecretStore::save(allSecrets, paths::secretsFile());
  QJsonObject raw = extra_;
  raw[QStringLiteral("schemaVersion")] = 2;
  raw[QStringLiteral("modelChosen")] = modelChosen;
  raw[QStringLiteral("termsAcceptedVersion")] = termsAcceptedVersion;
  raw[QStringLiteral("theme")] = theme;
  raw[QStringLiteral("fontSize")] = fontSize;
  raw[QStringLiteral("uiDensity")] = uiDensity;
  raw[QStringLiteral("timelineDetail")] = timelineDetail;
  raw[QStringLiteral("animations")] = animations;
  raw[QStringLiteral("language")] = language;
  raw[QStringLiteral("backgroundImage")] = backgroundImage;
  raw[QStringLiteral("backgroundDim")] = backgroundDim;
  raw[QStringLiteral("backgroundBlur")] = backgroundBlur;
  raw[QStringLiteral("backgroundFocused")] = backgroundFocused;
  raw[QStringLiteral("customBackground")] = customBackground;
  raw[QStringLiteral("backgroundImageModel")] = backgroundImageModel;
  raw[QStringLiteral("backgroundImageBaseUrl")] = backgroundImageBaseUrl;
  raw[QStringLiteral("backgroundImagePrompt")] = backgroundImagePrompt;
  raw[QStringLiteral("baseUrl")] = baseUrl;
  raw[QStringLiteral("model")] = model;
  raw[QStringLiteral("temperature")] = temperature;
  raw[QStringLiteral("maxTokens")] = maxTokens;
  raw[QStringLiteral("systemPrompt")] = systemPrompt;
  raw[QStringLiteral("workspaceInstructions")] = workspaceInstructions;
  raw[QStringLiteral("readBeforeEdit")] = readBeforeEdit;
  raw[QStringLiteral("memoryBank")] = memoryBank;
  raw[QStringLiteral("memoryPaused")] = memoryPaused;
  raw[QStringLiteral("memoryDisabledProjects")] = QJsonArray::fromStringList(memoryDisabledProjects);
  raw[QStringLiteral("commandRules")] = commandRules;
  raw[QStringLiteral("formatCommands")] = formatCommands;
  raw[QStringLiteral("diagnoseCommands")] = QJsonArray::fromStringList(diagnoseCommands);
  raw[QStringLiteral("reasoningEffort")] = reasoningEffort;
  raw[QStringLiteral("recentModels")] = QJsonArray::fromStringList(recentModels);
  raw[QStringLiteral("favoriteModels")] = QJsonArray::fromStringList(favoriteModels);
  raw[QStringLiteral("enableTools")] = enableTools;
  {
    QJsonArray toolNames;
    for (const QString &name : tools) toolNames.append(name);
    raw[QStringLiteral("tools")] = toolNames;
  }
  raw[QStringLiteral("sandbox")] = sandbox;
  raw[QStringLiteral("sandboxMasks")] = QJsonArray::fromStringList(sandboxMasks);
  raw[QStringLiteral("projectScripts")] = projectScripts;
  raw[QStringLiteral("modelPricing")] = modelPricing;
  raw[QStringLiteral("disabledSkills")] = QJsonArray::fromStringList(disabledSkills);
  raw[QStringLiteral("skillsInitialized")] = skillsInitialized;
  raw[QStringLiteral("skillsInstalledVersion")] = skillsInstalledVersion;
  raw[QStringLiteral("subagents")] = subagents;
  raw[QStringLiteral("subagentDepth")] = subagentDepth;
  raw[QStringLiteral("maxLiveSubagents")] = maxLiveSubagents;
  raw[QStringLiteral("subagentMaxTurns")] = subagentMaxTurns;
  raw[QStringLiteral("swarmEnabled")] = swarmEnabled;
  raw[QStringLiteral("swarmMaxConcurrent")] = swarmMaxConcurrent;
  raw[QStringLiteral("swarmMaxDepth")] = swarmMaxDepth;
  raw[QStringLiteral("swarmMaxTotalAgents")] = swarmMaxTotalAgents;
  raw[QStringLiteral("swarmTokenBudget")] = swarmTokenBudget;
  raw[QStringLiteral("swarmWorkerTimeoutSec")] = swarmWorkerTimeoutSec;
  raw[QStringLiteral("acpHost")] = acpHost;
  raw[QStringLiteral("maxToolRounds")] = maxToolRounds;
  raw[QStringLiteral("maxGoalRounds")] = maxGoalRounds;
  raw[QStringLiteral("goalBlockedAfterRounds")] = goalBlockedAfterRounds;
  raw[QStringLiteral("agentEngine")] = agentEngine;
  raw[QStringLiteral("cliEngineCommand")] = cliEngineCommand;
  raw[QStringLiteral("claudePath")] = claudePath;
  raw[QStringLiteral("opencodePath")] = opencodePath;
  raw[QStringLiteral("antigravityPath")] = antigravityPath;
  raw.remove(QStringLiteral("langchainProvider"));
  raw.remove(QStringLiteral("langchainModel"));
  raw.remove(QStringLiteral("langchainBaseUrl"));
  raw.remove(QStringLiteral("langchainTemperature"));
  raw.remove(QStringLiteral("langchainMaxTokens"));
  raw[QStringLiteral("claudeModel")] = claudeModel;
  raw[QStringLiteral("opencodeModel")] = opencodeModel;
  raw[QStringLiteral("antigravityModel")] = antigravityModel;
  raw[QStringLiteral("sendKey")] = sendKey;
  raw[QStringLiteral("proxyMode")] = proxyMode;
  raw[QStringLiteral("proxyUrl")] = proxyUrl;
  raw[QStringLiteral("proxyBypass")] = proxyBypass;
  raw[QStringLiteral("proxyUser")] = proxyUser;
  raw[QStringLiteral("sidebarWidth")] = sidebarWidth;
  raw[QStringLiteral("contextPanelWidth")] = contextPanelWidth;
  raw[QStringLiteral("previewPanelWidth")] = previewPanelWidth;
  raw[QStringLiteral("conversationWidth")] = conversationWidth;
  raw[QStringLiteral("uiScale")] = uiScale;
  raw[QStringLiteral("screenLogicalWidth")] = screenLogicalWidth;
  raw[QStringLiteral("screenLogicalHeight")] = screenLogicalHeight;
  raw[QStringLiteral("dockerPanelHeight")] = dockerPanelHeight;
  raw[QStringLiteral("onboarded")] = onboarded;
  raw[QStringLiteral("signedIn")] = signedIn;
  raw[QStringLiteral("loginSkipped")] = loginSkipped;
  raw[QStringLiteral("lastWorkspace")] = lastWorkspace;
  raw[QStringLiteral("updateUrl")] = updateUrl;

  QJsonObject permissions = raw.value(QStringLiteral("permissions")).toObject();
  permissions[QStringLiteral("read")] = permissionRead;
  permissions[QStringLiteral("write")] = permissionWrite;
  permissions[QStringLiteral("commands")] = permissionCommands;
  raw[QStringLiteral("permissions")] = permissions;
  raw[QStringLiteral("notifications")] = notifications;

  QJsonObject profile = raw.value(QStringLiteral("profile")).toObject();
  profile[QStringLiteral("name")] = profileName;
  profile[QStringLiteral("email")] = profileEmail;
  profile[QStringLiteral("photoUrl")] = profilePhotoUrl;
  profile[QStringLiteral("color")] = profileColor;
  raw[QStringLiteral("profile")] = profile;
  if (!mcpServers.isEmpty()) raw[QStringLiteral("mcpServers")] = mcpServers;
  else raw.remove(QStringLiteral("mcpServers"));
  if (!mcpAlwaysAllow.isEmpty())
    raw[QStringLiteral("mcpAlwaysAllow")] = QJsonArray::fromStringList(mcpAlwaysAllow);
  else raw.remove(QStringLiteral("mcpAlwaysAllow"));
  raw[QStringLiteral("teamRoles")] = teamRoles;
  raw[QStringLiteral("teamAskBeforeCreatingRole")] = teamAskBeforeCreatingRole;
  raw[QStringLiteral("teamMemoryProvider")] = teamMemoryProvider;
  raw[QStringLiteral("teamMemoryBaseUrl")] = teamMemoryBaseUrl;
  raw[QStringLiteral("teamMemoryApiKey")] = teamMemoryApiKey;

  QDir().mkpath(QFileInfo(file).absolutePath());
  QSaveFile out(file);
  if (!out.open(QIODevice::WriteOnly)) return false;
  out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
  out.write(QJsonDocument(raw).toJson(QJsonDocument::Indented));
  return out.commit();
}

// ------------------------------------------------------------------ secrets
// T3 ServerSecretStore shape: one file per secret (`<key>.bin`) in a
// `secrets/` directory (0700), files 0600 set before content lands, atomic
// temp+rename publish. The legacy single secrets.json migrates on first
// load and is removed once every key has a per-secret file.
namespace {

bool validSecretName(const QString &name)
{
  if (name.isEmpty() || name.contains(QStringLiteral(".."))) return false;
  for (const QChar ch : name) {
    if (!ch.isLetterOrNumber() && ch != QLatin1Char('_') && ch != QLatin1Char('-') && ch != QLatin1Char('.')) {
      return false;
    }
  }
  return true;
}

QString secretDirFor(const QString &file)
{
  return QFileInfo(file).absolutePath() + QStringLiteral("/secrets");
}

bool ensureSecretDir(const QString &dir)
{
  if (!QDir().mkpath(dir)) return false;
  QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
  return true;
}

bool writeSecretFile(const QString &dir, const QString &key, const QJsonValue &value)
{
  const QString target = QDir(dir).filePath(key + QStringLiteral(".bin"));
  const QString temp = target + QStringLiteral(".") + QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".tmp");
  QFile handle(temp);
  if (!handle.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  handle.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner); // before content
  const QByteArray bytes = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
  // Stored as a one-element JSON array so strings and the nested
  // named-secrets object round-trip through the same file shape.
  const bool ok = handle.write(bytes) == bytes.size();
  handle.close();
  // QFile::rename refuses to replace an existing target; remove first
  // (brief window is acceptable for a same-user local secret store).
  if (ok && QFile::exists(target)) QFile::remove(target);
  if (!ok || !QFile::rename(temp, target)) {
    QFile::remove(temp);
    return false;
  }
  QFile::setPermissions(target, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
  return true;
}

QHash<QString, QJsonValue> readSecretFiles(const QString &dir)
{
  QHash<QString, QJsonValue> result;
  for (const QFileInfo &info : QDir(dir).entryInfoList(QStringList{QStringLiteral("*.bin")}, QDir::Files)) {
    QFile handle(info.absoluteFilePath());
    if (!handle.open(QIODevice::ReadOnly)) continue;
    const QJsonArray doc = QJsonDocument::fromJson(handle.readAll()).array();
    if (!doc.isEmpty()) result.insert(info.completeBaseName(), doc.first());
  }
  return result;
}

// ---- App-owned encrypted keychain (master password) -----------------------
// Vault file: <secrets file dir>/keychain.vault (JSON envelope):
//   {magic, iterations, salt, nonce, ciphertext, mac} (base64 fields)
// Keys: PBKDF2-HMAC-SHA256(password, salt) -> enc/mac subkeys via HMAC.
// Cipher: ChaCha20 (RFC 8433). Auth: encrypt-then-MAC over the header
// fields. Without a registered prompt callback or without a vault, the
// legacy per-secret .bin files below remain in use (tests/headless).

QByteArray sha256Of(const QByteArray &data)
{
  return QCryptographicHash::hash(data, QCryptographicHash::Sha256);
}

QByteArray hmacSha256(const QByteArray &key, const QByteArray &data)
{
  // NOTE: QByteArray::resize() does not zero-fill grown regions on all Qt
  // builds (heap garbage leaked into the HMAC pads -> nondeterministic
  // PBKDF2 output). Build the padded key explicitly zero-filled.
  const QByteArray kh = key.size() > 64 ? sha256Of(key) : key;
  QByteArray k(64, '\0');
  for (qsizetype i = 0; i < kh.size() && i < 64; ++i)
    k[i] = kh.at(i);
  QByteArray ipad = k;
  QByteArray opad = k;
  for (char &c : ipad)
    c = char(c ^ 0x36);
  for (char &c : opad)
    c = char(c ^ 0x5c);
  QCryptographicHash inner(QCryptographicHash::Sha256);
  inner.addData(ipad);
  inner.addData(data);
  QCryptographicHash outer(QCryptographicHash::Sha256);
  outer.addData(opad);
  outer.addData(inner.result());
  return outer.result();
}

QByteArray pbkdf2Sha256(const QByteArray &password, const QByteArray &salt, int iterations,
                        int dkLen)
{
  // Hard bound: iteration counts read back from the vault file must never
  // be able to pin the UI thread (crafted/corrupt vault hardening).
  iterations = qBound(1, iterations, 2000000);
  QByteArray out;
  for (quint32 block = 1; int(out.size()) < dkLen; ++block) {
    QByteArray msg = salt;
    msg.append(char((block >> 24) & 0xff));
    msg.append(char((block >> 16) & 0xff));
    msg.append(char((block >> 8) & 0xff));
    msg.append(char(block & 0xff));
    QByteArray u = hmacSha256(password, msg);
    QByteArray t = u;
    for (int i = 1; i < iterations; ++i) {
      u = hmacSha256(password, u);
      for (int j = 0; j < t.size(); ++j)
        t[j] = char(t[j] ^ u[j]);
    }
    out += t;
  }
  out.truncate(dkLen);
  return out;
}

quint32 load32le(const char *p)
{
  return quint32(quint8(p[0])) | (quint32(quint8(p[1])) << 8) | (quint32(quint8(p[2])) << 16)
      | (quint32(quint8(p[3])) << 24);
}

void store32le(char *p, quint32 v)
{
  p[0] = char(v & 0xff);
  p[1] = char((v >> 8) & 0xff);
  p[2] = char((v >> 16) & 0xff);
  p[3] = char((v >> 24) & 0xff);
}

quint32 rotl32(quint32 v, int n)
{
  return (v << n) | (v >> (32 - n));
}

void chachaQuarterRound(quint32 &a, quint32 &b, quint32 &c, quint32 &d)
{
  a += b;
  d ^= a;
  d = rotl32(d, 16);
  c += d;
  b ^= c;
  b = rotl32(b, 12);
  a += b;
  d ^= a;
  d = rotl32(d, 8);
  c += d;
  b ^= c;
  b = rotl32(b, 7);
}

QByteArray chacha20Crypt(const QByteArray &key, const QByteArray &nonce, quint32 counter,
                         const QByteArray &data)
{
  if (key.size() != 32 || nonce.size() != 12)
    return {};
  quint32 state[16] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574};
  for (int i = 0; i < 8; ++i)
    state[4 + i] = load32le(key.constData() + i * 4);
  state[12] = counter;
  for (int i = 0; i < 3; ++i)
    state[13 + i] = load32le(nonce.constData() + i * 4);
  QByteArray out = data;
  for (qsizetype off = 0; off < data.size(); off += 64) {
    quint32 w[16];
    for (int i = 0; i < 16; ++i)
      w[i] = state[i];
    for (int round = 0; round < 10; ++round) {
      chachaQuarterRound(w[0], w[4], w[8], w[12]);
      chachaQuarterRound(w[1], w[5], w[9], w[13]);
      chachaQuarterRound(w[2], w[6], w[10], w[14]);
      chachaQuarterRound(w[3], w[7], w[11], w[15]);
      chachaQuarterRound(w[0], w[5], w[10], w[15]);
      chachaQuarterRound(w[1], w[6], w[11], w[12]);
      chachaQuarterRound(w[2], w[7], w[8], w[13]);
      chachaQuarterRound(w[3], w[4], w[9], w[14]);
    }
    char block[64];
    for (int i = 0; i < 16; ++i)
      store32le(block + i * 4, w[i] + state[i]);
    const qsizetype n = qMin<qsizetype>(64, data.size() - off);
    for (qsizetype j = 0; j < n; ++j)
      out[off + j] = char(data.at(off + j) ^ block[j]);
    ++state[12];
  }
  return out;
}

QByteArray vaultRandomBytes(int n)
{
  QFile urandom(QStringLiteral("/dev/urandom"));
  if (urandom.open(QIODevice::ReadOnly)) {
    const QByteArray b = urandom.read(n);
    if (b.size() == n)
      return b;
  }
  QByteArray out;
  out.resize(n);
  auto *rng = QRandomGenerator::global();
  for (int i = 0; i < n; i += 8) {
    const quint64 v = rng->generate64();
    for (int j = 0; j < 8 && i + j < n; ++j)
      out[i + j] = char((v >> (8 * j)) & 0xff);
  }
  return out;
}

struct VaultState {
  bool unlocked = false;
  QString file;
  QByteArray salt;
  int iterations = 100000;
  QByteArray dek; // data-encryption key the content keys derive from (v2)
  QByteArray encKey;
  QByteArray macKey;
  QJsonObject cache;
  // Website token this process last wrote a DEK wrap for. Lets
  // syncTokenWrap skip the 100k-iteration PBKDF2 rewrap on every save
  // when the token (and therefore the wrap) is unchanged.
  QString tokenWrapFor;
};

// Constant-time byte equality for MAC checks.
bool ctBytesEqual(const QByteArray &a, const QByteArray &b)
{
  if (a.size() != b.size()) return false;
  quint8 diff = 0;
  for (qsizetype i = 0; i < a.size(); ++i)
    diff |= quint8(a.at(i) ^ b.at(i));
  return diff == 0;
}

VaultState &vaultState()
{
  static VaultState state;
  return state;
}

std::function<bool(bool, const QString &, QString *)> g_vaultPrompt;

QString vaultPathFor(const QString &file)
{
  return QFileInfo(file).absolutePath() + QStringLiteral("/keychain.vault");
}

bool readVaultJson(const QString &file, QJsonObject *out)
{
  QFile handle(vaultPathFor(file));
  if (!handle.open(QIODevice::ReadOnly))
    return false;
  const QJsonObject obj = QJsonDocument::fromJson(handle.readAll()).object();
  if (obj.value(QStringLiteral("magic")).toString() != QLatin1String("LAZYVAULT1"))
    return false;
  *out = obj;
  return true;
}

QByteArray macWithDomain(const QByteArray &macKey, const QString &domain, const QByteArray &salt,
                         const QByteArray &nonce, qint64 iterations, const QByteArray &data)
{
  QByteArray msg(domain.toUtf8());
  msg += salt;
  msg += nonce;
  msg += QByteArray::number(iterations);
  msg += data;
  return hmacSha256(macKey, msg);
}

QByteArray vaultMac(const QByteArray &macKey, const QByteArray &salt, const QByteArray &nonce,
                    int iterations, const QByteArray &ciphertext)
{
  return macWithDomain(macKey, QStringLiteral("LAZYVAULT1"), salt, nonce, iterations, ciphertext);
}

bool writeVaultEnvelopeObject(const QString &file, const QJsonObject &envelope)
{
  const QString path = vaultPathFor(file);
  // QSaveFile does not create parent directories: on a fresh profile the
  // config dir may not exist yet, which made vault creation fail silently
  // (the CLI then asked for a master password on every launch).
  QDir().mkpath(QFileInfo(path).absolutePath());
  QSaveFile out(path);
  if (!out.open(QIODevice::WriteOnly))
    return false;
  out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
  const QByteArray bytes = QJsonDocument(envelope).toJson(QJsonDocument::Compact);
  return out.write(bytes) == bytes.size() && out.commit();
}

bool writeVaultFile(const QString &file, const QJsonObject &secrets, const QByteArray &salt,
                    int iterations, const QByteArray &encKey, const QByteArray &macKey,
                    const QJsonObject &dekObject = {})
{
  const QByteArray nonce = vaultRandomBytes(12);
  const QByteArray plain = QJsonDocument(secrets).toJson(QJsonDocument::Compact);
  const QByteArray cipher = chacha20Crypt(encKey, nonce, 1, plain);
  const QByteArray mac = vaultMac(macKey, salt, nonce, iterations, cipher);
  QJsonObject envelope{
      {QStringLiteral("magic"), QStringLiteral("LAZYVAULT1")},
      {QStringLiteral("iterations"), iterations},
      {QStringLiteral("salt"), QString::fromLatin1(salt.toBase64())},
      {QStringLiteral("nonce"), QString::fromLatin1(nonce.toBase64())},
      {QStringLiteral("ciphertext"), QString::fromLatin1(cipher.toBase64())},
      {QStringLiteral("mac"), QString::fromLatin1(mac.toBase64())}};
  if (!dekObject.isEmpty())
    envelope[QStringLiteral("dek")] = dekObject;
  return writeVaultEnvelopeObject(file, envelope);
}

void deriveVaultKeys(const QString &password, const QByteArray &salt, int iterations,
                     QByteArray *encKey, QByteArray *macKey)
{
  const QByteArray master = pbkdf2Sha256(password.toUtf8(), salt, iterations, 32);
  *encKey = hmacSha256(master, QByteArrayLiteral("lazy-vault-enc"));
  *macKey = hmacSha256(master, QByteArrayLiteral("lazy-vault-mac"));
}

// --- DEK wrapping (v2): the content keys derive from a random data key
// that is separately wrapped by the master password and by the website
// login token, enabling token-based password reset and remembered unlock.
void deriveFromDek(const QByteArray &dek, QByteArray *encKey, QByteArray *macKey)
{
  *encKey = hmacSha256(dek, QByteArrayLiteral("lazy-vault-enc"));
  *macKey = hmacSha256(dek, QByteArrayLiteral("lazy-vault-mac"));
}

QJsonObject makeDekWrap(const QString &secret, const QByteArray &dek)
{
  const QByteArray salt = vaultRandomBytes(16);
  const int iterations = 100000;
  const QByteArray nonce = vaultRandomBytes(12);
  const QByteArray kek = pbkdf2Sha256(secret.toUtf8(), salt, iterations, 32);
  const QByteArray enc = hmacSha256(kek, QByteArrayLiteral("lazy-vault-dek-enc"));
  const QByteArray macKey = hmacSha256(kek, QByteArrayLiteral("lazy-vault-dek-mac"));
  const QByteArray wrapped = chacha20Crypt(enc, nonce, 1, dek);
  const QByteArray mac = macWithDomain(macKey, QStringLiteral("LAZYVAULT-DEK"), salt, nonce,
                                       iterations, wrapped);
  return QJsonObject{{QStringLiteral("salt"), QString::fromLatin1(salt.toBase64())},
                     {QStringLiteral("iterations"), iterations},
                     {QStringLiteral("nonce"), QString::fromLatin1(nonce.toBase64())},
                     {QStringLiteral("wrapped"), QString::fromLatin1(wrapped.toBase64())},
                     {QStringLiteral("mac"), QString::fromLatin1(mac.toBase64())}};
}

bool unwrapDekWrap(const QJsonObject &wrap, const QString &secret, QByteArray *dek)
{
  if (wrap.isEmpty()) return false;
  const QByteArray salt =
      QByteArray::fromBase64(wrap.value(QStringLiteral("salt")).toString().toLatin1());
  const QByteArray nonce =
      QByteArray::fromBase64(wrap.value(QStringLiteral("nonce")).toString().toLatin1());
  const QByteArray wrapped =
      QByteArray::fromBase64(wrap.value(QStringLiteral("wrapped")).toString().toLatin1());
  const QByteArray macStored =
      QByteArray::fromBase64(wrap.value(QStringLiteral("mac")).toString().toLatin1());
  const int iterations = qBound(1, wrap.value(QStringLiteral("iterations")).toInt(100000), 2000000);
  if (salt.size() != 16 || nonce.size() != 12 || wrapped.isEmpty()) return false;
  const QByteArray kek = pbkdf2Sha256(secret.toUtf8(), salt, iterations, 32);
  const QByteArray macKey = hmacSha256(kek, QByteArrayLiteral("lazy-vault-dek-mac"));
  const QByteArray expected =
      macWithDomain(macKey, QStringLiteral("LAZYVAULT-DEK"), salt, nonce, iterations, wrapped);
  if (!ctBytesEqual(expected, macStored)) return false;
  const QByteArray enc = hmacSha256(kek, QByteArrayLiteral("lazy-vault-dek-enc"));
  const QByteArray plain = chacha20Crypt(enc, nonce, 1, wrapped);
  if (plain.size() != 32) return false;
  *dek = plain;
  return true;
}

bool decryptVaultContents(const QJsonObject &envelope, const QByteArray &encKey,
                          const QByteArray &macKey, QJsonObject *secrets)
{
  const QByteArray salt =
      QByteArray::fromBase64(envelope.value(QStringLiteral("salt")).toString().toLatin1());
  const QByteArray nonce =
      QByteArray::fromBase64(envelope.value(QStringLiteral("nonce")).toString().toLatin1());
  const QByteArray cipher =
      QByteArray::fromBase64(envelope.value(QStringLiteral("ciphertext")).toString().toLatin1());
  const QByteArray macStored =
      QByteArray::fromBase64(envelope.value(QStringLiteral("mac")).toString().toLatin1());
  const int iterations = qBound(1, envelope.value(QStringLiteral("iterations")).toInt(100000), 2000000);
  if (salt.size() != 16 || nonce.size() != 12) return false;
  const QByteArray expected = vaultMac(macKey, salt, nonce, iterations, cipher);
  if (!ctBytesEqual(expected, macStored)) return false;
  const QByteArray plain = chacha20Crypt(encKey, nonce, 1, cipher);
  *secrets = QJsonDocument::fromJson(plain).object();
  return true;
}

void applyUnlockedVaultState(const QString &file, const QByteArray &dek,
                             const QJsonObject &envelope, const QJsonObject &secrets)
{
  VaultState &st = vaultState();
  st.unlocked = true;
  st.file = file;
  st.dek = dek;
  st.salt = QByteArray::fromBase64(envelope.value(QStringLiteral("salt")).toString().toLatin1());
  st.iterations = qBound(1, envelope.value(QStringLiteral("iterations")).toInt(100000), 2000000);
  deriveFromDek(dek, &st.encKey, &st.macKey);
  st.cache = secrets;
  st.tokenWrapFor.clear(); // wrap currency unknown until this process writes one
}

// Keep the envelope's token wrap in sync with the stored website token:
// present (and rewrapped) while a token exists, removed on sign-out.
void syncTokenWrap(const QString &file, const QString &websiteToken)
{
  VaultState &st = vaultState();
  if (!st.unlocked || st.file != file || st.dek.isEmpty()) return;
  QJsonObject envelope;
  if (!readVaultJson(file, &envelope)) return;
  QJsonObject dekObject = envelope.value(QStringLiteral("dek")).toObject();
  if (dekObject.isEmpty()) return;
  if (websiteToken.isEmpty()) {
    if (!dekObject.contains(QStringLiteral("token"))) return;
    dekObject.remove(QStringLiteral("token"));
    st.tokenWrapFor.clear();
  } else {
    if (st.tokenWrapFor == websiteToken && dekObject.contains(QStringLiteral("token"))) return;
    dekObject[QStringLiteral("token")] = makeDekWrap(websiteToken, st.dek);
    st.tokenWrapFor = websiteToken;
  }
  envelope[QStringLiteral("dek")] = dekObject;
  writeVaultEnvelopeObject(file, envelope);
}

// --- Remembered unlock (14 days): the DEK wrapped by a device-local key
// file. Convenience tradeoff: anyone with access to this user profile can
// unlock within the window; the master password is asked again after it
// expires or on explicit Lock.
constexpr qint64 kRememberWindowMs = 14LL * 24 * 3600 * 1000;

QString rememberKeyPathFor(const QString &file)
{
  return QFileInfo(file).absolutePath() + QStringLiteral("/keychain-remember.key");
}

QString rememberPathFor(const QString &file)
{
  return QFileInfo(file).absolutePath() + QStringLiteral("/keychain-remember.json");
}

QByteArray loadDeviceKey(const QString &file, bool createIfMissing)
{
  const QString path = rememberKeyPathFor(file);
  QFile handle(path);
  if (handle.open(QIODevice::ReadOnly)) {
    const QByteArray key = handle.readAll();
    if (key.size() == 32) return key;
    if (!createIfMissing) return {};
  } else if (!createIfMissing) {
    return {};
  }
  const QByteArray key = vaultRandomBytes(32);
  QSaveFile out(path);
  if (!out.open(QIODevice::WriteOnly)) return {};
  out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
  if (out.write(key) != key.size() || !out.commit()) return {};
  return key;
}

void rememberUnlock(const QString &file, const QByteArray &dek)
{
  if (!g_vaultPrompt || dek.size() != 32) return;
  const QByteArray devKey = loadDeviceKey(file, true);
  if (devKey.size() != 32) return;
  const QByteArray nonce = vaultRandomBytes(12);
  const QByteArray enc = hmacSha256(devKey, QByteArrayLiteral("lazy-remember-enc"));
  const QByteArray macKey = hmacSha256(devKey, QByteArrayLiteral("lazy-remember-mac"));
  const QByteArray wrapped = chacha20Crypt(enc, nonce, 1, dek);
  const qint64 createdAt = QDateTime::currentMSecsSinceEpoch();
  const QByteArray mac = macWithDomain(macKey, QStringLiteral("LAZYREMEMBER1"), {}, nonce,
                                       createdAt, wrapped);
  const QJsonObject obj{
      {QStringLiteral("magic"), QStringLiteral("LAZYREMEMBER1")},
      {QStringLiteral("createdAt"), double(createdAt)},
      {QStringLiteral("nonce"), QString::fromLatin1(nonce.toBase64())},
      {QStringLiteral("wrapped"), QString::fromLatin1(wrapped.toBase64())},
      {QStringLiteral("mac"), QString::fromLatin1(mac.toBase64())}};
  QSaveFile out(rememberPathFor(file));
  if (!out.open(QIODevice::WriteOnly)) return;
  out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
  const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
  out.write(bytes);
  out.commit();
}

QJsonObject readRememberJson(const QString &file)
{
  QFile handle(rememberPathFor(file));
  if (!handle.open(QIODevice::ReadOnly)) return {};
  const QJsonObject obj = QJsonDocument::fromJson(handle.readAll()).object();
  if (obj.value(QStringLiteral("magic")).toString() != QLatin1String("LAZYREMEMBER1"))
    return {};
  return obj;
}

bool tryRememberedUnlock(const QString &file)
{
  const QJsonObject obj = readRememberJson(file);
  if (obj.isEmpty()) return false;
  const qint64 createdAt = qint64(obj.value(QStringLiteral("createdAt")).toDouble());
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (createdAt <= 0 || createdAt > now || now - createdAt >= kRememberWindowMs) {
    QFile::remove(rememberPathFor(file)); // expired (or clock-tampered): ask again
    return false;
  }
  const QByteArray devKey = loadDeviceKey(file, false);
  if (devKey.size() != 32) return false;
  const QByteArray nonce =
      QByteArray::fromBase64(obj.value(QStringLiteral("nonce")).toString().toLatin1());
  const QByteArray wrapped =
      QByteArray::fromBase64(obj.value(QStringLiteral("wrapped")).toString().toLatin1());
  const QByteArray macStored =
      QByteArray::fromBase64(obj.value(QStringLiteral("mac")).toString().toLatin1());
  if (nonce.size() != 12 || wrapped.size() != 32) return false;
  const QByteArray macKey = hmacSha256(devKey, QByteArrayLiteral("lazy-remember-mac"));
  const QByteArray expected =
      macWithDomain(macKey, QStringLiteral("LAZYREMEMBER1"), {}, nonce, createdAt, wrapped);
  if (!ctBytesEqual(expected, macStored)) return false;
  const QByteArray enc = hmacSha256(devKey, QByteArrayLiteral("lazy-remember-enc"));
  const QByteArray dek = chacha20Crypt(enc, nonce, 1, wrapped);
  QJsonObject envelope;
  if (!readVaultJson(file, &envelope)) return false;
  QByteArray encKey;
  QByteArray macKey2;
  deriveFromDek(dek, &encKey, &macKey2);
  QJsonObject secrets;
  if (!decryptVaultContents(envelope, encKey, macKey2, &secrets)) return false;
  applyUnlockedVaultState(file, dek, envelope, secrets);
  const QString token = secrets.value(QStringLiteral("websiteToken")).toString();
  if (!token.isEmpty()
      && envelope.value(QStringLiteral("dek")).toObject().value(QStringLiteral("token")).toObject().isEmpty())
    syncTokenWrap(file, token);
  return true;
}

bool unlockVaultWithPassword(const QString &file, const QString &password)
{
  QJsonObject envelope;
  if (!readVaultJson(file, &envelope))
    return false;
  const QJsonObject dekObject = envelope.value(QStringLiteral("dek")).toObject();
  QJsonObject secrets;
  if (!dekObject.isEmpty()) {
    QByteArray dek;
    if (!unwrapDekWrap(dekObject.value(QStringLiteral("password")).toObject(), password, &dek))
      return false;
    QByteArray encKey;
    QByteArray macKey;
    deriveFromDek(dek, &encKey, &macKey);
    if (!decryptVaultContents(envelope, encKey, macKey, &secrets))
      return false;
    applyUnlockedVaultState(file, dek, envelope, secrets);
  } else {
    // v1 envelope: keys derive straight from the password. The PBKDF2
    // master becomes the DEK for a transparent in-place migration to v2
    // (content keys are HMACs of it under the same labels, so the
    // ciphertext/mac stay valid untouched).
    const QByteArray salt =
        QByteArray::fromBase64(envelope.value(QStringLiteral("salt")).toString().toLatin1());
    const int iterations = qBound(1, envelope.value(QStringLiteral("iterations")).toInt(100000), 2000000);
    QByteArray encKey;
    QByteArray macKey;
    deriveVaultKeys(password, salt, iterations, &encKey, &macKey);
    if (!decryptVaultContents(envelope, encKey, macKey, &secrets))
      return false;
    const QByteArray dek = pbkdf2Sha256(password.toUtf8(), salt, iterations, 32);
    QJsonObject migratedDek{{QStringLiteral("password"), makeDekWrap(password, dek)}};
    const QString token = secrets.value(QStringLiteral("websiteToken")).toString();
    if (!token.isEmpty())
      migratedDek[QStringLiteral("token")] = makeDekWrap(token, dek);
    QJsonObject migrated = envelope;
    migrated[QStringLiteral("dek")] = migratedDek;
    writeVaultEnvelopeObject(file, migrated);
    envelope = migrated;
    applyUnlockedVaultState(file, dek, envelope, secrets);
  }
  // Backfill the token wrap for v2 vaults created before a sign-in.
  const QString token = secrets.value(QStringLiteral("websiteToken")).toString();
  if (!token.isEmpty()
      && envelope.value(QStringLiteral("dek")).toObject().value(QStringLiteral("token")).toObject().isEmpty())
    syncTokenWrap(file, token);
  rememberUnlock(file, vaultState().dek);
  return true;
}

bool ensureVaultUnlocked(const QString &file)
{
  VaultState &st = vaultState();
  if (st.unlocked && st.file == file)
    return true;
  if (!QFileInfo::exists(vaultPathFor(file)) || !g_vaultPrompt)
    return false;
  if (tryRememberedUnlock(file))
    return true;
  for (int attempt = 0; attempt < 3; ++attempt) {
    QString password;
    if (!g_vaultPrompt(false, QStringLiteral("Unlock app keychain"), &password))
      return false;
    if (unlockVaultWithPassword(file, password))
      return true;
  }
  return false;
}

void wipeLegacySecrets(const QString &file)
{
  const QString dir = secretDirFor(file);
  for (const QFileInfo &info :
       QDir(dir).entryInfoList(QStringList{QStringLiteral("*.bin")}, QDir::Files))
    QFile::remove(info.absoluteFilePath());
  if (QFile::exists(file))
    QFile::remove(file);
}

bool createVaultWithSecrets(const QString &file, const QString &password,
                            const QJsonObject &secrets)
{
  if (password.isEmpty())
    return false;
  const QByteArray dek = vaultRandomBytes(32);
  const QByteArray salt = vaultRandomBytes(16);
  const int iterations = 100000;
  QByteArray encKey;
  QByteArray macKey;
  deriveFromDek(dek, &encKey, &macKey);
  const QJsonObject dekObject{{QStringLiteral("password"), makeDekWrap(password, dek)}};
  if (!writeVaultFile(file, secrets, salt, iterations, encKey, macKey, dekObject))
    return false;
  VaultState &st = vaultState();
  st.unlocked = true;
  st.file = file;
  st.salt = salt;
  st.iterations = iterations;
  st.dek = dek;
  st.encKey = encKey;
  st.macKey = macKey;
  st.cache = secrets;
  const QString token = secrets.value(QStringLiteral("websiteToken")).toString();
  if (!token.isEmpty())
    syncTokenWrap(file, token);
  rememberUnlock(file, dek);
  wipeLegacySecrets(file);
  return true;
}

// Legacy plaintext storage (per-secret .bin files + single-file migration),
// used when no vault exists / no prompt callback is registered.
QJsonObject loadLegacySecrets(const QString &file)
{
  const QString dir = secretDirFor(file);
  QHash<QString, QJsonValue> stored = readSecretFiles(dir);

  QFile legacy(file);
  if (legacy.exists() && legacy.open(QIODevice::ReadOnly)) {
    const QJsonObject legacySecrets = QJsonDocument::fromJson(legacy.readAll()).object();
    legacy.close();
    if (!legacySecrets.isEmpty() && ensureSecretDir(dir)) {
      bool complete = true;
      for (auto it = legacySecrets.constBegin(); it != legacySecrets.constEnd(); ++it) {
        if (!validSecretName(it.key())) {
          complete = false;
          continue;
        }
        if (stored.contains(it.key())) continue;
        if (writeSecretFile(dir, it.key(), it.value()))
          stored.insert(it.key(), it.value());
        else
          complete = false;
      }
      if (complete) QFile::remove(file);
    }
    for (auto it = legacySecrets.constBegin(); it != legacySecrets.constEnd(); ++it) {
      if (!stored.contains(it.key())) stored.insert(it.key(), it.value());
    }
  }

  QJsonObject result;
  for (auto it = stored.constBegin(); it != stored.constEnd(); ++it) result[it.key()] = it.value();
  return result;
}


} // namespace

QJsonObject SecretStore::load(const QString &file)
{
  if (QFileInfo::exists(vaultPathFor(file))) {
    if (!ensureVaultUnlocked(file))
      return {};
    return vaultState().cache;
  }
  return loadLegacySecrets(file);
}

bool SecretStore::save(const QJsonObject &secrets, const QString &file)
{
  VaultState &st = vaultState();
  if (QFileInfo::exists(vaultPathFor(file)) || (st.unlocked && st.file == file)) {
    if (!ensureVaultUnlocked(file))
      return false;
    QJsonObject dekObject;
    {
      QJsonObject envelope;
      if (readVaultJson(file, &envelope))
        dekObject = envelope.value(QStringLiteral("dek")).toObject();
    }
    if (!writeVaultFile(file, secrets, st.salt, st.iterations, st.encKey, st.macKey, dekObject))
      return false;
    st.cache = secrets;
    syncTokenWrap(file, secrets.value(QStringLiteral("websiteToken")).toString());
    wipeLegacySecrets(file);
    return true;
  }
  // First non-empty save with a prompt available: offer to create the
  // encrypted app keychain (declining falls through to legacy storage).
  bool anyValue = false;
  for (auto it = secrets.constBegin(); it != secrets.constEnd(); ++it) {
    const QJsonValue v = it.value();
    if ((!v.isString() || !v.toString().isEmpty()) && !v.isNull()
        && !(v.isObject() && v.toObject().isEmpty())) {
      anyValue = true;
      break;
    }
  }
  if (anyValue && g_vaultPrompt) {
    QString password;
    if (g_vaultPrompt(true, QStringLiteral("Create app keychain"), &password))
      return createVaultWithSecrets(file, password, secrets);
  }

  const QString dir = secretDirFor(file);
  if (!ensureSecretDir(dir)) return false;
  bool ok = true;
  QSet<QString> wanted;
  for (auto it = secrets.constBegin(); it != secrets.constEnd(); ++it) {
    if (!validSecretName(it.key())) continue;
    wanted.insert(it.key());
    if (!writeSecretFile(dir, it.key(), it.value())) ok = false;
  }
  for (const QString &existing : readSecretFiles(dir).keys()) {
    if (!wanted.contains(existing)) QFile::remove(QDir(dir).filePath(existing + QStringLiteral(".bin")));
  }
  if (QFile::exists(file)) QFile::remove(file); // superseded by per-secret files
  return ok;
}

bool SecretStore::vaultExists(const QString &file)
{
  return QFileInfo::exists(vaultPathFor(file));
}

bool SecretStore::vaultUnlocked(const QString &file)
{
  const VaultState &st = vaultState();
  return st.unlocked && st.file == file;
}

bool SecretStore::unlockVault(const QString &file, const QString &password)
{
  return unlockVaultWithPassword(file, password);
}

bool SecretStore::createVault(const QString &file, const QString &password)
{
  if (vaultExists(file))
    return unlockVaultWithPassword(file, password);
  return createVaultWithSecrets(file, password, loadLegacySecrets(file));
}

bool SecretStore::createVaultWithPrompt(const QString &file)
{
  if (vaultExists(file))
    return ensureVaultUnlocked(file);
  if (!g_vaultPrompt)
    return false;
  QString password;
  if (!g_vaultPrompt(true, QStringLiteral("Create app keychain"), &password))
    return false;
  return createVaultWithSecrets(file, password, loadLegacySecrets(file));
}

bool SecretStore::changeVaultPassword(const QString &file, const QString &newPassword)
{
  VaultState &st = vaultState();
  if (!st.unlocked || st.file != file || newPassword.isEmpty() || st.dek.isEmpty())
    return false;
  QJsonObject envelope;
  if (!readVaultJson(file, &envelope))
    return false;
  QJsonObject dekObject = envelope.value(QStringLiteral("dek")).toObject();
  if (dekObject.isEmpty())
    return false;
  dekObject[QStringLiteral("password")] = makeDekWrap(newPassword, st.dek);
  envelope[QStringLiteral("dek")] = dekObject;
  if (!writeVaultEnvelopeObject(file, envelope))
    return false;
  rememberUnlock(file, st.dek);
  return true;
}

void SecretStore::lockVault(const QString &file, bool forgetRemembered)
{
  VaultState &st = vaultState();
  if (st.file == file) {
    st.unlocked = false;
    st.dek.fill('\0');
    st.encKey.fill('\0');
    st.macKey.fill('\0');
    st.dek.clear();
    st.encKey.clear();
    st.macKey.clear();
    st.cache = QJsonObject();
    st.tokenWrapFor.clear();
  }
  if (forgetRemembered)
    clearRememberedUnlock(file);
}

bool SecretStore::vaultHasWebsiteTokenReset(const QString &file)
{
  QJsonObject envelope;
  if (!readVaultJson(file, &envelope))
    return false;
  return !envelope.value(QStringLiteral("dek"))
              .toObject()
              .value(QStringLiteral("token"))
              .toObject()
              .isEmpty();
}

bool SecretStore::vaultTokenUnwrapWorks(const QString &file, const QString &websiteToken)
{
  if (websiteToken.isEmpty())
    return false;
  QJsonObject envelope;
  if (!readVaultJson(file, &envelope))
    return false;
  QByteArray dek;
  return unwrapDekWrap(
      envelope.value(QStringLiteral("dek")).toObject().value(QStringLiteral("token")).toObject(),
      websiteToken, &dek);
}

bool SecretStore::resetVaultPasswordWithWebsiteToken(const QString &file,
                                                     const QString &websiteToken,
                                                     const QString &newPassword)
{
  if (websiteToken.isEmpty() || newPassword.isEmpty())
    return false;
  QJsonObject envelope;
  if (!readVaultJson(file, &envelope))
    return false;
  QJsonObject dekObject = envelope.value(QStringLiteral("dek")).toObject();
  QByteArray dek;
  if (!unwrapDekWrap(dekObject.value(QStringLiteral("token")).toObject(), websiteToken, &dek))
    return false;
  QByteArray encKey;
  QByteArray macKey;
  deriveFromDek(dek, &encKey, &macKey);
  QJsonObject secrets;
  if (!decryptVaultContents(envelope, encKey, macKey, &secrets))
    return false;
  dekObject[QStringLiteral("password")] = makeDekWrap(newPassword, dek);
  envelope[QStringLiteral("dek")] = dekObject;
  if (!writeVaultEnvelopeObject(file, envelope))
    return false;
  applyUnlockedVaultState(file, dek, envelope, secrets);
  rememberUnlock(file, dek);
  return true;
}

qint64 SecretStore::rememberedUnlockExpiryMs(const QString &file)
{
  const QJsonObject obj = readRememberJson(file);
  if (obj.isEmpty())
    return 0;
  const qint64 createdAt = qint64(obj.value(QStringLiteral("createdAt")).toDouble());
  const qint64 expiry = createdAt + kRememberWindowMs;
  return (createdAt > 0 && QDateTime::currentMSecsSinceEpoch() < expiry) ? expiry : 0;
}

void SecretStore::clearRememberedUnlock(const QString &file)
{
  QFile::remove(rememberPathFor(file));
}

void SecretStore::eraseVault(const QString &file)
{
  clearRememberedUnlock(file);
  QFile::remove(rememberKeyPathFor(file));
  QFile::remove(vaultPathFor(file));
  VaultState &st = vaultState();
  if (st.file == file) {
    st.unlocked = false;
    st.dek.fill('\0');
    st.encKey.fill('\0');
    st.macKey.fill('\0');
    st.dek.clear();
    st.encKey.clear();
    st.macKey.clear();
    st.cache = QJsonObject();
    st.tokenWrapFor.clear();
  }
}

void SecretStore::setVaultPrompt(
    std::function<bool(bool create, const QString &title, QString *out)> prompt)
{
  g_vaultPrompt = std::move(prompt);
}

QByteArray SecretStore::chacha20Xor(const QByteArray &key, const QByteArray &nonce, quint32 counter,
                                    const QByteArray &data)
{
  return chacha20Crypt(key, nonce, counter, data);
}

QString SecretStore::get(const QString &key, const QString &file)
{
  return load(file).value(key).toString();
}

void SecretStore::put(const QString &key, const QString &value, const QString &file)
{
  QJsonObject secrets = load(file);
  // load() returns {} both for "no secrets" and "vault exists but unlock
  // failed/cancelled". Saving from that state (after a second prompt in
  // save() succeeds) would overwrite every other secret and drop the
  // website-token wrap. Abort instead.
  if (vaultExists(file) && !vaultUnlocked(file)) return;
  const QString current = secrets.value(key).toString();
  if (current == value) return; // unchanged: skip the whole vault rewrite
  if (value.isEmpty()) secrets.remove(key);
  else secrets[key] = value;
  save(secrets, file);
}

// ------------------------------------------------------------------- proxy
namespace {

// Honours the bypass list (comma separated hosts, "*.corp.example", "corp.*").
class BypassProxyFactory : public QNetworkProxyFactory {
public:
  BypassProxyFactory(QNetworkProxy proxy, QStringList bypass)
      : proxy_(std::move(proxy)), bypass_(std::move(bypass)) {}

  QList<QNetworkProxy> queryProxy(const QNetworkProxyQuery &query) override
  {
    const QString host = query.peerHostName().toLower();
    for (const QString &entry : bypass_) {
      const QString pattern = entry.trimmed().toLower();
      if (pattern.isEmpty()) continue;
      bool match = false;
      if (pattern.startsWith(QLatin1Char('*'))) match = host.endsWith(pattern.mid(1));
      else if (pattern.endsWith(QLatin1Char('*'))) match = host.startsWith(pattern.left(pattern.size() - 1));
      else match = host == pattern || host.endsWith(QLatin1Char('.') + pattern);
      if (match) return {QNetworkProxy(QNetworkProxy::NoProxy)};
    }
    return {proxy_};
  }

private:
  QNetworkProxy proxy_;
  QStringList bypass_;
};

QScopedPointer<QNetworkProxyFactory> g_proxyFactory;

} // namespace

// Ported from the login card's "Network settings" action: the saved proxy
// applies to this app and to local agent traffic immediately.
void applyProxy(const AppSettings &settings)
{
  g_proxyFactory.reset();
  if (settings.proxyMode == QStringLiteral("none")) {
    QNetworkProxyFactory::setUseSystemConfiguration(false);
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    return;
  }
  if (settings.proxyMode != QStringLiteral("manual")) {
    QNetworkProxyFactory::setUseSystemConfiguration(true);
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::DefaultProxy));
    return;
  }
  const QUrl url(settings.proxyUrl);
  if (!url.isValid() || url.host().isEmpty()) {
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::DefaultProxy));
    return;
  }
  QNetworkProxy proxy(QNetworkProxy::HttpProxy, url.host(), quint16(url.port(8080)));
  if (!settings.proxyUser.isEmpty()) {
    proxy.setUser(settings.proxyUser);
    proxy.setPassword(SecretStore::get(QStringLiteral("proxyPassword"), paths::secretsFile()));
  }
  QStringList bypass;
  for (const QString &entry : settings.proxyBypass.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
    bypass << entry.trimmed();
  }
  if (bypass.isEmpty()) {
    QNetworkProxy::setApplicationProxy(proxy);
    return;
  }
  g_proxyFactory.reset(new BypassProxyFactory(proxy, bypass));
  QNetworkProxyFactory::setUseSystemConfiguration(false);
  QNetworkProxyFactory::setApplicationProxyFactory(g_proxyFactory.data());
}

} // namespace lazycoder
