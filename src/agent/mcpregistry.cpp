#include "agent/mcpregistry.h"

#include "agent/ed25519verify.h"
#include "core/paths.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

namespace lazycoder {

namespace {

// Compiled-in Ed25519 public key for key id "lazycoder-registry-2026-01".
// The matching private key lives outside the repository and is only used by
// registry/scripts/publish.mjs.
constexpr char kRegistryPublicKeyHex[] =
    "b7993f03646604ce2a1a60811379e9580ad208330b27c01a3cdfc61f800061bb";
constexpr char kRegistryKeyId[] = "lazycoder-registry-2026-01";

QString currentPlatformName()
{
#if defined(Q_OS_WIN)
  return QStringLiteral("windows");
#elif defined(Q_OS_MAC)
  return QStringLiteral("macos");
#else
  return QStringLiteral("linux");
#endif
}

QStringList stringListFromJson(const QJsonValue &value)
{
  QStringList out;
  for (const QJsonValue &item : value.toArray()) {
    if (item.isString()) out << item.toString();
  }
  return out;
}

QString quoteCommandArg(const QString &arg)
{
  if (arg.isEmpty()) return QStringLiteral("\"\"");
  const bool needsQuotes = arg.contains(QLatin1Char(' ')) || arg.contains(QLatin1Char('\t'))
      || arg.contains(QLatin1Char('"'));
  if (!needsQuotes) return arg;
  QString escaped = arg;
  escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
  return QLatin1Char('"') + escaped + QLatin1Char('"');
}

QString editorProcessName(const QString &editor)
{
  return editor.trimmed().toLower();
}

bool commandExists(const QString &name)
{
  return !QStandardPaths::findExecutable(name).isEmpty();
}

bool robloxCommandInstalled()
{
#if defined(Q_OS_WIN)
  const QString local = qEnvironmentVariable("LOCALAPPDATA");
  return !local.isEmpty() && QFileInfo::exists(local + QStringLiteral("/Roblox/mcp.bat"));
#elif defined(Q_OS_MAC)
  return QFileInfo::exists(QStringLiteral("/Applications/RobloxStudio.app/Contents/MacOS/StudioMCP"));
#else
  return false;
#endif
}

QString processBaseName(QString value)
{
  value = value.trimmed();
  if (value.startsWith(QLatin1Char('"')) && value.endsWith(QLatin1Char('"')))
    value = value.mid(1, value.size() - 2);
  const int slash = qMax(value.lastIndexOf(QLatin1Char('/')),
                         value.lastIndexOf(QLatin1Char('\\')));
  if (slash >= 0) value = value.mid(slash + 1);
  value = value.trimmed().toLower();
  if (value.endsWith(QStringLiteral(".exe"))) value.chop(4);
  return value;
}

bool processMatchesEditor(const QString &editor, const QString &name, const QString &cmdline)
{
  const QString want = editorProcessName(editor);
  const QString comm = processBaseName(name);
  const QString cmd = cmdline.toLower();
  const QString cmdBase = processBaseName(
      cmdline.section(QLatin1Char(' '), 0, 0, QString::SectionSkipEmpty));
  if (want == QStringLiteral("blender"))
    return comm == QStringLiteral("blender") || cmdBase == QStringLiteral("blender")
        || cmd.contains(QStringLiteral("/blender "));
  if (want == QStringLiteral("unity"))
    return comm == QStringLiteral("unity") || comm.contains(QStringLiteral("unityeditor"))
        || cmdBase == QStringLiteral("unity")
        || cmd.contains(QStringLiteral("/editor/unity"));
  if (want == QStringLiteral("unreal"))
    return comm.contains(QStringLiteral("unrealeditor"))
        || cmd.contains(QStringLiteral("unrealeditor"));
  if (want == QStringLiteral("godot"))
    return comm == QStringLiteral("godot") || comm.startsWith(QStringLiteral("godot"))
        || cmdBase.startsWith(QStringLiteral("godot"))
        || cmd.contains(QStringLiteral("/godot ")) || cmd.endsWith(QStringLiteral("/godot"));
  if (want == QStringLiteral("roblox"))
    return comm.contains(QStringLiteral("robloxstudiomcp"))
        || comm.contains(QStringLiteral("robloxstudio"))
        || cmd.contains(QStringLiteral("studiomcp")) || cmd.contains(QStringLiteral("robloxstudio"));
  return comm.contains(want);
}

bool processListHasEditor(const QString &editor)
{
#if defined(Q_OS_LINUX)
  const QDir proc(QStringLiteral("/proc"));
  const QStringList pids = proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
  for (const QString &pid : pids) {
    bool numeric = false;
    pid.toInt(&numeric);
    if (!numeric) continue;
    QFile commFile(proc.filePath(pid + QStringLiteral("/comm")));
    QString comm;
    if (commFile.open(QIODevice::ReadOnly)) comm = QString::fromUtf8(commFile.readAll());
    QFile cmdFile(proc.filePath(pid + QStringLiteral("/cmdline")));
    QString cmd;
    if (cmdFile.open(QIODevice::ReadOnly)) {
      cmd = QString::fromUtf8(cmdFile.readAll());
      cmd.replace(QLatin1Char('\0'), QLatin1Char(' '));
    }
    if (processMatchesEditor(editor, comm, cmd)) return true;
  }
  return false;
#else
#if defined(Q_OS_WIN)
  QProcess ps;
  ps.start(QStringLiteral("tasklist"), {QStringLiteral("/FO"), QStringLiteral("CSV"),
                                        QStringLiteral("/NH")});
  const bool csv = true;
#else
  QProcess ps;
  ps.start(QStringLiteral("ps"), {QStringLiteral("-axo"), QStringLiteral("comm")});
  const bool csv = false;
#endif
  if (!ps.waitForFinished(1500)) {
    ps.kill();
    ps.waitForFinished(200);
    return false;
  }
  return mcpProcessListContainsEditor(editor, QString::fromUtf8(ps.readAllStandardOutput()), csv);
#endif
}

} // namespace

bool mcpProcessListContainsEditor(const QString &editor, const QString &processList,
                                  bool windowsTasklistCsv)
{
  for (const QString &rawLine : processList.split(QLatin1Char('\n'))) {
    const QString line = rawLine.trimmed();
    if (line.isEmpty()) continue;
    if (windowsTasklistCsv) {
      // tasklist CSV: the first field is the quoted image name.
      QString name;
      if (line.startsWith(QLatin1Char('"'))) {
        const int close = line.indexOf(QLatin1Char('"'), 1);
        name = close > 1 ? line.mid(1, close - 1) : line;
      } else {
        name = line.section(QLatin1Char(','), 0, 0);
      }
      if (processMatchesEditor(editor, name, QString())) return true;
    } else if (processMatchesEditor(editor, line, line)) {
      return true;
    }
  }
  return false;
}

bool isMcpEditorRunning(const QString &editor)
{
  if (editor.trimmed().isEmpty()) return false;
  return processListHasEditor(editor);
}

QString mcpPrereqGuidance(const QString &code)
{
  if (code == QStringLiteral("node"))
    return QStringLiteral("Install Node.js 18+ (provides node and npx), then restart LazyCode or reopen Settings.");
  if (code == QStringLiteral("uv"))
    return QStringLiteral("Install uv (provides uv and uvx), then restart LazyCode or reopen Settings.");
  if (code == QStringLiteral("docker"))
    return QStringLiteral("Install and start Docker Desktop/Engine, then reopen Settings.");
  if (code == QStringLiteral("unity-cli"))
    return QStringLiteral("Install the Unity CLI (Unity 6.0 LTS+), then run `unity pipeline install`.");
  if (code == QStringLiteral("platform"))
    return QStringLiteral("This connector is not supported on your operating system.");
  if (code == QStringLiteral("editor-open"))
    return QStringLiteral("Open the editor application, then retry.");
  if (code == QStringLiteral("blender"))
    return QStringLiteral("Install Blender 5.1 or newer and the Blender Lab MCP add-on.");
  if (code == QStringLiteral("unity"))
    return QStringLiteral("Install Unity 6.0 LTS or newer and open your project.");
  if (code == QStringLiteral("unreal"))
    return QStringLiteral("Install Unreal Engine 5.8 or newer, enable the Unreal MCP plugin, and open your project.");
  if (code == QStringLiteral("godot"))
    return QStringLiteral("Install Godot 4.x and open your project (optionally set GODOT_PATH).");
  if (code == QStringLiteral("roblox"))
    return QStringLiteral("Install the latest Roblox Studio and enable Enable Studio as MCP server.");
  return QStringLiteral("Install prerequisite: %1").arg(code);
}

McpPrereqReport checkMcpPrerequisites(
    const McpRegistryEntry &entry,
    const std::function<bool(const QString &editorName)> &editorRunning)
{
  McpPrereqReport report;
  auto editorIsRunning = [&](const QString &editor) {
    if (editorRunning) return editorRunning(editor);
    return isMcpEditorRunning(editor);
  };
  auto addMissing = [&report](const QString &code, const QString &guidance) {
    if (report.missing.contains(code)) return;
    report.missing << code;
    report.guidance << guidance;
  };
  if (!entry.supportsCurrentPlatform()) {
    addMissing(QStringLiteral("platform"), mcpPrereqGuidance(QStringLiteral("platform")));
    return report;
  }
  for (const QString &code : entry.prerequisites) {
    if (code == QStringLiteral("node")) {
      if (!commandExists(QStringLiteral("node")) || !commandExists(QStringLiteral("npx")))
        addMissing(code, mcpPrereqGuidance(code));
    } else if (code == QStringLiteral("uv")) {
      if (!commandExists(QStringLiteral("uv")) || !commandExists(QStringLiteral("uvx")))
        addMissing(code, mcpPrereqGuidance(code));
    } else if (code == QStringLiteral("docker")) {
      if (!commandExists(QStringLiteral("docker"))) addMissing(code, mcpPrereqGuidance(code));
    } else if (code == QStringLiteral("unity-cli")) {
      if (!commandExists(QStringLiteral("unity"))) addMissing(code, mcpPrereqGuidance(code));
    } else if (code == QStringLiteral("editor-open")) {
      if (entry.editor.isEmpty() || !editorIsRunning(entry.editor)) {
        const QString name = entry.editor.isEmpty() ? QStringLiteral("the editor") : entry.name;
        addMissing(code, QStringLiteral("Open %1 and keep it running while connecting.").arg(name));
      }
    } else if (code == QStringLiteral("blender")) {
      if (!editorIsRunning(QStringLiteral("blender")) && !commandExists(QStringLiteral("blender")))
        addMissing(code, mcpPrereqGuidance(code));
    } else if (code == QStringLiteral("unity")) {
      if (!editorIsRunning(QStringLiteral("unity")))
        addMissing(code, mcpPrereqGuidance(code));
    } else if (code == QStringLiteral("unreal")) {
      if (!editorIsRunning(QStringLiteral("unreal")))
        addMissing(code, mcpPrereqGuidance(code));
    } else if (code == QStringLiteral("godot")) {
      if (!editorIsRunning(QStringLiteral("godot")) && !commandExists(QStringLiteral("godot")))
        addMissing(code, mcpPrereqGuidance(code));
    } else if (code == QStringLiteral("roblox")) {
      if (!editorIsRunning(QStringLiteral("roblox")) && !robloxCommandInstalled())
        addMissing(code, mcpPrereqGuidance(code));
    } else {
      // Unknown prerequisite codes stay visible rather than silently passing.
      if (!commandExists(code)) addMissing(code, mcpPrereqGuidance(code));
    }
  }
  return report;
}

McpRegistryEntry McpRegistryEntry::fromJson(const QJsonObject &obj)
{
  McpRegistryEntry e;
  e.raw = obj;
  e.id = obj.value(QStringLiteral("id")).toString();
  e.name = obj.value(QStringLiteral("name")).toString();
  e.vendor = obj.value(QStringLiteral("vendor")).toString();
  e.category = obj.value(QStringLiteral("category")).toString();
  e.description = obj.value(QStringLiteral("description")).toString();
  e.type = obj.value(QStringLiteral("type")).toString();
  e.auth = obj.value(QStringLiteral("auth")).toString();
  e.availability = obj.value(QStringLiteral("availability")).toString();
  e.editor = obj.value(QStringLiteral("editor")).toString();
  e.icon = obj.value(QStringLiteral("icon")).toString();
  e.command = obj.value(QStringLiteral("command")).toString();
  e.args = stringListFromJson(obj.value(QStringLiteral("args")));
  e.commandByPlatform = obj.value(QStringLiteral("commandByPlatform")).toObject();
  e.url = obj.value(QStringLiteral("url")).toString();
  e.transport = obj.value(QStringLiteral("transport")).toString();
  e.prerequisites = stringListFromJson(obj.value(QStringLiteral("prerequisites")));
  e.fields = obj.value(QStringLiteral("fields")).toArray();
  e.env = obj.value(QStringLiteral("env")).toObject();
  e.setup = stringListFromJson(obj.value(QStringLiteral("setup")));
  e.platforms = stringListFromJson(obj.value(QStringLiteral("platforms")));
  e.keywords = stringListFromJson(obj.value(QStringLiteral("keywords")));
  e.links = obj.value(QStringLiteral("links")).toArray();
  e.alternatives = obj.value(QStringLiteral("alternatives")).toArray();
  e.apiKeyUrl = obj.value(QStringLiteral("apiKeyUrl")).toString();
  e.safety = obj.value(QStringLiteral("safety")).toString();
  e.testConnection = obj.value(QStringLiteral("testConnection")).toString();
  e.sourceDocs = obj.value(QStringLiteral("sourceDocs")).toString();
  e.verified = obj.value(QStringLiteral("verified")).toBool(false);
  return e;
}

bool McpRegistryEntry::supportsCurrentPlatform() const
{
  if (platforms.isEmpty()) return true;
  return platforms.contains(currentPlatformName());
}

void McpRegistryEntry::commandForCurrentPlatform(QString *commandOut, QStringList *argsOut) const
{
  QString command = this->command;
  QStringList commandArgs = args;
  const QJsonValue platformValue = commandByPlatform.value(currentPlatformName());
  if (platformValue.isObject()) {
    const QJsonObject platform = platformValue.toObject();
    const QString overrideCommand = platform.value(QStringLiteral("command")).toString();
    if (!overrideCommand.isEmpty()) {
      command = overrideCommand;
      commandArgs = stringListFromJson(platform.value(QStringLiteral("args")));
    }
  }
  if (commandOut) *commandOut = command;
  if (argsOut) *argsOut = commandArgs;
}

QJsonObject McpRegistryEntry::buildServerConfig(const QJsonObject &fieldValues, QString *error,
                                                QString *displayCommand) const
{
  auto fail = [error](const QString &message) {
    if (error) *error = message;
    return QJsonObject{};
  };
  if (error) error->clear();
  if (availability == QStringLiteral("needs-setup") || type == QStringLiteral("template")) {
    return fail(QStringLiteral("%1 needs manual setup: LazyCode cannot reuse another app's OAuth "
                               "flow or guess the server endpoint.").arg(name));
  }
  if (!supportsCurrentPlatform()) {
    return fail(QStringLiteral("%1 is not supported on this operating system.").arg(name));
  }
  if (type == QStringLiteral("remote") && url.trimmed().isEmpty()) {
    return fail(QStringLiteral("%1 has no verified remote URL.").arg(name));
  }
  if (type == QStringLiteral("stdio") && command.trimmed().isEmpty()) {
    return fail(QStringLiteral("%1 has no verified command.").arg(name));
  }

  QString command;
  QStringList args;
  commandForCurrentPlatform(&command, &args);
  QJsonObject env = this->env;
  QJsonObject headers;
  QStringList secretHeaders;

  for (const QJsonValue &fieldValue : fields) {
    const QJsonObject field = fieldValue.toObject();
    const QString key = field.value(QStringLiteral("key")).toString();
    if (key.isEmpty()) continue;
    const QString label = field.value(QStringLiteral("label")).toString(key);
    const QString into = field.value(QStringLiteral("into")).toString();
    const bool required = field.value(QStringLiteral("required")).toBool(false);
    const bool secret = field.value(QStringLiteral("secret")).toBool(false);
    const QString value = fieldValues.value(key).toString().trimmed();
    if (required && value.isEmpty()) {
      return fail(QStringLiteral("Enter %1 for %2.").arg(label.toLower(), name));
    }
    if (into == QStringLiteral("env")) {
      if (!value.isEmpty()) env.insert(key, value);
    } else if (into == QStringLiteral("args")) {
      const QString token = QStringLiteral("{") + key + QStringLiteral("}");
      bool replaced = false;
      for (QString &arg : args) {
        if (arg.contains(token)) {
          arg.replace(token, value);
          replaced = true;
        }
      }
      if (!replaced && !value.isEmpty()) args << value;
    } else if (into == QStringLiteral("header")) {
      if (!value.isEmpty()) {
        headers.insert(key, value);
        if (secret) secretHeaders << key;
      }
    }
  }

  QJsonObject config;
  if (type == QStringLiteral("remote")) {
    config.insert(QStringLiteral("url"), url);
    if (!transport.isEmpty() && transport != QStringLiteral("http"))
      config.insert(QStringLiteral("transport"), transport);
    if (auth == QStringLiteral("oauth")) {
      config.insert(QStringLiteral("authType"), QStringLiteral("oauth"));
      config.insert(QStringLiteral("oauthVendor"), vendor);
    } else if (auth == QStringLiteral("api-key")) {
      config.insert(QStringLiteral("authType"), QStringLiteral("api-key"));
      if (!apiKeyUrl.isEmpty()) config.insert(QStringLiteral("apiKeyUrl"), apiKeyUrl);
    }
    if (!headers.isEmpty()) config.insert(QStringLiteral("headers"), headers);
    if (!secretHeaders.isEmpty()) {
      QJsonArray names;
      for (const QString &name : secretHeaders) names.append(name);
      config.insert(QStringLiteral("secretHeaders"), names);
    }
  } else {
    config.insert(QStringLiteral("command"), command);
    QJsonArray argArray;
    for (const QString &arg : args) argArray.append(arg);
    config.insert(QStringLiteral("args"), argArray);
    if (!env.isEmpty()) config.insert(QStringLiteral("env"), env);
  }
  config.insert(QStringLiteral("registryId"), id);

  if (displayCommand) {
    QStringList parts;
    if (type == QStringLiteral("remote")) {
      parts << QStringLiteral("HTTP") << url;
    } else {
      parts << quoteCommandArg(command);
      for (const QString &arg : args) parts << quoteCommandArg(arg);
    }
    *displayCommand = parts.join(QLatin1Char(' '));
  }
  if (error) error->clear();
  return config;
}

QString McpRegistryVerifier::expectedKeyId()
{
  return QString::fromLatin1(kRegistryKeyId);
}

QByteArray McpRegistryVerifier::compiledPublicKey()
{
  return QByteArray::fromHex(kRegistryPublicKeyHex);
}

QString McpRegistryVerifier::sha256Hex(const QByteArray &bytes)
{
  return QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QByteArray McpRegistryVerifier::canonicalPayload(const QJsonObject &manifest)
{
  const int schemaVersion = manifest.value(QStringLiteral("schemaVersion")).toInt();
  const QString generatedAt = manifest.value(QStringLiteral("generatedAt")).toString();
  const QString keyId = manifest.value(QStringLiteral("keyId")).toString();
  const QJsonObject files = manifest.value(QStringLiteral("files")).toObject();
  QStringList paths = files.keys();
  paths.sort();
  QString payload;
  payload += QStringLiteral("lazycoder-mcp-registry-v1\n");
  payload += QString::number(schemaVersion) + QLatin1Char('\n');
  payload += generatedAt + QLatin1Char('\n');
  payload += keyId + QLatin1Char('\n');
  for (const QString &path : paths) {
    payload += path + QLatin1Char('\t') + files.value(path).toString() + QLatin1Char('\n');
  }
  return payload.toUtf8();
}

QJsonObject McpRegistryVerifier::parseManifest(const QByteArray &manifestBytes)
{
  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(manifestBytes, &parseError);
  if (parseError.error != QJsonParseError::NoError || !doc.isObject()) return QJsonObject{};
  return doc.object();
}

bool McpRegistryVerifier::verifyManifest(const QByteArray &manifestBytes, const QByteArray &publicKey,
                                         const QString &expectedKeyId, QString *error,
                                         QJsonObject *manifestOut)
{
  auto fail = [error](const QString &message) {
    if (error) *error = message;
    return false;
  };
  const QJsonObject manifest = parseManifest(manifestBytes);
  if (manifest.isEmpty()) return fail(QStringLiteral("Registry manifest is not a JSON object."));
  if (manifest.value(QStringLiteral("schemaVersion")).toInt() != 1)
    return fail(QStringLiteral("Unsupported registry manifest schemaVersion."));
  const QString keyId = manifest.value(QStringLiteral("keyId")).toString();
  if (keyId.isEmpty()) return fail(QStringLiteral("Registry manifest is missing keyId."));
  if (!expectedKeyId.isEmpty() && keyId != expectedKeyId)
    return fail(QStringLiteral("Registry manifest was signed with an unexpected key id (%1).").arg(keyId));
  if (manifest.value(QStringLiteral("generatedAt")).toString().isEmpty())
    return fail(QStringLiteral("Registry manifest is missing generatedAt."));
  const QJsonValue filesValue = manifest.value(QStringLiteral("files"));
  if (!filesValue.isObject())
    return fail(QStringLiteral("Registry manifest is missing file hashes."));
  const QJsonObject files = filesValue.toObject();
  static const QRegularExpression hashPattern(QStringLiteral("^[0-9a-f]{64}$"));
  for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
    if (it.key().isEmpty() || it.key().startsWith(QLatin1Char('/'))
        || it.key().contains(QStringLiteral("..")) || it.key().contains(QLatin1Char('\\'))) {
      return fail(QStringLiteral("Registry manifest contains an unsafe file path."));
    }
    if (!it.value().isString() || !hashPattern.match(it.value().toString()).hasMatch())
      return fail(QStringLiteral("Registry manifest contains an invalid hash for %1.").arg(it.key()));
  }
  const QByteArray signature = manifest.value(QStringLiteral("signature")).toString().toLatin1();
  if (signature.isEmpty()) return fail(QStringLiteral("Registry manifest is not signed."));
  const QByteArray payload = canonicalPayload(manifest);
  if (!verifyEd25519(payload, signature, publicKey))
    return fail(QStringLiteral("Registry manifest signature verification failed."));
  if (manifestOut) *manifestOut = manifest;
  if (error) error->clear();
  return true;
}

bool McpRegistryVerifier::verifyFile(const QByteArray &bytes, const QJsonObject &manifest,
                                     const QString &path, QString *error)
{
  const QJsonObject files = manifest.value(QStringLiteral("files")).toObject();
  const QString expected = files.value(path).toString();
  if (expected.isEmpty()) {
    if (error) *error = QStringLiteral("Registry manifest does not list %1.").arg(path);
    return false;
  }
  const QString actual = sha256Hex(bytes);
  if (actual != expected) {
    if (error) *error = QStringLiteral("Registry file failed hash verification: %1").arg(path);
    return false;
  }
  if (error) error->clear();
  return true;
}

McpRegistryClient::McpRegistryClient(QObject *parent)
    : QObject(parent), cacheDir_(paths::registryCacheDir())
{
}

McpRegistryClient::~McpRegistryClient() = default;

bool McpRegistryClient::acceptableUrl(const QUrl &url) const
{
  if (!url.isValid() || url.host().isEmpty()) return false;
  const QString scheme = url.scheme().toLower();
  if (scheme == QStringLiteral("https")) return true;
  if (scheme != QStringLiteral("http")) return false;
  const QString host = url.host().toLower();
  return host == QStringLiteral("localhost") || host == QStringLiteral("127.0.0.1")
      || host == QStringLiteral("::1");
}

QString McpRegistryClient::cachePath(const QString &relative) const
{
  if (relative.isEmpty() || relative.startsWith(QLatin1Char('/'))
      || relative.contains(QStringLiteral("..")) || relative.contains(QLatin1Char('\\')))
    return QString();
  return cacheDir_.isEmpty() ? QString() : cacheDir_ + QLatin1Char('/') + relative;
}

bool McpRegistryClient::readCache(const QString &relative, QByteArray *bytes,
                                  QByteArray *etag) const
{
  const QString path = cachePath(relative);
  if (path.isEmpty()) return false;
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return false;
  const QByteArray data = file.readAll();
  if (data.isEmpty()) return false;
  if (bytes) *bytes = data;
  if (etag) {
    QFile etagFile(path + QStringLiteral(".etag"));
    if (etagFile.open(QIODevice::ReadOnly)) *etag = etagFile.readAll().trimmed();
    else etag->clear();
  }
  return true;
}

void McpRegistryClient::writeCache(const QString &relative, const QByteArray &bytes,
                                   const QByteArray &etag) const
{
  const QString path = cachePath(relative);
  if (path.isEmpty()) return;
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  if (file.open(QIODevice::WriteOnly)) file.write(bytes);
  QFile etagFile(path + QStringLiteral(".etag"));
  if (etagFile.open(QIODevice::WriteOnly)) etagFile.write(etag);
}

bool McpRegistryClient::loadBundled(QString *error)
{
  QFile manifestFile(QStringLiteral(":/resources/registry/manifest.json"));
  QFile catalogFile(QStringLiteral(":/resources/registry/v1/catalog.json"));
  if (!manifestFile.open(QIODevice::ReadOnly) || !catalogFile.open(QIODevice::ReadOnly)) {
    const QString message = QStringLiteral("Bundled MCP registry snapshot is missing.");
    if (error) *error = message;
    lastError_ = message;
    return false;
  }
  const QByteArray manifestBytes = manifestFile.readAll();
  const QByteArray catalogBytes = catalogFile.readAll();
  QJsonObject manifest;
  QString verifyError;
  if (!McpRegistryVerifier::verifyManifest(manifestBytes, McpRegistryVerifier::compiledPublicKey(),
                                           McpRegistryVerifier::expectedKeyId(), &verifyError,
                                           &manifest)) {
    if (error) *error = verifyError;
    lastError_ = verifyError;
    return false;
  }
  if (!McpRegistryVerifier::verifyFile(catalogBytes, manifest, QStringLiteral("v1/catalog.json"),
                                       &verifyError)) {
    if (error) *error = verifyError;
    lastError_ = verifyError;
    return false;
  }
  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(catalogBytes, &parseError);
  if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
    const QString message = QStringLiteral("Bundled MCP registry catalog is not valid JSON.");
    if (error) *error = message;
    lastError_ = message;
    return false;
  }
  manifest_ = manifest;
  applyCatalog(doc.object());
  offline_ = true;
  loaded_ = true;
  setStatus(QStringLiteral("Offline — using bundled catalog"));
  emit changed();
  if (error) error->clear();
  return true;
}

