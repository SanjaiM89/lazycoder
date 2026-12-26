#include "agent/mcpmanager.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QTimer>

#include <algorithm>

namespace lazycoder {

namespace {

QString sanitizedToolName(const QString &server, const QString &rawName)
{
  QString base = server + QStringLiteral("__") + rawName;
  base.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_-]")), QStringLiteral("_"));
  if (base.isEmpty()) base = QStringLiteral("mcp_tool");
  if (!base.at(0).isLetter() && base.at(0) != QLatin1Char('_'))
    base.prepend(QStringLiteral("mcp_"));
  if (base.size() > 64) base = base.left(64);
  return base;
}

QString uniqueName(const QString &desired, QSet<QString> *used)
{
  if (!used->contains(desired)) {
    used->insert(desired);
    return desired;
  }
  for (int suffix = 2; suffix < 10000; ++suffix) {
    const QString tail = QStringLiteral("_%1").arg(suffix);
    const QString candidate = desired.left(qMax(1, 64 - tail.size())) + tail;
    if (!used->contains(candidate)) {
      used->insert(candidate);
      return candidate;
    }
  }
  return desired;
}

bool entryEnabled(const QJsonObject &entry)
{
  if (entry.value(QStringLiteral("disabled")).toBool()) return false;
  if (entry.value(QStringLiteral("enabled")).isBool()
      && !entry.value(QStringLiteral("enabled")).toBool())
    return false;
  return true;
}

QString canonicalJson(const QJsonObject &object)
{
  return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

QString configFingerprint(const McpServerConfig &config)
{
  const QJsonObject object{
      {QStringLiteral("url"), config.url},
      {QStringLiteral("headers"), config.headers},
      {QStringLiteral("authType"), config.authType},
      {QStringLiteral("accessToken"), config.oauthTokens.accessToken},
      {QStringLiteral("refreshToken"), config.oauthTokens.refreshToken},
      {QStringLiteral("expiresAtMs"), static_cast<double>(config.oauthTokens.expiresAtMs)}};
  return canonicalJson(object);
}

} // namespace

McpManager::McpManager(const QJsonObject &servers, QObject *parent) : QObject(parent)
{
  setServers(servers);
}

McpManager::~McpManager()
{
  for (McpClient *client : std::as_const(clients_)) {
    if (client) {
      client->disconnect(this);
      client->stop();
    }
  }
}

void McpManager::createClient(const McpServerConfig &config, bool startNow)
{
  auto *client = new McpClient(config, this);
  connect(client, &McpClient::toolsListed, this, &McpManager::onToolsListed);
  connect(client, &McpClient::toolResult, this, &McpManager::onToolResult);
  connect(client, &McpClient::authRequired, this, &McpManager::onAuthRequired);
  connect(client, &McpClient::failed, this, [this](const QString &server, const QString &message) {
    errors_.insert(server, message);
    if (!clients_.contains(server)) return;
    emit serverFailed(server, message);
  });
  connect(client, &McpClient::statusChanged, this,
          [this](const QString &server, const QString &status, const QString &detail) {
            if (!clients_.contains(server)) return;
            status_.insert(server, status);
            if (status == QStringLiteral("ready")) errors_.remove(server);
            emit serverStatusChanged(server, status, detail);
          });
  clients_.insert(config.name, client);
  status_.insert(config.name, QStringLiteral("stopped"));
  if (startNow) client->start();
}

void McpManager::removeClient(const QString &server)
{
  McpClient *client = clients_.take(server);
  rawToolsByServer_.remove(server);
  status_.remove(server);
  errors_.remove(server);
  if (!client) return;
  client->disconnect(this);
  client->stop();
  client->deleteLater();
}

void McpManager::setServers(const QJsonObject &servers)
{
  const QJsonObject previousEntries = serverEntries_;
  serverEntries_ = servers;
  for (auto it = previousEntries.constBegin(); it != previousEntries.constEnd(); ++it) {
    if (servers.contains(it.key())) continue;
    QString url = it.value().toObject().value(QStringLiteral("url")).toString().trimmed();
    if (url.isEmpty()) url = activeUrls_.value(it.key());
    McpOAuthStore(secretsFile_).removeServerSecrets(it.key(), url);
    activeUrls_.remove(it.key());
    activeFingerprints_.remove(it.key());
    authChallenges_.remove(it.key());
    refreshAttempted_.remove(it.key());
    removeAuthFlow(it.key());
  }
  QHash<QString, QJsonObject> nextActive;
  QHash<QString, McpServerConfig> nextConfigs;
  for (const McpServerConfig &config : McpServerConfig::fromSettings(servers, secretsFile_)) {
    nextConfigs.insert(config.name, config);
    QJsonObject entry = servers.value(config.name).toObject();
    entry.remove(QStringLiteral("disabled"));
    if (entry.value(QStringLiteral("enabled")).isBool())
      entry.remove(QStringLiteral("enabled"));
    nextActive.insert(config.name, entry);
  }

  bool changed = false;
  const QStringList existing = clients_.keys();
  for (const QString &name : existing) {
    if (!nextConfigs.contains(name)) {
      // Removed, disabled, or no longer a valid server entry. Removal cleanup
      // above already dropped secrets; disabling keeps them for re-enabling.
      removeClient(name);
      changed = true;
      continue;
    }
    const bool previousEnabled = activeEntries_.contains(name) && !activeEntries_.value(name).isEmpty();
    const McpServerConfig &nextConfig = nextConfigs.value(name);
    const QString fingerprint = configFingerprint(nextConfig);
    const bool same = previousEnabled
        && canonicalJson(activeEntries_.value(name)) == canonicalJson(nextActive.value(name))
        && activeFingerprints_.value(name) == fingerprint;
    if (!same) {
      removeClient(name);
      createClient(nextConfig, started_);
      activeFingerprints_.insert(name, fingerprint);
      activeUrls_.insert(name, nextConfig.url);
      refreshAttempted_.remove(name);
      changed = true;
    } else {
      activeUrls_.insert(name, nextConfig.url);
    }
  }
  for (auto it = nextConfigs.constBegin(); it != nextConfigs.constEnd(); ++it) {
    if (!clients_.contains(it.key())) {
      createClient(it.value(), started_);
      activeFingerprints_.insert(it.key(), configFingerprint(it.value()));
      activeUrls_.insert(it.key(), it.value().url);
      refreshAttempted_.remove(it.key());
      changed = true;
    }
  }
  activeEntries_ = nextActive;
  if (changed) {
    rebuildTools();
    emit serversChanged();
  }
  emit toolsChanged();
}

void McpManager::start()
{
  started_ = true;
  for (McpClient *client : std::as_const(clients_)) client->start();
}

void McpManager::stop()
{
  started_ = false;
  for (McpClient *client : std::as_const(clients_)) client->stop();
}

McpServerConfig McpManager::configForServer(const QString &server) const
{
  if (!serverEntries_.contains(server)) return {};
  QJsonObject entry = serverEntries_.value(server).toObject();
  entry.remove(QStringLiteral("disabled"));
  if (entry.value(QStringLiteral("enabled")).isBool())
    entry.remove(QStringLiteral("enabled"));
  const QJsonObject single{{server, entry}};
  const QVector<McpServerConfig> configs =
      McpServerConfig::fromSettings(single, secretsFile_);
  return configs.isEmpty() ? McpServerConfig{} : configs.first();
}

void McpManager::removeAuthFlow(const QString &server)
{
  McpOAuthFlow *flow = authFlows_.take(server);
  if (!flow) return;
  flow->disconnect(this);
  flow->cancel();
  flow->deleteLater();
}

void McpManager::onAuthRequired(const QString &server, const QString &wwwAuthenticate)
{
  if (!clients_.contains(server)) return;
  authChallenges_.insert(server, wwwAuthenticate);
  const QString url = activeUrls_.value(server);
  const McpOAuthTokens tokens = McpOAuthStore(secretsFile_).tokensForResource(url);
  if (tokens.refreshToken.isEmpty() || refreshAttempted_.value(server)) return;
  refreshAttempted_.insert(server, true);
  const McpServerConfig config = configForServer(server);
  if (config.url.isEmpty()) return;
  beginTokenRefresh(server, config);
}

void McpManager::beginTokenRefresh(const QString &server, const McpServerConfig &config)
{
  removeAuthFlow(server);
  status_.insert(server, QStringLiteral("refreshing"));
  emit serverStatusChanged(server, QStringLiteral("refreshing"),
                           QStringLiteral("Refreshing sign-in"));
  McpOAuthFlow::Options options;
  options.serverName = server;
  options.serverUrl = config.url;
  options.wwwAuthenticate = authChallenges_.value(server);
  options.transport = config.transport;
  options.secretsFile = secretsFile_;
  options.clientMetadataUrl = clientMetadataUrl_;
  options.preRegisteredClientId = config.oauthClientId;
  options.preRegisteredClientSecret = config.oauthClientSecret;
  options.scopes = config.oauthScopes;
  options.openBrowser = browserOpener_;
  auto *flow = new McpOAuthFlow(this);
  authFlows_.insert(server, flow);
  connect(flow, &McpOAuthFlow::finished, this,
          [this, server, flow](bool ok, const McpOAuthTokens &, const QString &error) {
            if (authFlows_.value(server) == flow) authFlows_.remove(server);
            flow->deleteLater();
            if (ok) {
              authChallenges_.remove(server);
              refreshAttempted_.remove(server);
              emit authFinished(server, true, QString());
              if (serverEntries_.contains(server)) setServers(serverEntries_);
              else if (clients_.contains(server)) {
                status_.insert(server, QStringLiteral("connecting"));
                emit serverStatusChanged(server, QStringLiteral("connecting"), QString());
                if (McpClient *client = clients_.value(server)) client->start();
              }
            } else {
              if (clients_.contains(server)) {
                status_.insert(server, QStringLiteral("needs-auth"));
                emit serverStatusChanged(server, QStringLiteral("needs-auth"), error);
              }
              emit authFinished(server, false, error);
            }
          });
  flow->refresh(options, McpOAuthStore(secretsFile_).tokensForResource(config.url));
}

void McpManager::beginInteractiveAuth(const QString &server, const McpServerConfig &config)
{
  status_.insert(server, QStringLiteral("authorizing"));
  if (clients_.contains(server))
    emit serverStatusChanged(server, QStringLiteral("authorizing"),
                             QStringLiteral("Waiting for browser sign-in"));
  McpOAuthFlow::Options options;
  options.serverName = server;
  options.serverUrl = config.url;
  options.wwwAuthenticate = authChallenges_.value(server);
  options.transport = config.transport;
  options.secretsFile = secretsFile_;
  options.clientMetadataUrl = clientMetadataUrl_;
  options.preRegisteredClientId = config.oauthClientId;
  options.preRegisteredClientSecret = config.oauthClientSecret;
  options.scopes = config.oauthScopes;
  options.openBrowser = browserOpener_;
  auto *flow = new McpOAuthFlow(this);
  authFlows_.insert(server, flow);
  connect(flow, &McpOAuthFlow::finished, this,
          [this, server, flow](bool ok, const McpOAuthTokens &, const QString &error) {
            if (authFlows_.value(server) == flow) authFlows_.remove(server);
            flow->deleteLater();
            if (ok) {
              authChallenges_.remove(server);
              refreshAttempted_.remove(server);
              emit authFinished(server, true, QString());
              if (serverEntries_.contains(server)) setServers(serverEntries_);
            } else {
              if (clients_.contains(server)) {
                status_.insert(server, QStringLiteral("needs-auth"));
                emit serverStatusChanged(server, QStringLiteral("needs-auth"), error);
              }
              emit authFinished(server, false, error);
            }
          });
  flow->start(options);
}

void McpManager::authenticateServer(const QString &server)
{
  removeAuthFlow(server);
  refreshAttempted_.remove(server);
  const McpServerConfig config = configForServer(server);
  if (config.name.isEmpty() || !config.isHttp() || config.url.isEmpty()) {
    emit authFinished(server, false, QStringLiteral("Only HTTP MCP servers use OAuth sign-in."));
    return;
  }
  beginInteractiveAuth(server, config);
}

void McpManager::testConnection(
    const QJsonObject &serverConfig, const QString &serverName,
    std::function<void(bool ok, const QString &message, int toolCount)> callback)
{
  const QString name = serverName.trimmed().isEmpty() ? QStringLiteral("test") : serverName.trimmed();
  QJsonObject single;
  single.insert(name, serverConfig);
  const QVector<McpServerConfig> configs =
      McpServerConfig::fromSettings(single, secretsFile_);
  if (configs.isEmpty()) {
    if (callback) callback(false, QStringLiteral("This server has no command or URL."), 0);
    return;
  }
  auto *client = new McpClient(configs.first(), this);
  auto *timer = new QTimer(this);
  timer->setSingleShot(true);
  auto finished = std::make_shared<bool>(false);
  auto finish = [client, timer, callback, finished](bool ok, const QString &message, int tools) {
    if (*finished) return;
    *finished = true;
    timer->stop();
    timer->deleteLater();
    client->disconnect();
    client->stop();
    client->deleteLater();
    if (callback) callback(ok, message, tools);
  };
  connect(client, &McpClient::toolsListed, this,
          [name, finish](const QString &server, const QVector<McpTool> &tools) {
            if (server != name) return;
            finish(true, QStringLiteral("Connected. Found %1 tool(s).").arg(tools.size()),
                   tools.size());
          });
  connect(client, &McpClient::failed, this,
          [finish](const QString &, const QString &message) {
            finish(false, message.isEmpty() ? QStringLiteral("Connection failed.") : message, 0);
          });
  connect(client, &McpClient::authRequired, this,
          [finish](const QString &, const QString &challenge) {
            finish(false, challenge.isEmpty()
                              ? QStringLiteral("Needs sign-in.")
                              : QStringLiteral("Needs sign-in (%1).").arg(challenge.left(120)),
                   0);
          });
  connect(client, &McpClient::statusChanged, this,
          [finish](const QString &, const QString &status, const QString &detail) {
            if (status != QStringLiteral("needs-auth")) return;
            finish(false, detail.isEmpty() ? QStringLiteral("Needs sign-in.")
                                           : QStringLiteral("Needs sign-in: %1").arg(detail),
                   0);
          });
  connect(timer, &QTimer::timeout, this, [finish] {
    finish(false, QStringLiteral("Connection timed out."), 0);
  });
  timer->start(20000);
  client->start();
}

void McpManager::rebuildTools()
{
  tools_.clear();
  byName_.clear();
  QSet<QString> used;
  // Meta-tool names always belong to the manager, so a server tool that
  // happens to sanitize to the same name gets a numbered suffix.
  used.insert(searchToolName());
  used.insert(callToolName());
  const QStringList servers = rawToolsByServer_.keys();
  QVector<QString> ordered = QVector<QString>(servers.begin(), servers.end());
  std::sort(ordered.begin(), ordered.end());
  for (const QString &server : ordered) {
    const QVector<McpTool> &list = rawToolsByServer_[server];
    for (McpTool tool : list) {
      tool.exposedName = uniqueName(sanitizedToolName(server, tool.name), &used);
      tools_.append(tool);
      byName_.insert(tool.exposedName, tool);
    }
  }
}

void McpManager::onToolsListed(const QString &server, const QVector<McpTool> &tools)
{
  if (!clients_.contains(server)) return;
  rawToolsByServer_.insert(server, tools);
  rebuildTools();
  emit toolsChanged();
}

McpTool McpManager::tool(const QString &qualifiedName) const
{
  auto direct = byName_.constFind(qualifiedName);
  if (direct != byName_.constEnd()) return direct.value();
  // Accept an unambiguous raw tool name or "server__raw" form as a fallback
  // (useful when a model passes the name it saw in a server listing).
  QVector<McpTool> matches;
  for (const McpTool &candidate : tools_) {
    if (candidate.name == qualifiedName
        || candidate.server + QStringLiteral("__") + candidate.name == qualifiedName) {
      matches.append(candidate);
    }
  }
  return matches.size() == 1 ? matches.first() : McpTool{};
}

bool McpManager::knows(const QString &qualifiedName) const
{
  return !tool(qualifiedName).name.isEmpty();
}

QString McpManager::searchToolName()
{
  return QStringLiteral("mcp_search_tools");
}

QString McpManager::callToolName()
{
  return QStringLiteral("mcp_call_tool");
}

bool McpManager::isMetaTool(const QString &name)
{
  return name == searchToolName() || name == callToolName();
}

ToolSchema McpManager::searchToolSchema()
{
  QJsonObject properties;
  properties[QStringLiteral("query")] = QJsonObject{
      {QStringLiteral("type"), QStringLiteral("string")},
      {QStringLiteral("description"),
       QStringLiteral("Words to match against MCP tool names, servers and descriptions.")}};
  properties[QStringLiteral("limit")] = QJsonObject{
      {QStringLiteral("type"), QStringLiteral("integer")},
      {QStringLiteral("minimum"), 1},
      {QStringLiteral("maximum"), 50},
      {QStringLiteral("description"), QStringLiteral("Maximum number of matches (default 20).")}};
  return ToolSchema{
      searchToolName(),
      QStringLiteral("Search the connected MCP server tools by name or description. Returns each "
                     "tool's callable name and input schema; run one with mcp_call_tool."),
      QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                  {QStringLiteral("properties"), properties},
                  {QStringLiteral("required"), QJsonArray{QStringLiteral("query")}}}};
}

