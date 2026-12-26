#include "agent/mcpimport.h"

#include "core/paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

#ifdef LAZYCODER_ZIP_SUPPORT
#include <zlib.h>
#endif

namespace lazycoder {

namespace {

constexpr qint64 kMaxBundleBytes = 64LL * 1024 * 1024;
constexpr int kMaxBundleEntries = 2000;
constexpr qint64 kMaxConfigBytes = 4LL * 1024 * 1024;

QString validateEntry(const QJsonObject &entry)
{
  if (entry.contains(QStringLiteral("command"))
      && !entry.value(QStringLiteral("command")).isString())
    return QStringLiteral("\"command\" must be a string.");
  if (entry.contains(QStringLiteral("url"))
      && !entry.value(QStringLiteral("url")).isString())
    return QStringLiteral("\"url\" must be a string.");
  const QString command = entry.value(QStringLiteral("command")).toString().trimmed();
  const QString url = entry.value(QStringLiteral("url")).toString().trimmed();
  if (command.isEmpty() && url.isEmpty()) return QStringLiteral("Enter a command or URL.");
  if (!url.isEmpty() && !url.startsWith(QStringLiteral("http://"))
      && !url.startsWith(QStringLiteral("https://")))
    return QStringLiteral("\"url\" must start with http:// or https://.");
  for (const char *key : {"type", "transport"}) {
    const QString name = QString::fromLatin1(key);
    if (entry.contains(name) && !entry.value(name).isString())
      return QStringLiteral("\"%1\" must be a string.").arg(name);
  }
  if (entry.contains(QStringLiteral("args"))) {
    const QJsonValue args = entry.value(QStringLiteral("args"));
    if (!args.isArray()) return QStringLiteral("\"args\" must be a list.");
    for (const QJsonValue &arg : args.toArray())
      if (!arg.isString()) return QStringLiteral("\"args\" must contain only strings.");
  }
  for (const char *key : {"env", "headers"}) {
    const QString name = QString::fromLatin1(key);
    if (!entry.contains(name)) continue;
    const QJsonValue object = entry.value(name);
    if (!object.isObject()) return QStringLiteral("\"%1\" must be an object.").arg(name);
    const QJsonObject map = object.toObject();
    for (auto it = map.constBegin(); it != map.constEnd(); ++it)
      if (!it.value().isString())
        return QStringLiteral("\"%1\" values must be strings.").arg(name);
  }
  return {};
}

#ifndef LAZYCODER_ZIP_SUPPORT
McpImportResult zipUnsupported()
{
  McpImportResult result;
  result.error = QStringLiteral("This build cannot open .mcpb bundles (ZIP support is unavailable).");
  return result;
}
#else
bool readZipEntries(const QString &path, QHash<QString, QByteArray> *out, QString *error)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    *error = QStringLiteral("Could not open the bundle.");
    return false;
  }
  if (file.size() > 256LL * 1024 * 1024) {
    *error = QStringLiteral("The bundle is too large.");
    return false;
  }
  const QByteArray all = file.readAll();
  if (all.size() < 22) {
    *error = QStringLiteral("This is not a valid .mcpb bundle.");
    return false;
  }
  const auto u16 = [&all](qsizetype off) {
    return quint16(quint8(all.at(off)) | (quint16(quint8(all.at(off + 1))) << 8));
  };
  const auto u32 = [&all](qsizetype off) {
    return quint32(quint8(all.at(off))) | (quint32(quint8(all.at(off + 1))) << 8)
        | (quint32(quint8(all.at(off + 2))) << 16) | (quint32(quint8(all.at(off + 3))) << 24);
  };
  qsizetype eocd = -1;
  for (qsizetype i = all.size() - 22; i >= qMax<qsizetype>(0, all.size() - 65557); --i) {
    if (u32(i) == 0x06054b50) {
      eocd = i;
      break;
    }
  }
  if (eocd < 0) {
    *error = QStringLiteral("This is not a valid .mcpb bundle.");
    return false;
  }
  qsizetype cd = u32(eocd + 16);
  const int count = u16(eocd + 10);
  qint64 totalInflated = 0;
  int processed = 0;
  for (int e = 0; e < count; ++e) {
    if (processed >= kMaxBundleEntries) {
      *error = QStringLiteral("The bundle contains too many entries.");
      return false;
    }
    ++processed;
    if (cd + 46 > all.size() || u32(cd) != 0x02014b50) {
      *error = QStringLiteral("This is not a valid .mcpb bundle.");
      return false;
    }
    const quint16 method = u16(cd + 10);
    const quint32 compSize = u32(cd + 20);
    const quint32 uncompSize = u32(cd + 24);
    const quint16 nameLen = u16(cd + 28);
    const quint16 extraLen = u16(cd + 30);
    const quint16 commentLen = u16(cd + 32);
    const quint32 localOffset = u32(cd + 42);
    if (cd + 46 + nameLen > all.size()) break;
    const QString name = QString::fromUtf8(all.mid(cd + 46, nameLen));
    cd += 46 + nameLen + extraLen + commentLen;
    if (uncompSize > quint32(kMaxBundleBytes)
        || totalInflated + qint64(uncompSize) > kMaxBundleBytes) {
      *error = QStringLiteral("The bundle unpacks to more than 64 MB.");
      return false;
    }
    if (localOffset + 30 > quint32(all.size()) || u32(localOffset) != 0x04034b50) continue;
    const qsizetype dataOff =
        qsizetype(localOffset) + 30 + u16(localOffset + 26) + u16(localOffset + 28);
    if (dataOff + compSize > all.size()) continue;
    const QByteArray comp = all.mid(dataOff, compSize);
    QByteArray data;
    if (method == 0) {
      data = comp;
    } else if (method == 8) {
      data.resize(int(uncompSize));
      z_stream zs{};
      zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(comp.data()));
      zs.avail_in = uInt(comp.size());
      zs.next_out = reinterpret_cast<Bytef *>(data.data());
      zs.avail_out = uInt(data.size());
      if (inflateInit2(&zs, -15) != Z_OK) continue;
      const int rc = inflate(&zs, Z_FINISH);
      const qint64 produced = qint64(zs.total_out);
      inflateEnd(&zs);
      if (rc != Z_STREAM_END && rc != Z_OK) continue;
      data.resize(int(produced));
    } else {
      continue;
    }
    totalInflated += data.size();
    if (totalInflated > kMaxBundleBytes) {
      *error = QStringLiteral("The bundle unpacks to more than 64 MB.");
      return false;
    }
    out->insert(name, data);
  }
  return true;
}
#endif