void McpRegistryClient::applyPage(const QJsonObject &page, int pageNumber)
{
  if (pageNumber == 1) {
    pagesByNumber_.clear();
    catalogLoaded_ = false;
  }
  QVector<McpRegistryEntry> pageEntries;
  for (const QJsonValue &value : page.value(QStringLiteral("entries")).toArray()) {
    if (!value.isObject()) continue;
    const McpRegistryEntry entry = McpRegistryEntry::fromJson(value.toObject());
    if (!entry.id.isEmpty()) pageEntries.append(entry);
  }
  pagesByNumber_.insert(pageNumber, pageEntries);
  total_ = page.value(QStringLiteral("total")).toInt(entries_.size());
  pages_ = qMax(1, page.value(QStringLiteral("pages")).toInt(1));
  currentPage_ = qMax(currentPage_, pageNumber);

  // Rebuild the visible entries in page order so lazy pages append naturally.
  QList<int> loadedPages = pagesByNumber_.keys();
  std::sort(loadedPages.begin(), loadedPages.end());
  entries_.clear();
  for (int number : loadedPages) {
    const QVector<McpRegistryEntry> &list = pagesByNumber_[number];
    for (const McpRegistryEntry &entry : list) entries_.append(entry);
  }
  indexById_.clear();
  for (int i = 0; i < entries_.size(); ++i) indexById_.insert(entries_.at(i).id, i);
  loaded_ = true;
  emit changed();
}

