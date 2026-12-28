// LazyCoder web backend: HTTP API for the Next.js front-end in web/frontend.
//
//   GET    /api/health                 liveness + storage status
//   POST   /api/auth/register|login    -> {token,id,name,email}
//   GET    /api/auth/me                current user (Bearer/x-lazycoder-user-token)
//   GET    /api/models                 engines + document kinds catalog
//   POST   /api/endpoint/models        list models on a BYO endpoint {baseUrl,apiKey}
//   POST   /api/chat                   streamed chat (SSE), persists to Postgres/SQLite
//   GET|POST        /api/sessions      list / create sessions, ?project=&search=
//   GET|PATCH|DELETE /api/sessions/:id
//   GET|POST        /api/projects      + DELETE /api/projects/:id
//   GET|POST|DELETE /api/skills        per-user SKILL.md-style skills
//   GET|POST|DELETE /api/mcp/servers   + GET /api/mcp/tools
//   GET|POST|DELETE /api/artifacts
//   POST   /api/files                  base64 upload -> stored + extracted text
//   GET|POST|DELETE /api/memory        Neo4j memory facts (SQL fallback)
//   POST   /api/documents              JSON -> PDF/XLSX/DOCX/CSV/MD/TXT/HTML file
//   POST   /api/documents/parse        uploaded file -> editable JSON (for editing)
//
// Configuration: LAZYCODER_WEB_PORT, LAZYCODER_WEB_PG (Postgres conn string or
// URL; database lazycoderweb), LAZYCODER_WEB_SQLITE (fallback file),
// LAZYCODER_WEB_NEO4J_URL/_AUTH (or _USER/_PASSWORD), plus per-request BYO
// headers x-lazycoder-base-url / x-lazycoder-api-key / x-lazycoder-engine /
// x-lazycoder-model. Guests without a token use the "local" user scope.
#include "chatproxy.h"
#include "documents.h"
#include "storage.h"
#include "httpserver.h"

#include <QEventLoop>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUuid>

namespace {

QJsonObject bodyObject(const lcweb::Request &request)
{
  return QJsonDocument::fromJson(request.body).object();
}

void jsonReply(lcweb::Response &response, int status, const QJsonObject &object)
{
  response.begin(status, "application/json");
  response.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
  response.end();
}

void arrayReply(lcweb::Response &response, int status, const QJsonArray &array)
{
  response.begin(status, "application/json");
  response.write(QJsonDocument(array).toJson(QJsonDocument::Compact));
  response.end();
}

QString pathTail(const QString &path, const QString &prefix)
{
  QString tail = path.mid(prefix.size());
  // request.path keeps the query string (Request::query parses it from
  // there), so the tail id must stop at '?' as well as '/'.
  int cut = tail.indexOf(QLatin1Char('/'));
  const int query = tail.indexOf(QLatin1Char('?'));
  if (query >= 0 && (cut < 0 || query < cut)) cut = query;
  if (cut >= 0) tail = tail.left(cut);
  return QString::fromUtf8(QByteArray::fromPercentEncoding(tail.toUtf8()));
}

} // namespace