// Returns false for unsafe or directory entries; writes the safe relative
// path for a file entry into *safePath.
bool safeArchivePath(const QString &raw, QString *safePath)
{
  if (raw.isEmpty() || raw.endsWith(QLatin1Char('/')) || raw.endsWith(QLatin1Char('\\')))
    return false;
  if (raw.startsWith(QLatin1Char('/')) || raw.startsWith(QLatin1Char('\\'))
      || raw.contains(QLatin1Char('\\')) || raw.contains(QLatin1Char(':')))
    return false;
  const QStringList parts = raw.split(QLatin1Char('/'));
  for (const QString &part : parts) {
    if (part.isEmpty() || part == QStringLiteral(".") || part == QStringLiteral("..")) return false;
  }
  const QString cleaned = QDir::cleanPath(raw);
  if (cleaned.isEmpty() || cleaned.startsWith(QStringLiteral("..")) || cleaned.startsWith(QLatin1Char('/')))
    return false;
  *safePath = cleaned;
  return true;
}

QString sanitizedDirName(const QString &name)
{
  QString out;
  for (const QChar ch : name) {
    if (ch.isLetterOrNumber() || ch == QLatin1Char('-') || ch == QLatin1Char('_')
        || ch == QLatin1Char('.')) {
      out.append(ch);
    } else {
      out.append(QLatin1Char('-'));
    }
  }
  while (out.startsWith(QLatin1Char('.'))) out.remove(0, 1);
  if (out.isEmpty()) out = QStringLiteral("server");
  if (out.size() > 80) out = out.left(80);
  return out;
}

QString platformName()
{
#if defined(Q_OS_WIN)
  return QStringLiteral("win32");
#elif defined(Q_OS_MACOS)
  return QStringLiteral("darwin");
#else
  return QStringLiteral("linux");
#endif
}