void McpRegistryClient::applyCatalog(const QJsonObject &catalog)
{
  entries_.clear();
  for (const QJsonValue &value : catalog.value(QStringLiteral("entries")).toArray()) {
    if (!value.isObject()) continue;
    const McpRegistryEntry entry = McpRegistryEntry::fromJson(value.toObject());
    if (!entry.id.isEmpty()) entries_.append(entry);
  }
  indexById_.clear();
  for (int i = 0; i < entries_.size(); ++i) indexById_.insert(entries_.at(i).id, i);
  total_ = entries_.size();
  pages_ = qMax(1, (total_ + kDefaultPageSize - 1) / kDefaultPageSize);
  currentPage_ = pages_;
  catalogLoaded_ = true;
  loaded_ = true;
}

McpRegistryEntry McpRegistryClient::entry(const QString &id) const
{
  const auto it = indexById_.constFind(id);
  if (it == indexById_.constEnd() || it.value() < 0 || it.value() >= entries_.size())
    return McpRegistryEntry{};
  return entries_.at(it.value());
}

QVector<McpRegistryEntry> McpRegistryClient::filter(const QString &query,
                                                     const QString &category) const
{
  const QString needle = query.trimmed().toLower();
  const QString categoryFilter = category.trimmed();
  const bool allCategories = categoryFilter.isEmpty()
      || categoryFilter.compare(QStringLiteral("All"), Qt::CaseInsensitive) == 0;
  QVector<McpRegistryEntry> out;
  for (const McpRegistryEntry &entry : entries_) {
    if (!allCategories && entry.category != categoryFilter) continue;
    if (!needle.isEmpty()) {
      const QString haystack = QStringList{entry.name, entry.id, entry.vendor, entry.description,
                                           entry.keywords.join(QLatin1Char(' '))}
                                   .join(QLatin1Char(' ')).toLower();
      if (!haystack.contains(needle)) continue;
    }
    out.append(entry);
  }
  return out;
}