int main(int argc, char *argv[])
{
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
  QGuiApplication app(argc, argv);
  QCoreApplication::setApplicationName(QStringLiteral("LazyCoderWebBackend"));
  QCoreApplication::setApplicationVersion(QStringLiteral("0.2.0"));

  const int portEnv = qEnvironmentVariableIntValue("LAZYCODER_WEB_PORT");
  const int port = portEnv > 0 ? portEnv : 8788;

  lcweb::HttpServer server;
  lcweb::ChatProxy proxy;
  lcweb::Storage storage;
  proxy.builtins().setStorage(&storage);

  const auto userIdFor = [&storage](const lcweb::Request &request) {
    QString token = request.headers.value(QStringLiteral("x-lazycoder-user-token"));
    if (token.isEmpty()) {
      const QString auth = request.headers.value(QStringLiteral("authorization"));
      if (auth.startsWith(QStringLiteral("Bearer "), Qt::CaseInsensitive))
        token = auth.mid(7).trimmed();
    }
    if (!token.isEmpty()) {
      const QJsonObject user = storage.userForToken(token);
      if (!user.isEmpty()) return user;
    }
    const QString queryUser = request.query(QStringLiteral("user"));
    return QJsonObject{{QStringLiteral("id"), queryUser.isEmpty() ? QStringLiteral("local") : queryUser}};
  };
  const auto userId = [&](const lcweb::Request &request) {
    return userIdFor(request).value(QStringLiteral("id")).toString(QStringLiteral("local"));
  };

  const auto routeConfigFor = [](const lcweb::Request &request) {
    lcweb::RouteConfig config;
    config.baseUrl = request.headers.value(QStringLiteral("x-lazycoder-base-url"),
        qEnvironmentVariable("LAZYCODER_WEB_BASE_URL", config.baseUrl));
    config.apiKey = request.headers.value(QStringLiteral("x-lazycoder-api-key"),
        qEnvironmentVariable("LAZYCODER_WEB_API_KEY"));
    config.engine = request.headers.value(QStringLiteral("x-lazycoder-engine"),
        qEnvironmentVariable("LAZYCODER_WEB_ENGINE", QStringLiteral("local")));
    config.model = request.headers.value(QStringLiteral("x-lazycoder-model"),
        qEnvironmentVariable("LAZYCODER_WEB_MODEL"));
    config.cliPath = qEnvironmentVariable("LAZYCODER_WEB_CLI_PATH");
    return config;
  };

  server.route(QStringLiteral("GET"), QStringLiteral("/api/health"),
               [&storage](const lcweb::Request &, lcweb::Response &response) {
    jsonReply(response, 200, QJsonObject{{QStringLiteral("ok"), true},
                                         {QStringLiteral("service"), QStringLiteral("lazycoder-web-backend")},
                                         {QStringLiteral("version"), QStringLiteral("0.2.0")},
                                         {QStringLiteral("storage"), storage.statusJson()}});
  });
  server.route(QStringLiteral("GET"), QStringLiteral("/api/storage"),
               [&storage](const lcweb::Request &, lcweb::Response &response) {
    jsonReply(response, 200, QJsonObject{{QStringLiteral("status"), storage.status()},
                                         {QStringLiteral("detail"), storage.statusJson()}});
  });

  // --- auth -------------------------------------------------------------------
  server.route(QStringLiteral("POST"), QStringLiteral("/api/auth/register"),
               [&storage](const lcweb::Request &request, lcweb::Response &response) {
    const QJsonObject body = bodyObject(request);
    const QJsonObject user = storage.registerUser(
        body.value(QStringLiteral("name")).toString(),
        body.value(QStringLiteral("email")).toString(),
        body.value(QStringLiteral("password")).toString());
    const bool ok = user.contains(QStringLiteral("token"));
    jsonReply(response, ok ? 200 : 400, user);
  });
  server.route(QStringLiteral("POST"), QStringLiteral("/api/auth/login"),
               [&storage](const lcweb::Request &request, lcweb::Response &response) {
    const QJsonObject body = bodyObject(request);
    const QJsonObject user = storage.loginUser(body.value(QStringLiteral("email")).toString(),
                                               body.value(QStringLiteral("password")).toString());
    jsonReply(response, user.contains(QStringLiteral("token")) ? 200 : 401, user);
  });
  server.route(QStringLiteral("POST"), QStringLiteral("/api/auth/logout"),
               [&storage](const lcweb::Request &request, lcweb::Response &response) {
    QString token = request.headers.value(QStringLiteral("x-lazycoder-user-token"));
    if (token.isEmpty()) token = bodyObject(request).value(QStringLiteral("token")).toString();
    storage.logoutToken(token);
    jsonReply(response, 200, QJsonObject{{QStringLiteral("ok"), true}});
  });
  server.route(QStringLiteral("GET"), QStringLiteral("/api/auth/me"),
               [&userIdFor](const lcweb::Request &request, lcweb::Response &response) {
    const QJsonObject user = userIdFor(request);
    const bool authed = user.contains(QStringLiteral("email"));
    jsonReply(response, authed ? 200 : 401,
              authed ? user : QJsonObject{{QStringLiteral("error"), QStringLiteral("not signed in")},
                                          {QStringLiteral("id"), QStringLiteral("local")}});
  });

  // --- models -------------------------------------------------------------------
  server.route(QStringLiteral("GET"), QStringLiteral("/api/models"),
               [&proxy](const lcweb::Request &, lcweb::Response &response) {
    jsonReply(response, 200, proxy.modelCatalog());
  });
  server.route(QStringLiteral("POST"), QStringLiteral("/api/endpoint/models"),
               [](const lcweb::Request &request, lcweb::Response &response) {
    const QJsonObject body = bodyObject(request);
    QString base = body.value(QStringLiteral("baseUrl")).toString(
        request.headers.value(QStringLiteral("x-lazycoder-base-url")));
    const QString apiKey = body.value(QStringLiteral("apiKey")).toString(
        request.headers.value(QStringLiteral("x-lazycoder-api-key")));
    while (base.endsWith(QLatin1Char('/'))) base.chop(1);
    if (base.isEmpty()) {
      jsonReply(response, 400, QJsonObject{{QStringLiteral("error"), QStringLiteral("baseUrl is required")}});
      return;
    }
    QNetworkAccessManager manager;
    QNetworkRequest upstream{QUrl(base + QStringLiteral("/models"))};
    if (!apiKey.isEmpty()) upstream.setRawHeader("Authorization", "Bearer " + apiKey.toUtf8());
    QNetworkReply *reply = manager.get(upstream);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timer.start(10000);
    loop.exec();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray data = reply->readAll();
    reply->deleteLater();
    if (status < 200 || status >= 300) {
      jsonReply(response, 502, QJsonObject{{QStringLiteral("error"), QStringLiteral("endpoint returned %1").arg(status)},
                                           {QStringLiteral("detail"), QString::fromUtf8(data).left(300)}});
      return;
    }
    QJsonArray models;
    for (const QJsonValue &value : QJsonDocument::fromJson(data).object()
                                       .value(QStringLiteral("data")).toArray())
      models.append(value.toObject().value(QStringLiteral("id")).toString());
    jsonReply(response, 200, QJsonObject{{QStringLiteral("models"), models}});
  });

  // --- sessions -------------------------------------------------------------------
  server.route(QStringLiteral("GET"), QStringLiteral("/api/sessions"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    const int limit = request.query(QStringLiteral("limit")).toInt();
    arrayReply(response, 200, storage.sessions(userId(request), request.query(QStringLiteral("project")),
                                               request.query(QStringLiteral("search")),
                                               limit > 0 ? limit : 100));
  });
  server.route(QStringLiteral("POST"), QStringLiteral("/api/sessions"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    const QJsonObject body = bodyObject(request);
    const QString id = body.value(QStringLiteral("id")).toString().isEmpty()
        ? QUuid::createUuid().toString(QUuid::WithoutBraces)
        : body.value(QStringLiteral("id")).toString();
    const QString uid = userId(request);
    storage.ensureSession(id, uid, body.value(QStringLiteral("projectId")).toString(),
                          body.value(QStringLiteral("title")).toString(),
                          body.value(QStringLiteral("model")).toString());
    jsonReply(response, 200, storage.session(id, uid));
  });
  const QString sessionsPrefix = QStringLiteral("/api/sessions/");
  server.routePrefix(sessionsPrefix, [&storage, userId, &sessionsPrefix](const lcweb::Request &request,
                                                         lcweb::Response &response) {
    const QString id = pathTail(request.path, sessionsPrefix);
    const QString uid = userId(request);
    if (request.method == QLatin1String("GET")) {
      const QJsonObject session = storage.session(id, uid);
      jsonReply(response, session.isEmpty() ? 404 : 200,
                session.isEmpty() ? QJsonObject{{QStringLiteral("error"), QStringLiteral("not found")}} : session);
    } else if (request.method == QLatin1String("PATCH") || request.method == QLatin1String("POST")) {
      const bool ok = storage.updateSession(id, uid, bodyObject(request));
      jsonReply(response, ok ? 200 : 404, QJsonObject{{QStringLiteral("ok"), ok}});
    } else if (request.method == QLatin1String("DELETE")) {
      const bool ok = storage.deleteSession(id, uid);
      jsonReply(response, ok ? 200 : 404, QJsonObject{{QStringLiteral("ok"), ok}});
    } else {
      jsonReply(response, 405, QJsonObject{{QStringLiteral("error"), QStringLiteral("method not allowed")}});
    }
  });

  // --- projects ---------------------------------------------------------------------
  server.route(QStringLiteral("GET"), QStringLiteral("/api/projects"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    arrayReply(response, 200, storage.projects(userId(request)));
  });
  server.route(QStringLiteral("POST"), QStringLiteral("/api/projects"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    const QJsonObject body = bodyObject(request);
    const QString id = storage.createProject(userId(request),
                                             body.value(QStringLiteral("name")).toString(),
                                             body.value(QStringLiteral("description")).toString());
    jsonReply(response, id.isEmpty() ? 400 : 200,
              QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("ok"), !id.isEmpty()}});
  });
  server.routePrefix(QStringLiteral("/api/projects/"),
                     [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    const bool ok = storage.deleteProject(pathTail(request.path, QStringLiteral("/api/projects/")),
                                          userId(request));
    jsonReply(response, ok ? 200 : 404, QJsonObject{{QStringLiteral("ok"), ok}});
  });

  // --- skills --------------------------------------------------------------------------
  server.route(QStringLiteral("GET"), QStringLiteral("/api/skills"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    QJsonArray out;
    for (const lcweb::StoredSkill &skill : storage.skills(userId(request)))
      out.append(QJsonObject{{QStringLiteral("name"), skill.name},
                             {QStringLiteral("description"), skill.description},
                             {QStringLiteral("body"), skill.body}});
    arrayReply(response, 200, out);
  });
  server.route(QStringLiteral("POST"), QStringLiteral("/api/skills"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    const QJsonObject body = bodyObject(request);
    const bool ok = storage.upsertSkill(userId(request),
                                        body.value(QStringLiteral("name")).toString(),
                                        body.value(QStringLiteral("description")).toString(),
                                        body.value(QStringLiteral("body")).toString());
    jsonReply(response, ok ? 200 : 400,
              QJsonObject{{QStringLiteral("ok"), ok},
                          {QStringLiteral("error"), ok ? QString() : QStringLiteral("name is required")}});
  });
  server.route(QStringLiteral("DELETE"), QStringLiteral("/api/skills"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    const QString name = request.query(QStringLiteral("name")).isEmpty()
        ? bodyObject(request).value(QStringLiteral("name")).toString()
        : request.query(QStringLiteral("name"));
    const bool ok = storage.removeSkill(userId(request), name);
    jsonReply(response, ok ? 200 : 404, QJsonObject{{QStringLiteral("ok"), ok}});
  });

  // --- MCP -------------------------------------------------------------------------------
  server.route(QStringLiteral("GET"), QStringLiteral("/api/mcp/servers"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    arrayReply(response, 200, storage.mcpServers(userId(request)));
  });
  server.route(QStringLiteral("POST"), QStringLiteral("/api/mcp/servers"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    const QJsonObject saved = storage.upsertMcpServer(userId(request), bodyObject(request));
    jsonReply(response, saved.contains(QStringLiteral("error")) ? 400 : 200, saved);
  });
  server.route(QStringLiteral("DELETE"), QStringLiteral("/api/mcp/servers"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    const QString id = request.query(QStringLiteral("id")).isEmpty()
        ? bodyObject(request).value(QStringLiteral("id")).toString()
        : request.query(QStringLiteral("id"));
    const bool ok = storage.removeMcpServer(id, userId(request));
    jsonReply(response, ok ? 200 : 404, QJsonObject{{QStringLiteral("ok"), ok}});
  });
  server.route(QStringLiteral("GET"), QStringLiteral("/api/mcp/tools"),
               [&storage, &proxy, userId](const lcweb::Request &request, lcweb::Response &response) {
    proxy.mcp().setServers(storage.mcpServerList(userId(request)));
    jsonReply(response, 200, QJsonObject{{QStringLiteral("tools"), proxy.mcp().toolsJson()},
                                         {QStringLiteral("errors"), QJsonArray::fromStringList(proxy.mcp().lastErrors())}});
  });

  // --- built-in connector tools ---------------------------------------------------------------------
  server.route(QStringLiteral("GET"), QStringLiteral("/api/mcp/builtins"),
               [&proxy](const lcweb::Request &request, lcweb::Response &response) {
    QStringList groups = lcweb::BuiltinTools::groupNames();
    const QString only = request.query(QStringLiteral("groups"));
    if (!only.isEmpty()) groups = only.split(QLatin1Char(','));
    jsonReply(response, 200, QJsonObject{{QStringLiteral("groups"), QJsonArray::fromStringList(lcweb::BuiltinTools::groupNames())},
                                         {QStringLiteral("tools"), proxy.builtins().toolsJson(groups)}});
  });
  server.route(QStringLiteral("POST"), QStringLiteral("/api/mcp/builtins/call"),
               [&proxy, userId](const lcweb::Request &request, lcweb::Response &response) {
    const QJsonObject body = bodyObject(request);
    bool ok = false;
    const QString output = proxy.builtins().call(
        body.value(QStringLiteral("name")).toString(),
        body.value(QStringLiteral("arguments")).toObject(),
        userId(request), &ok);
    jsonReply(response, ok ? 200 : 400, QJsonObject{{QStringLiteral("ok"), ok},
                                                    {QStringLiteral("output"), output}});
  });

  // --- artifacts ----------------------------------------------------------------------------
  server.route(QStringLiteral("GET"), QStringLiteral("/api/artifacts"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    arrayReply(response, 200, storage.artifacts(userId(request), request.query(QStringLiteral("session"))));
  });
  server.route(QStringLiteral("POST"), QStringLiteral("/api/artifacts"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    const QJsonObject saved = storage.upsertArtifact(userId(request), bodyObject(request));
    jsonReply(response, saved.contains(QStringLiteral("error")) ? 400 : 200, saved);
  });
  server.route(QStringLiteral("DELETE"), QStringLiteral("/api/artifacts"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    const QString id = request.query(QStringLiteral("id")).isEmpty()
        ? bodyObject(request).value(QStringLiteral("id")).toString()
        : request.query(QStringLiteral("id"));
    const bool ok = storage.removeArtifact(id, userId(request));
    jsonReply(response, ok ? 200 : 404, QJsonObject{{QStringLiteral("ok"), ok}});
  });

  // --- files ----------------------------------------------------------------------------------
  server.route(QStringLiteral("POST"), QStringLiteral("/api/files"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    const QJsonObject body = bodyObject(request);
    lcweb::StoredFile file;
    file.userId = userId(request);
    file.sessionId = body.value(QStringLiteral("sessionId")).toString();
    file.name = body.value(QStringLiteral("name")).toString(QStringLiteral("file"));
    file.mime = body.value(QStringLiteral("mime")).toString();
    file.bytes = QByteArray::fromBase64(body.value(QStringLiteral("dataBase64")).toString().toUtf8());
    if (file.bytes.isEmpty()) {
      jsonReply(response, 400, QJsonObject{{QStringLiteral("error"), QStringLiteral("dataBase64 is required")}});
      return;
    }
    const QString id = storage.saveFile(file);
    const QJsonObject parsed = lcweb::parseDocument(file.bytes, file.name);
    QString text = parsed.value(QStringLiteral("text")).toString();
    if (text.isEmpty() && parsed.contains(QStringLiteral("table")))
      text = QJsonDocument(parsed.value(QStringLiteral("table")).toObject()).toJson(QJsonDocument::Compact);
    if (text.isEmpty() && parsed.contains(QStringLiteral("sheets")))
      text = QJsonDocument(parsed.value(QStringLiteral("sheets")).toArray()).toJson(QJsonDocument::Compact);
    jsonReply(response, id.isEmpty() ? 500 : 200,
              QJsonObject{{QStringLiteral("id"), id},
                          {QStringLiteral("name"), file.name},
                          {QStringLiteral("mime"), file.mime},
                          {QStringLiteral("size"), file.bytes.size()},
                          {QStringLiteral("kind"), parsed.value(QStringLiteral("kind")).toString()},
                          {QStringLiteral("text"), text.left(30000)},
                          {QStringLiteral("parsed"), parsed}});
  });
  server.route(QStringLiteral("GET"), QStringLiteral("/api/files"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    arrayReply(response, 200, storage.files(userId(request), request.query(QStringLiteral("session"))));
  });
  server.routePrefix(QStringLiteral("/api/files/"),
                     [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    if (request.method != QLatin1String("GET")) {
      jsonReply(response, 405, QJsonObject{{QStringLiteral("error"), QStringLiteral("method not allowed")}});
      return;
    }
    const QString id = pathTail(request.path, QStringLiteral("/api/files/"));
    lcweb::StoredFile file;
    if (!storage.fileBytes(id, userId(request), &file)) {
      jsonReply(response, 404, QJsonObject{{QStringLiteral("error"), QStringLiteral("not found")}});
      return;
    }
    QString mime = file.mime.trimmed();
    if (mime.isEmpty()) mime = QStringLiteral("application/octet-stream");
    const bool download = request.query(QStringLiteral("download")) == QLatin1String("1");
    QString safeName = file.name;
    safeName.replace(QLatin1Char('"'), QLatin1Char('_'));
    safeName.replace(QLatin1Char('\r'), QLatin1Char('_'));
    safeName.replace(QLatin1Char('\n'), QLatin1Char('_'));
    response.begin(200, mime.toUtf8(), {
        {QStringLiteral("Content-Disposition"),
         QStringLiteral("%1; filename=\"%2\"")
             .arg(download ? QStringLiteral("attachment") : QStringLiteral("inline"), safeName)},
        {QStringLiteral("Cache-Control"), QStringLiteral("no-store")}});
    response.write(file.bytes);
    response.end();
  });

  // --- memory ------------------------------------------------------------------------------------
  server.route(QStringLiteral("GET"), QStringLiteral("/api/memory"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    jsonReply(response, 200, QJsonObject{{QStringLiteral("facts"), storage.memoryFacts(userId(request))},
                                         {QStringLiteral("backend"), storage.neo4jReady() ? QStringLiteral("neo4j") : QStringLiteral("sql")}});
  });
  server.route(QStringLiteral("POST"), QStringLiteral("/api/memory"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    const QJsonObject body = bodyObject(request);
    const QString uid = userId(request);
    if (!body.value(QStringLiteral("fact")).toString().trimmed().isEmpty())
      storage.rememberFact(uid, body.value(QStringLiteral("fact")).toString());
    for (const QJsonValue &fact : body.value(QStringLiteral("facts")).toArray())
      storage.rememberFact(uid, fact.toString());
    jsonReply(response, 200, QJsonObject{{QStringLiteral("ok"), true}});
  });
  server.route(QStringLiteral("DELETE"), QStringLiteral("/api/memory"),
               [&storage, userId](const lcweb::Request &request, lcweb::Response &response) {
    const QString uid = userId(request);
    if (request.query(QStringLiteral("all")) == QLatin1String("1")) {
      storage.clearFacts(uid);
    } else {
      const QString fact = request.query(QStringLiteral("fact")).isEmpty()
          ? bodyObject(request).value(QStringLiteral("fact")).toString()
          : request.query(QStringLiteral("fact"));
      storage.removeFact(uid, fact);
    }
    jsonReply(response, 200, QJsonObject{{QStringLiteral("ok"), true}});
  });

  // --- chat + documents ------------------------------------------------------------------------------
  server.route(QStringLiteral("POST"), QStringLiteral("/api/chat"),
               [&proxy, &storage, routeConfigFor, userId](const lcweb::Request &request,
                                                           lcweb::Response &response) {
    const QJsonObject body = bodyObject(request);
    const QString sessionId = request.headers.value(QStringLiteral("x-lazycoder-session-id"),
                                                    body.value(QStringLiteral("sessionId")).toString());
    proxy.builtins().setStorage(&storage);
    proxy.handleChat(request, response, routeConfigFor(request), &storage, sessionId, userId(request));
  });
  server.route(QStringLiteral("POST"), QStringLiteral("/api/documents"),
               [](const lcweb::Request &request, lcweb::Response &response) {
    lcweb::handleDocuments(request, response);
  });
  server.route(QStringLiteral("POST"), QStringLiteral("/api/documents/parse"),
               [](const lcweb::Request &request, lcweb::Response &response) {
    lcweb::handleDocumentParse(request, response);
  });

  if (!server.listen(quint16(port))) {
    qCritical("lazycoder-web-backend: cannot listen on port %d", port);
    return 1;
  }
  qInfo("lazycoder-web-backend listening on http://127.0.0.1:%u", unsigned(server.port()));
  return app.exec();
}