QString scalarToString(const QJsonValue &value)
{
  if (value.isString()) return value.toString();
  if (value.isBool()) return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
  if (value.isDouble()) {
    const double number = value.toDouble();
    if (number == double(qint64(number))) return QString::number(qint64(number));
    return QString::number(number);
  }
  if (value.isArray()) {
    QStringList parts;
    for (const QJsonValue &item : value.toArray()) parts << scalarToString(item);
    return parts.join(QDir::listSeparator());
  }
  return {};
}

struct VariableContext {
  QString installDir;
  QHash<QString, QJsonValue> userConfig;
  QString error;
};

QString replaceStaticVariables(const QString &input, const QString &installDir)
{
  QString out = input;
  out.replace(QStringLiteral("${__dirname}"), QDir::toNativeSeparators(installDir));
  out.replace(QStringLiteral("${HOME}"), QDir::toNativeSeparators(QDir::homePath()));
  const auto location = [](QStandardPaths::StandardLocation where) {
    return QDir::toNativeSeparators(QStandardPaths::writableLocation(where));
  };
  out.replace(QStringLiteral("${DESKTOP}"),
              location(QStandardPaths::DesktopLocation));
  out.replace(QStringLiteral("${DOCUMENTS}"),
              location(QStandardPaths::DocumentsLocation));
  out.replace(QStringLiteral("${DOWNLOADS}"),
              location(QStandardPaths::DownloadLocation));
  out.replace(QStringLiteral("${pathSeparator}"), QString(QDir::separator()));
  out.replace(QStringLiteral("${/}"), QString(QDir::separator()));
  return out;
}

QString substituteVariables(const QString &input, VariableContext *ctx)
{
  if (!input.contains(QStringLiteral("${user_config.")))
    return replaceStaticVariables(input, ctx->installDir);
  QString out;
  int cursor = 0;
  while (cursor < input.size()) {
    const int start = input.indexOf(QStringLiteral("${user_config."), cursor);
    if (start < 0) {
      out += input.mid(cursor);
      break;
    }
    out += input.mid(cursor, start - cursor);
    const int end = input.indexOf(QLatin1Char('}'), start);
    if (end < 0) {
      out += input.mid(start);
      break;
    }
    const QString key = input.mid(start + int(qstrlen("${user_config.")),
                                  end - start - int(qstrlen("${user_config.")));
    auto it = ctx->userConfig.constFind(key);
    if (it == ctx->userConfig.constEnd()) {
      ctx->error = QStringLiteral("Bundle requires user_config \"%1\" but it has no default "
                                  "value. Configure it in the bundle or use a server that "
                                  "does not need install-time input.").arg(key);
      return {};
    }
    out += scalarToString(it.value());
    cursor = end + 1;
  }
  return replaceStaticVariables(out, ctx->installDir);
}

} // namespace

McpImportResult parseClaudeDesktopConfig(const QByteArray &json)
{
  McpImportResult result;
  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
  if (parseError.error != QJsonParseError::NoError) {
    result.error = QStringLiteral("Invalid JSON: ") + parseError.errorString();
    return result;
  }
  if (!doc.isObject()) {
    result.error = QStringLiteral("Expected a JSON object with an \"mcpServers\" map.");
    return result;
  }
  const QJsonObject root = doc.object();
  QJsonObject source;
  if (root.contains(QStringLiteral("mcpServers"))) {
    if (!root.value(QStringLiteral("mcpServers")).isObject()) {
      result.error = QStringLiteral("\"mcpServers\" must be an object.");
      return result;
    }
    source = root.value(QStringLiteral("mcpServers")).toObject();
  } else {
    source = root;
  }
  if (source.isEmpty()) {
    result.error = QStringLiteral("No MCP servers found in the configuration.");
    return result;
  }
  for (auto it = source.constBegin(); it != source.constEnd(); ++it) {
    const QString name = it.key().trimmed();
    if (name.isEmpty()) {
      result.warnings << QStringLiteral("Skipped an entry with an empty name.");
      continue;
    }
    if (!it.value().isObject()) {
      result.warnings << QStringLiteral("Skipped \"%1\": each server must be a JSON object.")
                             .arg(name);
      continue;
    }
    const QJsonObject entry = it.value().toObject();
    const QString problem = validateEntry(entry);
    if (!problem.isEmpty()) {
      result.warnings << QStringLiteral("Skipped \"%1\": %2").arg(name, problem);
      continue;
    }
    result.servers.insert(name, entry);
  }
  if (result.servers.isEmpty()) {
    result.error = result.warnings.isEmpty()
        ? QStringLiteral("No MCP servers found in the configuration.")
        : result.warnings.join(QLatin1Char('\n'));
    result.warnings.clear();
    return result;
  }
  result.ok = true;
  return result;
}