void McpRegistryClient::setStatus(const QString &status)
{
  if (status_ == status) return;
  status_ = status;
  emit statusChanged(status);
}

void McpRegistryClient::httpGet(const QString &path, const QByteArray &ifNoneMatch,
                                std::function<void(const HttpResult &)> callback)
{
  HttpResult immediate;
  QString base = baseUrl_.trimmed();
  while (base.endsWith(QLatin1Char('/'))) base.chop(1);
  const QUrl url(base + QLatin1Char('/') + path);
  if (!acceptableUrl(url)) {
    immediate.error = QStringLiteral("Registry URL must be https (http is allowed only for localhost).");
    immediate.networkError = true;
    if (callback) callback(immediate);
    return;
  }
  if (!network_) network_ = new QNetworkAccessManager(this);
  QNetworkRequest request(url);
  request.setRawHeader("Accept", "application/json, text/html;q=0.8");
  request.setHeader(QNetworkRequest::UserAgentHeader,
                    QStringLiteral("LazyCode-Registry/1.0"));
  if (!ifNoneMatch.isEmpty()) request.setRawHeader("If-None-Match", ifNoneMatch);
  request.setTransferTimeout(timeoutMs_);
  QNetworkReply *reply = network_->get(request);
  connect(reply, &QNetworkReply::finished, this, [this, reply, callback] {
    HttpResult result;
    result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    result.body = reply->readAll();
    result.etag = reply->rawHeader("ETag");
    if (reply->error() != QNetworkReply::NoError && result.status == 0) {
      result.networkError = true;
      result.error = reply->errorString();
    } else if (reply->error() != QNetworkReply::NoError && result.status >= 400) {
      result.error = QStringLiteral("HTTP %1: %2").arg(result.status).arg(reply->errorString());
    }
    reply->deleteLater();
    if (callback) callback(result);
  });
}