ToolSchema McpManager::callToolSchema()
{
  QJsonObject properties;
  properties[QStringLiteral("name")] = QJsonObject{
      {QStringLiteral("type"), QStringLiteral("string")},
      {QStringLiteral("description"),
       QStringLiteral("Callable MCP tool name returned by mcp_search_tools.")}};
  properties[QStringLiteral("arguments")] = QJsonObject{
      {QStringLiteral("type"), QStringLiteral("object")},
      {QStringLiteral("description"), QStringLiteral("Arguments object for the MCP tool.")},
      {QStringLiteral("additionalProperties"), true}};
  return ToolSchema{
      callToolName(),
      QStringLiteral("Call a connected MCP server tool by its name. Pass its arguments as a JSON "
                     "object. The same safety rules and approvals as direct MCP tools apply."),
      QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                  {QStringLiteral("properties"), properties},
                  {QStringLiteral("required"), QJsonArray{QStringLiteral("name")}}}};
}

bool McpManager::parseToolCallInput(const QJsonObject &input, QString *name,
                                    QJsonObject *arguments, QString *error)
{
  auto fail = [error](const QString &text) {
    if (error) *error = text;
    return false;
  };
  if (!input.contains(QStringLiteral("name"))
      || !input.value(QStringLiteral("name")).isString()
      || input.value(QStringLiteral("name")).toString().trimmed().isEmpty()) {
    return fail(QStringLiteral("mcp_call_tool requires a non-empty \"name\" string."));
  }
  const QString target = input.value(QStringLiteral("name")).toString().trimmed();
  QJsonObject parsed;
  const QJsonValue raw = input.value(QStringLiteral("arguments"));
  if (!raw.isUndefined() && !raw.isNull()) {
    if (raw.isObject()) {
      parsed = raw.toObject();
    } else if (raw.isString()) {
      const QString text = raw.toString().trimmed();
      if (!text.isEmpty()) {
        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
          return fail(QStringLiteral("\"arguments\" must be a JSON object."));
        }
        parsed = doc.object();
      }
    } else {
      return fail(QStringLiteral("\"arguments\" must be a JSON object."));
    }
  }
  if (name) *name = target;
  if (arguments) *arguments = parsed;
  if (error) error->clear();
  return true;
}