McpImportResult parseClaudeDesktopConfigFile(const QString &path)
{
  McpImportResult result;
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    result.error = QStringLiteral("Could not open %1.").arg(QDir::toNativeSeparators(path));
    return result;
  }
  if (file.size() > kMaxConfigBytes) {
    result.error = QStringLiteral("The configuration file is too large.");
    return result;
  }
  return parseClaudeDesktopConfig(file.readAll());
}

McpImportResult importMcpbBundle(const QString &path, const QString &installRoot)
{
  McpImportResult result;
#ifndef LAZYCODER_ZIP_SUPPORT
  Q_UNUSED(path)
  Q_UNUSED(installRoot)
  result.error = zipUnsupported().error;
  return result;
#else
  QHash<QString, QByteArray> entries;
  QString zipError;
  if (!readZipEntries(path, &entries, &zipError)) {
    result.error = zipError;
    return result;
  }
  const QByteArray manifestBytes = entries.value(QStringLiteral("manifest.json"));
  if (manifestBytes.isEmpty()) {
    result.error = QStringLiteral("The bundle is missing manifest.json.");
    return result;
  }
  QJsonParseError parseError;
  const QJsonDocument manifestDoc = QJsonDocument::fromJson(manifestBytes, &parseError);
  if (parseError.error != QJsonParseError::NoError || !manifestDoc.isObject()) {
    result.error = QStringLiteral("manifest.json is not a valid JSON object.");
    return result;
  }
  const QJsonObject manifest = manifestDoc.object();
  const QString name = manifest.value(QStringLiteral("name")).toString().trimmed();
  if (name.isEmpty()) {
    result.error = QStringLiteral("manifest.json is missing \"name\".");
    return result;
  }
  if (!manifest.value(QStringLiteral("server")).isObject()) {
    result.error = QStringLiteral("manifest.json is missing \"server\".");
    return result;
  }
  const QJsonObject server = manifest.value(QStringLiteral("server")).toObject();
  const QString serverType = server.value(QStringLiteral("type")).toString().trimmed().toLower();
  const QString entryPoint = server.value(QStringLiteral("entry_point")).toString().trimmed();

  QJsonObject mcpConfig = server.value(QStringLiteral("mcp_config")).toObject();
  const QString platform = platformName();
  // platform_overrides lives on mcp_config per the MCPB spec; accept the
  // server-level spelling as a compatibility fallback.
  QJsonObject overrides = mcpConfig.value(QStringLiteral("platform_overrides")).toObject();
  if (overrides.isEmpty())
    overrides = server.value(QStringLiteral("platform_overrides")).toObject();
  if (overrides.value(platform).isObject()) {
    const QJsonObject platformConfig = overrides.value(platform).toObject();
    for (auto it = platformConfig.constBegin(); it != platformConfig.constEnd(); ++it) {
      if (it.key() == QStringLiteral("env") && it.value().isObject()) {
        QJsonObject env = mcpConfig.value(QStringLiteral("env")).toObject();
        const QJsonObject extra = it.value().toObject();
        for (auto envIt = extra.constBegin(); envIt != extra.constEnd(); ++envIt)
          env.insert(envIt.key(), envIt.value());
        mcpConfig.insert(QStringLiteral("env"), env);
      } else {
        mcpConfig.insert(it.key(), it.value());
      }
    }
  }

  if (mcpConfig.value(QStringLiteral("command")).toString().trimmed().isEmpty()) {
    if (serverType == QStringLiteral("uv")) {
      result.error = QStringLiteral("This .mcpb bundle uses the uv runtime without mcp_config, "
                                    "which is not supported yet.");
      return result;
    }
    if (entryPoint.isEmpty()) {
      result.error = QStringLiteral("manifest.json has no launch command or entry_point.");
      return result;
    }
    QString command;
    if (serverType == QStringLiteral("node")) command = QStringLiteral("node");
    else if (serverType == QStringLiteral("python")) command = QStringLiteral("python");
    else if (serverType == QStringLiteral("binary")) command = entryPoint;
    else {
      result.error = QStringLiteral("Unsupported MCPB server type \"%1\".").arg(serverType);
      return result;
    }
    mcpConfig.insert(QStringLiteral("command"), command);
    if (serverType != QStringLiteral("binary")) {
      mcpConfig.insert(QStringLiteral("args"),
                       QJsonArray{QStringLiteral("${__dirname}/") + entryPoint});
    }
  }

  // Resolve user_config defaults first (defaults may themselves reference
  // HOME/DESKTOP/DOCUMENTS).
  VariableContext variables;
  variables.installDir = installRoot;
  const QString baseRoot = installRoot.isEmpty()
      ? QDir(paths::userDataDir()).filePath(QStringLiteral("mcpb"))
      : installRoot;
  // Resolve the directory name after reading the manifest. Variables need the
  // final directory, so determine it and then set installDir.
  const QString dirName = sanitizedDirName(name);
  const QString targetDir = QDir(baseRoot).filePath(dirName);
  variables.installDir = targetDir;
  result.installDir = targetDir;

  const QJsonObject userConfig = manifest.value(QStringLiteral("user_config")).toObject();
  for (auto it = userConfig.constBegin(); it != userConfig.constEnd(); ++it) {
    const QJsonObject option = it.value().toObject();
    if (!option.contains(QStringLiteral("default"))) continue;
    QJsonValue value = option.value(QStringLiteral("default"));
    if (value.isString()) {
      const QString resolved = replaceStaticVariables(value.toString(), targetDir);
      value = resolved;
    } else if (value.isArray()) {
      QJsonArray resolved;
      for (const QJsonValue &item : value.toArray()) {
        resolved.append(item.isString()
                            ? QJsonValue(replaceStaticVariables(item.toString(), targetDir))
                            : item);
      }
      value = resolved;
    }
    variables.userConfig.insert(it.key(), value);
  }

  // Parse and substitute command, args and env before touching the filesystem
  // so an unresolved user_config aborts without extracting the bundle.
  QJsonObject config;
  const QString rawCommand = mcpConfig.value(QStringLiteral("command")).toString().trimmed();
  QString command = substituteVariables(rawCommand, &variables);
  if (!variables.error.isEmpty()) {
    result.error = variables.error;
    return result;
  }
  QJsonArray argsIn;
  const QJsonValue rawArgs = mcpConfig.value(QStringLiteral("args"));
  if (rawArgs.isArray()) {
    argsIn = rawArgs.toArray();
  } else if (rawArgs.isString()) {
    argsIn.append(rawArgs);
  }
  QJsonArray argsOut;
  const QRegularExpression exactUserConfig(
      QStringLiteral("^\\$\\{user_config\\.([^}]+)\\}$"));
  for (const QJsonValue &argValue : argsIn) {
    if (!argValue.isString()) continue;
    const QString arg = argValue.toString();
    const QRegularExpressionMatch match = exactUserConfig.match(arg);
    if (match.hasMatch()) {
      auto it = variables.userConfig.constFind(match.captured(1));
      if (it != variables.userConfig.constEnd() && it.value().isArray()) {
        for (const QJsonValue &item : it.value().toArray()) {
          const QString expanded = substituteVariables(scalarToString(item), &variables);
          if (!variables.error.isEmpty()) {
            result.error = variables.error;
            return result;
          }
          argsOut.append(expanded);
        }
        continue;
      }
    }
    const QString substituted = substituteVariables(arg, &variables);
    if (!variables.error.isEmpty()) {
      result.error = variables.error;
      return result;
    }
    argsOut.append(substituted);
  }
  QJsonObject envOut;
  const QJsonObject envIn = mcpConfig.value(QStringLiteral("env")).toObject();
  for (auto it = envIn.constBegin(); it != envIn.constEnd(); ++it) {
    const QString value = substituteVariables(scalarToString(it.value()), &variables);
    if (!variables.error.isEmpty()) {
      result.error = variables.error;
      return result;
    }
    envOut.insert(it.key(), value);
  }

  // Secure extraction.
  const QString cleanRoot = QDir::cleanPath(baseRoot);
  if (QFileInfo(targetDir).exists()) {
    if (QFileInfo(targetDir).isDir()) QDir(targetDir).removeRecursively();
    else QFile::remove(targetDir);
  }
  if (!QDir().mkpath(targetDir)) {
    result.error = QStringLiteral("Could not create %1.").arg(QDir::toNativeSeparators(targetDir));
    return result;
  }
  const QString targetPrefix = QDir::cleanPath(targetDir) + QLatin1Char('/');
  for (auto it = entries.constBegin(); it != entries.constEnd(); ++it) {
    QString relative;
    if (!safeArchivePath(it.key(), &relative)) {
      if (!it.key().endsWith(QLatin1Char('/'))) {
        result.error = QStringLiteral("The bundle contains an unsafe path: %1").arg(it.key());
        QDir(targetDir).removeRecursively();
        return result;
      }
      continue;
    }
    const QString destination = QDir::cleanPath(QDir(targetDir).filePath(relative));
    if (!destination.startsWith(targetPrefix)) {
      result.error = QStringLiteral("The bundle contains an unsafe path: %1").arg(it.key());
      QDir(targetDir).removeRecursively();
      return result;
    }
    QDir().mkpath(QFileInfo(destination).absolutePath());
    QSaveFile out(destination);
    if (!out.open(QIODevice::WriteOnly) || out.write(it.value()) != it.value().size()
        || !out.commit()) {
      result.error = QStringLiteral("Could not extract %1.").arg(relative);
      QDir(targetDir).removeRecursively();
      return result;
    }
  }

  // Relative commands and binary entry points refer to files in the bundle.
  const auto bundleFile = [&targetDir](const QString &candidate) {
    if (candidate.isEmpty()) return QString();
    if (QFileInfo(candidate).isAbsolute()) return QFileInfo(candidate).isFile() ? candidate : QString();
    const QString joined = QDir(targetDir).filePath(candidate);
    if (QFileInfo(joined).isFile()) return joined;
#if defined(Q_OS_WIN)
    if (QFileInfo(joined + QStringLiteral(".exe")).isFile()) return joined + QStringLiteral(".exe");
#endif
    return QString();
  };
  if (QFileInfo(command).isRelative()) {
    const QString inside = bundleFile(command);
    if (!inside.isEmpty()) command = inside;
  }
  if (QFileInfo(command).isAbsolute() && QFileInfo(command).isFile()
      && QFileInfo(command).absoluteFilePath().startsWith(QDir::cleanPath(targetDir) + QLatin1Char('/'))) {
#if defined(Q_OS_WIN)
    if (!command.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)
        && !QFileInfo(command).isExecutable()) {
      Q_UNUSED(command)
    }
#else
    QFile::Permissions permissions = QFile::permissions(command);
    permissions |= QFileDevice::ExeOwner | QFileDevice::ExeUser;
    QFile::setPermissions(command, permissions);
#endif
  }
  if (serverType == QStringLiteral("binary") && !entryPoint.isEmpty()) {
    const QString ep = substituteVariables(entryPoint, &variables);
    if (variables.error.isEmpty()) {
      const QString inside = bundleFile(ep);
      if (!inside.isEmpty() && QFileInfo(inside).absoluteFilePath()
              .startsWith(QDir::cleanPath(targetDir) + QLatin1Char('/'))) {
        command = inside;
#if !defined(Q_OS_WIN)
        QFile::Permissions permissions = QFile::permissions(command);
        permissions |= QFileDevice::ExeOwner | QFileDevice::ExeUser;
        QFile::setPermissions(command, permissions);
#endif
      }
    }
  }
  if (command.trimmed().isEmpty()) {
    result.error = QStringLiteral("The bundle launch command is empty.");
    QDir(targetDir).removeRecursively();
    return result;
  }

  config.insert(QStringLiteral("command"), command);
  config.insert(QStringLiteral("args"), argsOut);
  if (!envOut.isEmpty()) config.insert(QStringLiteral("env"), envOut);
  config.insert(QStringLiteral("cwd"), QDir::toNativeSeparators(targetDir));
  result.servers.insert(name, config);
  result.ok = true;
  return result;
#endif
}

QJsonObject mergeImportedServers(const QJsonObject &existing, const QJsonObject &imported,
                                 QStringList *skipped)
{
  QJsonObject merged = existing;
  for (auto it = imported.constBegin(); it != imported.constEnd(); ++it) {
    if (merged.contains(it.key())) {
      if (skipped)
        skipped->append(QStringLiteral("Server \"%1\" already exists; skipped.").arg(it.key()));
      continue;
    }
    merged.insert(it.key(), it.value());
  }
  return merged;
}

} // namespace lazycoder