void McpRegistryClient::ensureManifest(bool forceNetwork, std::function<void(bool)> callback)
{
  if (!forceNetwork && !manifest_.isEmpty()) {
    if (callback) callback(true);
    return;
  }
  QByteArray cachedBytes;
  QByteArray cachedEtag;
  bool cachedValid = readCache(QStringLiteral("v1/manifest.json"), &cachedBytes, &cachedEtag);
  QJsonObject cachedManifest;
  if (cachedValid) {
    cachedValid = McpRegistryVerifier::verifyManifest(
        cachedBytes, McpRegistryVerifier::compiledPublicKey(),
        McpRegistryVerifier::expectedKeyId(), nullptr, &cachedManifest);
    if (!cachedValid) cachedBytes.clear();
  }
  httpGet(QStringLiteral("v1/manifest.json"), cachedValid ? cachedEtag : QByteArray(),
          [this, callback, cachedBytes, cachedEtag, cachedValid](const HttpResult &result) {
            auto fail = [this, callback](const QString &message) {
              lastError_ = message;
              if (callback) callback(false);
            };
            if (result.status == 304) {
              if (!cachedValid) {
                fail(QStringLiteral("Registry returned 304 but the cached manifest is unavailable."));
                return;
              }
              QJsonObject manifest;
              QString error;
              if (!McpRegistryVerifier::verifyManifest(
                      cachedBytes, McpRegistryVerifier::compiledPublicKey(),
                      McpRegistryVerifier::expectedKeyId(), &error, &manifest)) {
                fail(error);
                return;
              }
              manifest_ = manifest;
              if (callback) callback(true);
              return;
            }
            if (result.networkError) {
              if (cachedValid) {
                QJsonObject manifest;
                QString error;
                if (!McpRegistryVerifier::verifyManifest(
                        cachedBytes, McpRegistryVerifier::compiledPublicKey(),
                        McpRegistryVerifier::expectedKeyId(), &error, &manifest)) {
                  fail(error);
                  return;
                }
                manifest_ = manifest;
                setStatus(QStringLiteral("Using cached verified manifest"));
                if (callback) callback(true);
                return;
              }
              fail(QStringLiteral("Could not reach the MCP registry: %1")
                       .arg(result.error.isEmpty() ? QStringLiteral("network error") : result.error));
              return;
            }
            if (result.status != 200) {
              fail(result.error.isEmpty()
                       ? QStringLiteral("Registry manifest request failed (HTTP %1).").arg(result.status)
                       : result.error);
              return;
            }
            QJsonObject manifest;
            QString error;
            if (!McpRegistryVerifier::verifyManifest(
                    result.body, McpRegistryVerifier::compiledPublicKey(),
                    McpRegistryVerifier::expectedKeyId(), &error, &manifest)) {
              fail(error);
              return;
            }
            manifest_ = manifest;
            writeCache(QStringLiteral("v1/manifest.json"), result.body, result.etag);
            if (callback) callback(true);
          });
}

