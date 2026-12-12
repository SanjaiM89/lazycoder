#include "core/settings.h"

#include "core/theme.h"

#include "core/logger.h"
#include "core/paths.h"

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QNetworkProxy>
#include <QNetworkProxyFactory>
#include <QSaveFile>
#include <QScopedPointer>
#include <QSet>
#include <QUuid>
#include <QUrl>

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
  settings.animations = boolean(raw, "animations", settings.animations);
  settings.language = str(raw, "language", settings.language);
  settings.baseUrl = str(raw, "baseUrl", settings.baseUrl);
  settings.model = str(raw, "model", settings.model);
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
  settings.claudeApiKey = SecretStore::get(QStringLiteral("claudeApiKey"), paths::secretsFile());
  settings.namedSecrets = SecretStore::load(paths::secretsFile())
                              .value(QStringLiteral("secrets")).toObject();
  settings.opencodeApiKey = SecretStore::get(QStringLiteral("opencodeApiKey"), paths::secretsFile());
  settings.opencodeModel = str(raw, "opencodeModel", settings.opencodeModel);
  settings.antigravityModel = str(raw, "antigravityModel", settings.antigravityModel);
  settings.sendKey = str(raw, "sendKey", settings.sendKey);
  settings.sidebarWidth = integer(raw, "sidebarWidth", settings.sidebarWidth);
  settings.contextPanelWidth = integer(raw, "contextPanelWidth", settings.contextPanelWidth);
  settings.previewPanelWidth = integer(raw, "previewPanelWidth", settings.previewPanelWidth);
  settings.dockerPanelHeight = integer(raw, "dockerPanelHeight", settings.dockerPanelHeight);
  settings.onboarded = boolean(raw, "onboarded", settings.onboarded);
  settings.signedIn = boolean(raw, "signedIn", settings.signedIn);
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

  // Old aliases used by earlier builds.
  if (settings.theme == QStringLiteral("dark")) settings.theme = QStringLiteral("quantum-dark");
  if (settings.theme == QStringLiteral("light")) settings.theme = QStringLiteral("quantum-light");
  // Charcoal + void violet (quantum) is the default theme family now; saved
  // choices from the earlier defaults migrate to quantum.
  if (settings.theme == QStringLiteral("forest-dark") || settings.theme == QStringLiteral("blue-dark")
      || settings.theme == QStringLiteral("anderson-dark") || settings.theme == QStringLiteral("acid-dark")
      || settings.theme == QStringLiteral("bee-dark") || settings.theme == QStringLiteral("mint-dark")
      || settings.theme == QStringLiteral("parchment-dark") || settings.theme == QStringLiteral("system"))
    settings.theme = QStringLiteral("quantum-dark");
  if (settings.theme == QStringLiteral("forest-light") || settings.theme == QStringLiteral("blue-light")
      || settings.theme == QStringLiteral("anderson-light") || settings.theme == QStringLiteral("acid-light")
      || settings.theme == QStringLiteral("bee-light") || settings.theme == QStringLiteral("mint-light")
      || settings.theme == QStringLiteral("light-parchment"))
    settings.theme = QStringLiteral("quantum-light");

  settings.mcpServers = raw.value(QStringLiteral("mcpServers")).toObject();
  settings.extra_ = raw;
  settings.sanitize();
  return settings;
}


void AppSettings::sanitize()
{
  // settings.js update() validation, applied defensively on load instead of
  // throwing: unknown enums fall back, numbers clamp, strings truncate.
  if (!Theme::names().contains(theme)) theme = QStringLiteral("quantum-dark");
  while (baseUrl.endsWith(QLatin1Char('/'))) baseUrl.chop(1);
  model = model.trimmed().left(120);
  temperature = qBound(0.0, temperature, 2.0);
  maxTokens = qBound(128, maxTokens, 128000);
  fontSize = qBound(11, fontSize, 20);
  sidebarWidth = qBound(208, sidebarWidth, 420);
  if (contextPanelWidth > 0) contextPanelWidth = qBound(300, contextPanelWidth, 1400);
  if (previewPanelWidth > 0) previewPanelWidth = qBound(260, previewPanelWidth, 1400);
  dockerPanelHeight = qBound(160, dockerPanelHeight, 800);
  if (uiDensity != QStringLiteral("comfortable") && uiDensity != QStringLiteral("compact")) {
    uiDensity = QStringLiteral("comfortable");
  }
  if (sendKey != QStringLiteral("enter") && sendKey != QStringLiteral("mod-enter")) {
    sendKey = QStringLiteral("enter");
  }
  language = language.left(12);
  systemPrompt = systemPrompt.left(12000);
  if (reasoningEffort != QStringLiteral("auto") && reasoningEffort != QStringLiteral("low")
      && reasoningEffort != QStringLiteral("medium") && reasoningEffort != QStringLiteral("high")) {
    reasoningEffort = QStringLiteral("auto");
  }
  maxGoalRounds = qBound(1, maxGoalRounds, 50);
  maxToolRounds = qBound(1, maxToolRounds, 200);
  subagentDepth = qBound(0, subagentDepth, 5);
  maxLiveSubagents = qBound(1, maxLiveSubagents, 64);
  goalBlockedAfterRounds = qBound(1, goalBlockedAfterRounds, 50);
  profileName = profileName.trimmed().left(60);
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
  if (agentEngine != QStringLiteral("local") && agentEngine != QStringLiteral("claude")
      && agentEngine != QStringLiteral("opencode") && agentEngine != QStringLiteral("antigravity")
      && agentEngine != QStringLiteral("cli")) {
    agentEngine = QStringLiteral("local");
  }
  if (recentModels.size() > 8) recentModels.resize(8);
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
}