QVector<McpTool> McpManager::searchTools(const QString &query, int limit) const
{
  const QString needle = query.trimmed().toLower();
  const QStringList words = needle.split(QRegularExpression(QStringLiteral("\\s+")),
                                         Qt::SkipEmptyParts);
  const int cap = qBound(1, limit, 50);
  QVector<McpTool> out;
  for (const McpTool &tool : tools_) {
    const QString haystack = (tool.qualifiedName() + QLatin1Char(' ') + tool.server
                              + QLatin1Char(' ') + tool.name + QLatin1Char(' ') + tool.title
                              + QLatin1Char(' ') + tool.description)
                                 .toLower();
    bool match = true;
    for (const QString &word : words) {
      if (!haystack.contains(word)) {
        match = false;
        break;
      }
    }
    if (match) out.append(tool);
    if (out.size() >= cap) break;
  }
  return out;
}

QJsonObject McpManager::searchToolsResult(const QString &query, int limit) const
{
  const int cap = qBound(1, limit, 50);
  const QVector<McpTool> matches = searchTools(query, cap);
  QJsonArray items;
  for (const McpTool &tool : matches) {
    QJsonObject item{
        {QStringLiteral("name"), tool.qualifiedName()},
        {QStringLiteral("server"), tool.server},
        {QStringLiteral("description"),
         tool.description.isEmpty() ? QStringLiteral("MCP tool from %1").arg(tool.server)
                                    : tool.description},
        {QStringLiteral("inputSchema"),
         tool.inputSchema.isEmpty()
             ? QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                           {QStringLiteral("properties"), QJsonObject{}}}
             : tool.inputSchema}};
    if (!tool.title.isEmpty()) item[QStringLiteral("title")] = tool.title;
    items.append(item);
  }
  return QJsonObject{{QStringLiteral("query"), query},
                     {QStringLiteral("count"), items.size()},
                     {QStringLiteral("total"), tools_.size()},
                     {QStringLiteral("tools"), items}};
}