void McpRegistryClient::fetchVerifiedFile(
    const QString &path,
    std::function<void(bool, const QByteArray &, const QString &)> callback)
{
  if (!manifest_.value(QStringLiteral("files")).toObject().contains(path)) {
    if (callback)
      callback(false, QByteArray{}, QStringLiteral("Registry manifest does not list %1.").arg(path));
    return;
  }
  QByteArray cachedBytes;
  QByteArray cachedEtag;
  bool cachedValid = readCache(path, &cachedBytes, &cachedEtag);
  if (cachedValid) {
    cachedValid = McpRegistryVerifier::verifyFile(cachedBytes, manifest_, path, nullptr);
    if (!cachedValid) cachedBytes.clear();
  }
  httpGet(path, cachedValid ? cachedEtag : QByteArray(),
          [this, path, callback, cachedBytes, cachedValid](const HttpResult &result) {
            if (result.status == 304) {
              if (cachedValid) {
                if (callback) callback(true, cachedBytes, QString());
              } else if (callback) {
                callback(false, QByteArray{},
                         QStringLiteral("Registry returned 304 without a valid cached file for %1.")
                             .arg(path));
              }
              return;
            }
            if (result.networkError) {
              if (cachedValid) {
                if (callback) callback(true, cachedBytes, QString());
              } else if (callback) {
                callback(false, QByteArray{},
                         QStringLiteral("Could not fetch %1: %2")
                             .arg(path, result.error.isEmpty() ? QStringLiteral("network error")
                                                               : result.error));
              }
              return;
            }
            if (result.status != 200) {
              if (callback)
                callback(false, QByteArray{},
                         result.error.isEmpty()
                             ? QStringLiteral("Registry request failed (HTTP %1) for %2.")
                                   .arg(result.status).arg(path)
                             : result.error);
              return;
            }
            QString verifyError;
            if (!McpRegistryVerifier::verifyFile(result.body, manifest_, path, &verifyError)) {
              if (callback) callback(false, QByteArray{}, verifyError);
              return;
            }
            writeCache(path, result.body, result.etag);
            if (callback) callback(true, result.body, QString());
          });
}