bool AppSettings::save(const QString &file) const
{
  SecretStore::put(QStringLiteral("claudeApiKey"), claudeApiKey, paths::secretsFile());
  SecretStore::put(QStringLiteral("opencodeApiKey"), opencodeApiKey, paths::secretsFile());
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
    QJsonObject all = SecretStore::load(paths::secretsFile());
    all[QStringLiteral("secrets")] = cleaned;
    SecretStore::save(all, paths::secretsFile());
  }
  QJsonObject raw = extra_;
  raw[QStringLiteral("schemaVersion")] = 2;
  raw[QStringLiteral("theme")] = theme;
  raw[QStringLiteral("fontSize")] = fontSize;
  raw[QStringLiteral("uiDensity")] = uiDensity;
  raw[QStringLiteral("animations")] = animations;
  raw[QStringLiteral("language")] = language;
  raw[QStringLiteral("baseUrl")] = baseUrl;
  raw[QStringLiteral("model")] = model;
  raw[QStringLiteral("temperature")] = temperature;
  raw[QStringLiteral("maxTokens")] = maxTokens;
  raw[QStringLiteral("systemPrompt")] = systemPrompt;
  raw[QStringLiteral("workspaceInstructions")] = workspaceInstructions;
  raw[QStringLiteral("readBeforeEdit")] = readBeforeEdit;
  raw[QStringLiteral("memoryBank")] = memoryBank;
  raw[QStringLiteral("commandRules")] = commandRules;
  raw[QStringLiteral("formatCommands")] = formatCommands;
  raw[QStringLiteral("diagnoseCommands")] = QJsonArray::fromStringList(diagnoseCommands);
  raw[QStringLiteral("reasoningEffort")] = reasoningEffort;
  raw[QStringLiteral("recentModels")] = QJsonArray::fromStringList(recentModels);
  raw[QStringLiteral("enableTools")] = enableTools;
  {
    QJsonArray toolNames;
    for (const QString &name : tools) toolNames.append(name);
    raw[QStringLiteral("tools")] = toolNames;
  }
  raw[QStringLiteral("sandbox")] = sandbox;
  raw[QStringLiteral("sandboxMasks")] = QJsonArray::fromStringList(sandboxMasks);
  raw[QStringLiteral("projectScripts")] = projectScripts;
  raw[QStringLiteral("subagents")] = subagents;
  raw[QStringLiteral("subagentDepth")] = subagentDepth;
  raw[QStringLiteral("maxLiveSubagents")] = maxLiveSubagents;
  raw[QStringLiteral("acpHost")] = acpHost;
  raw[QStringLiteral("maxToolRounds")] = maxToolRounds;
  raw[QStringLiteral("maxGoalRounds")] = maxGoalRounds;
  raw[QStringLiteral("goalBlockedAfterRounds")] = goalBlockedAfterRounds;
  raw[QStringLiteral("agentEngine")] = agentEngine;
  raw[QStringLiteral("cliEngineCommand")] = cliEngineCommand;
  raw[QStringLiteral("claudePath")] = claudePath;
  raw[QStringLiteral("opencodePath")] = opencodePath;
  raw[QStringLiteral("antigravityPath")] = antigravityPath;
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
  raw[QStringLiteral("dockerPanelHeight")] = dockerPanelHeight;
  raw[QStringLiteral("onboarded")] = onboarded;
  raw[QStringLiteral("signedIn")] = signedIn;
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

  QDir().mkpath(QFileInfo(file).absolutePath());
  QSaveFile out(file);
  if (!out.open(QIODevice::WriteOnly)) return false;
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
    if (!doc.isEmpty()) result.insert(info.baseName(), doc.first());
  }
  return result;
}

} // namespace

QJsonObject SecretStore::load(const QString &file)
{
  const QString dir = secretDirFor(file);
  QHash<QString, QJsonValue> stored = readSecretFiles(dir);

  // One-time migration from the legacy single-file JSON store.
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

bool SecretStore::save(const QJsonObject &secrets, const QString &file)
{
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

QString SecretStore::get(const QString &key, const QString &file)
{
  return load(file).value(key).toString();
}

void SecretStore::put(const QString &key, const QString &value, const QString &file)
{
  QJsonObject secrets = load(file);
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