void McpManager::callTool(const QString &qualifiedName, const QJsonObject &arguments,
                          ToolDone callback)
{
  const McpTool tool = this->tool(qualifiedName);
  McpClient *client = clients_.value(tool.server);
  if (!client || tool.name.isEmpty()) {
    if (callback) callback(QStringLiteral("Unknown MCP tool ") + qualifiedName, false);
    return;
  }
  const int id = client->callTool(tool.name, arguments);
  if (id < 0) {
    if (callback) {
      callback(id == -2 ? QStringLiteral("MCP server is not running")
                        : QStringLiteral("MCP server is not ready"),
               false);
    }
    return;
  }
  // Keyed by (server, request id): concurrent calls to the same tool each
  // keep their own callback instead of overwriting one another.
  callbacks_.insert(client->name() + QLatin1Char('#') + QString::number(id), std::move(callback));
}

void McpManager::onToolResult(const QString &server, const QString &tool, const QString &output,
                              bool ok, int requestId, const QByteArray &imageData,
                              const QString &imageMime)
{
  Q_UNUSED(tool);
  const QString key = server + QLatin1Char('#') + QString::number(requestId);
  const auto callback = callbacks_.take(key);
  if (callback) callback(output, ok, imageData, imageMime);
}

} // namespace lazycoder