void McpRegistryClient::fetchPageInternal(int page,
                                          std::function<void(bool, const QString &)> callback)
{
  if (page < 1) page = 1;
  ensureManifest(false, [this, page, callback](bool manifestOk) {
    if (!manifestOk) {
      if (callback) callback(false, lastError_);
      return;
    }
    const QString path = QStringLiteral("v1/index/%1.json").arg(page);
    fetchVerifiedFile(path, [this, page, callback, path](bool ok, const QByteArray &bytes,
                                                         const QString &error) {
      if (!ok) {
        if (callback) callback(false, error);
        return;
      }
      QJsonParseError parseError;
      const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
      if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (callback) callback(false, QStringLiteral("Invalid registry page JSON: %1").arg(path));
        return;
      }
      applyPage(doc.object(), page);
      emit pageFetched(page, true, pagesByNumber_.value(page));
      if (callback) callback(true, QString());
    });
  });
}

void McpRegistryClient::fetchCatalogInternal(
    std::function<void(bool, const QString &)> callback)
{
  ensureManifest(false, [this, callback](bool manifestOk) {
    if (!manifestOk) {
      if (callback) callback(false, lastError_);
      return;
    }
    fetchVerifiedFile(QStringLiteral("v1/catalog.json"),
                      [this, callback](bool ok, const QByteArray &bytes, const QString &error) {
                        if (!ok) {
                          if (callback) callback(false, error);
                          return;
                        }
                        QJsonParseError parseError;
                        const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
                        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
                          if (callback)
                            callback(false, QStringLiteral("Invalid registry catalog JSON."));
                          return;
                        }
                        applyCatalog(doc.object());
                        emit changed();
                        emit catalogFetched(true, entries_);
                        if (callback) callback(true, QString());
                      });
  });
}

void McpRegistryClient::fetchPage(int page)
{
  fetchPageInternal(page, [this, page](bool ok, const QString &error) {
    if (ok) return;
    lastError_ = error;
    setStatus(error);
    emit pageFetched(page, false, QVector<McpRegistryEntry>{});
    emit failed(error);
  });
}

void McpRegistryClient::fetchCatalog()
{
  if (offline_ && catalogLoaded_) {
    // Bundled snapshot already contains the whole verified catalog.
    emit catalogFetched(true, entries_);
    return;
  }
  fetchCatalogInternal([this](bool ok, const QString &error) {
    if (ok) return;
    lastError_ = error;
    setStatus(error);
    emit catalogFetched(false, entries_);
    emit failed(error);
  });
}

void McpRegistryClient::failOrFallback(const QString &message)
{
  lastError_ = message;
  QString ignored;
  loadBundled(&ignored);
  offline_ = true;
  loaded_ = true;
  refreshing_ = false;
  setStatus(QStringLiteral("Offline — ") + message);
  emit failed(message);
  emit loaded(false);
}

void McpRegistryClient::refresh()
{
  if (refreshing_) return;
  refreshing_ = true;
  setStatus(QStringLiteral("Refreshing registry…"));
  ensureManifest(true, [this](bool manifestOk) {
    if (!manifestOk) {
      failOrFallback(lastError_.isEmpty() ? QStringLiteral("Registry manifest unavailable.")
                                          : lastError_);
      return;
    }
    fetchPageInternal(1, [this](bool pageOk, const QString &error) {
      if (!pageOk) {
        failOrFallback(error.isEmpty() ? QStringLiteral("Registry page unavailable.") : error);
        return;
      }
      refreshing_ = false;
      offline_ = false;
      lastError_.clear();
      setStatus(QStringLiteral("Registry up to date"));
      emit loaded(true);
    });
  });
}

} // namespace lazycoder
