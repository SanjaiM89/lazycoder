#include "builtin.h"
#include "dockersandbox.h"
#include "storage.h"

#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QTimer>
#include <QUuid>
#include <cmath>

namespace lcweb {

namespace {

struct ToolDef {
  const char *qualified;
  const char *group;
  const char *description;
  const char *schemaJson;
};

const ToolDef kTools[] = {
    {"lazy__web_search", "web", "Search the web (DuckDuckGo, no API key needed). Returns titles, URLs and snippets.",
     R"json({"type":"object","properties":{"query":{"type":"string","description":"Search query"},"count":{"type":"integer","description":"Max results (default 8)"}},"required":["query"]})json"},
    {"lazy__web_fetch", "web", "Fetch a URL and return its readable text content.",
     R"json({"type":"object","properties":{"url":{"type":"string","description":"http(s) URL to fetch"},"max_chars":{"type":"integer","description":"Cap returned text (default 12000)"}},"required":["url"]})json"},
    {"lazy__datetime", "utilities", "Current date/time (UTC and local), ISO format and Unix timestamp.",
     R"json({"type":"object","properties":{}})json"},
    {"lazy__calculator", "utilities", "Evaluate an arithmetic expression safely (numbers, + - * / % ^ parentheses, sqrt/abs/log/ln/exp/sin/cos/tan, pi, e).",
     R"json({"type":"object","properties":{"expression":{"type":"string","description":"e.g. (1200+340)*1.18"}},"required":["expression"]})json"},
    {"lazy__list_files", "files", "List files in the LazyCoder workspace (confined directory on the server).",
     R"json({"type":"object","properties":{"path":{"type":"string","description":"Subdirectory relative to workspace (default root)"}}})json"},
    {"lazy__read_file", "files", "Read a text file from the workspace.",
     R"json({"type":"object","properties":{"path":{"type":"string","description":"Path relative to workspace"}},"required":["path"]})json"},
    {"lazy__write_file", "files", "Write (create or overwrite) a text file in the workspace.",
     R"json({"type":"object","properties":{"path":{"type":"string"},"content":{"type":"string"}},"required":["path","content"]})json"},
    {"lazy__git_status", "git", "git status of the workspace repository (read-only).",
     R"json({"type":"object","properties":{}})json"},
    {"lazy__git_log", "git", "Recent git log of the workspace repository (read-only).",
     R"json({"type":"object","properties":{"count":{"type":"integer","description":"Commits (default 10)"}}})json"},
    {"lazy__git_diff", "git", "git diff of the workspace repository (read-only).",
     R"json({"type":"object","properties":{"path":{"type":"string","description":"Optional path to diff"}}})json"},
    {"lazy__postgres_query", "data", "Run a read-only SELECT query against the configured PostgreSQL database (lazycoderweb).",
     R"json({"type":"object","properties":{"sql":{"type":"string","description":"A single SELECT or WITH query"}},"required":["sql"]})json"},
    {"lazy__sqlite_query", "data", "Run a read-only SELECT query against a SQLite file inside the workspace.",
     R"json({"type":"object","properties":{"file":{"type":"string","description":"Path relative to workspace"},"sql":{"type":"string"}},"required":["file","sql"]})json"},
    {"lazy__memory_search", "memory", "Search things LazyCoder remembers about this user (Neo4j memory graph).",
     R"json({"type":"object","properties":{"query":{"type":"string","description":"Optional substring filter"}}})json"},
    {"lazy__remember", "memory", "Save a fact about this user to long-term memory (Neo4j).",
     R"json({"type":"object","properties":{"fact":{"type":"string"}},"required":["fact"]})json"},
    {"lazy__sandbox_run", "sandbox", "Run Python code inside an isolated Docker sandbox (no network, CPU/memory limited). A fresh container is created for the run and removed after it. The user's own workspace is mounted at /workspace, so files written there (PDF, XLSX, DOCX, PNG…) stay in the user's workspace. Installed libraries: reportlab, openpyxl, python-docx, python-pptx, pillow, matplotlib, pandas.",
     R"json({"type":"object","properties":{"code":{"type":"string","description":"Python source code to run"},"timeout":{"type":"integer","description":"Timeout in seconds (default 30, max 120)"}},"required":["code"]})json"},
};

QNetworkAccessManager &net()
{
  static QNetworkAccessManager manager;
  return manager;
}

QByteArray httpGet(const QUrl &url, int timeoutMs, int *statusOut, QString *finalUrl)
{
  QUrl current = url;
  for (int hop = 0; hop <= 5; ++hop) {
    QNetworkRequest request(current);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("Mozilla/5.0 (LazyCoderWeb; compatible)"));
    QNetworkReply *reply = net().get(request);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timer.start(timeoutMs);
    loop.exec();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray location = reply->rawHeader("Location");
    const QByteArray data = reply->readAll();
    reply->deleteLater();
    if (statusOut) *statusOut = status;
    if (finalUrl) *finalUrl = current.toString();
    if (status >= 300 && status < 400 && !location.isEmpty()) {
      current = current.resolved(QUrl(QString::fromUtf8(location)));
      continue;
    }
    return data;
  }
  if (statusOut) *statusOut = -1;
  return {};
}

QString stripTags(const QString &html)
{
  QString text = html;
  text.remove(QRegularExpression(QStringLiteral("(?is)<(script|style)[^>]*>.*?</\\1>")));
  text.replace(QRegularExpression(QStringLiteral("(?i)<br\\s*/?>")), QStringLiteral("\n"));
  text.replace(QRegularExpression(QStringLiteral("(?i)</(p|div|li|tr|h[1-6]|section|article)>")),
               QStringLiteral("\n"));
  text.replace(QRegularExpression(QStringLiteral("<[^>]+>")), QStringLiteral(" "));
  text.replace(QStringLiteral("&nbsp;"), QStringLiteral(" "));
  text.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
  text.replace(QStringLiteral("&lt;"), QStringLiteral("<"));
  text.replace(QStringLiteral("&gt;"), QStringLiteral(">"));
  text.replace(QStringLiteral("&quot;"), QStringLiteral("\""));
  text.replace(QStringLiteral("&#39;"), QStringLiteral("'"));
  text.replace(QRegularExpression(QStringLiteral("&#[0-9]+;")), QStringLiteral(" "));
  // Collapse runs of blanks but keep line breaks.
  QStringList lines;
  for (const QString &line : text.split(QLatin1Char('\n'))) {
    const QString trimmed = line.simplified();
    if (!trimmed.isEmpty()) lines.append(trimmed);
  }
  return lines.join(QLatin1Char('\n'));
}

bool isReadOnlySql(const QString &sql, QString *cleaned)
{
  QString text = sql.trimmed();
  while (text.endsWith(QLatin1Char(';'))) text.chop(1);
  text = text.trimmed();
  if (text.contains(QLatin1Char(';'))) return false;
  const QString lower = text.toLower();
  if (!lower.startsWith(QStringLiteral("select")) && !lower.startsWith(QStringLiteral("with")))
    return false;
  static const QRegularExpression writeRe(
      QStringLiteral("\\b(insert|update|delete|drop|alter|create|truncate|grant|revoke|copy|call)\\b"),
      QRegularExpression::CaseInsensitiveOption);
  if (writeRe.match(text).hasMatch()) return false;
  if (cleaned) *cleaned = text;
  return true;
}

QString queryToText(QSqlQuery &query)
{
  QStringList lines;
  const int cols = query.record().count();
  QStringList header;
  for (int i = 0; i < cols; ++i) header << query.record().fieldName(i);
  lines << header.join(QStringLiteral(" | "));
  int rows = 0;
  while (query.next() && rows < 50) {
    QStringList cells;
    for (int i = 0; i < cols; ++i) cells << query.value(i).toString();
    lines << cells.join(QStringLiteral(" | "));
    ++rows;
  }
  if (rows == 50) lines << QStringLiteral("… (truncated at 50 rows)");
  return lines.join(QLatin1Char('\n'));
}

// --- calculator (recursive descent over a sanitized token stream) ----------
struct Calculator {
  QString text;
  int pos = 0;
  bool failed = false;

  void skipWs() { while (pos < text.size() && text.at(pos).isSpace()) ++pos; }
  bool eat(QChar ch)
  {
    skipWs();
    if (pos < text.size() && text.at(pos) == ch) { ++pos; return true; }
    return false;
  }
  double parseExpr()
  {
    double value = parseTerm();
    while (true) {
      skipWs();
      if (eat(QLatin1Char('+'))) value += parseTerm();
      else if (eat(QLatin1Char('-')) ) value -= parseTerm();
      else break;
    }
    return value;
  }
  double parseTerm()
  {
    double value = parseFactor();
    while (true) {
      skipWs();
      if (eat(QLatin1Char('*'))) value *= parseFactor();
      else if (eat(QLatin1Char('/'))) {
        const double divisor = parseFactor();
        if (divisor == 0) { failed = true; return 0; }
        value /= divisor;
      } else if (eat(QLatin1Char('%'))) {
        const double divisor = parseFactor();
        if (divisor == 0) { failed = true; return 0; }
        value = std::fmod(value, divisor);
      } else break;
    }
    return value;
  }
  double parseFactor()
  {
    double base = parseUnary();
    skipWs();
    if (eat(QLatin1Char('^'))) base = std::pow(base, parseFactor());
    return base;
  }
  double parseUnary()
  {
    skipWs();
    if (eat(QLatin1Char('-'))) return -parseUnary();
    if (eat(QLatin1Char('+'))) return parseUnary();
    return parseAtom();
  }
  double parseAtom()
  {
    skipWs();
    if (eat(QLatin1Char('('))) {
      const double value = parseExpr();
      if (!eat(QLatin1Char(')'))) failed = true;
      return value;
    }
    int start = pos;
    while (pos < text.size()
           && (text.at(pos).isDigit() || text.at(pos) == QLatin1Char('.')))
      ++pos;
    if (pos > start) {
      bool ok = false;
      const double value = text.mid(start, pos - start).toDouble(&ok);
      if (!ok) failed = true;
      return value;
    }
    start = pos;
    while (pos < text.size() && text.at(pos).isLetter()) ++pos;
    const QString name = text.mid(start, pos - start).toLower();
    if (name == QLatin1String("pi")) return 3.14159265358979323846;
    if (name == QLatin1String("e")) return 2.71828182845904523536;
    if (eat(QLatin1Char('('))) {
      const double arg = parseExpr();
      if (!eat(QLatin1Char(')'))) failed = true;
      if (name == QLatin1String("sqrt")) return std::sqrt(arg);
      if (name == QLatin1String("abs")) return std::fabs(arg);
      if (name == QLatin1String("log")) return std::log10(arg);
      if (name == QLatin1String("ln")) return std::log(arg);
      if (name == QLatin1String("exp")) return std::exp(arg);
      if (name == QLatin1String("sin")) return std::sin(arg);
      if (name == QLatin1String("cos")) return std::cos(arg);
      if (name == QLatin1String("tan")) return std::tan(arg);
    }
    failed = true;
    return 0;
  }
};

} // namespace

QStringList BuiltinTools::groupNames()
{
  return {QStringLiteral("web"), QStringLiteral("files"), QStringLiteral("git"),
          QStringLiteral("data"), QStringLiteral("memory"), QStringLiteral("utilities"),
          QStringLiteral("sandbox")};
}

QString BuiltinTools::groupOf(const QString &qualifiedName)
{
  for (const ToolDef &tool : kTools)
    if (qualifiedName == QLatin1String(tool.qualified)) return QString::fromLatin1(tool.group);
  return QString();
}

QJsonArray BuiltinTools::toolDefinitions(const QStringList &enabledGroups) const
{
  QJsonArray out;
  for (const ToolDef &tool : kTools) {
    if (!enabledGroups.contains(QString::fromLatin1(tool.group))) continue;
    out.append(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("function")},
        {QStringLiteral("function"),
         QJsonObject{{QStringLiteral("name"), QString::fromLatin1(tool.qualified)},
                     {QStringLiteral("description"), QString::fromLatin1(tool.description)},
                     {QStringLiteral("parameters"),
                      QJsonDocument::fromJson(QString::fromLatin1(tool.schemaJson).toUtf8()).object()}}}});
  }
  return out;
}

QJsonArray BuiltinTools::toolsJson(const QStringList &enabledGroups) const
{
  QJsonArray out;
  for (const ToolDef &tool : kTools) {
    if (!enabledGroups.contains(QString::fromLatin1(tool.group))) continue;
    out.append(QJsonObject{{QStringLiteral("server"), QStringLiteral("LazyCoder (built-in)")},
                           {QStringLiteral("name"), QString::fromLatin1(tool.qualified).mid(6)},
                           {QStringLiteral("qualified_name"), QString::fromLatin1(tool.qualified)},
                           {QStringLiteral("group"), QString::fromLatin1(tool.group)},
                           {QStringLiteral("description"), QString::fromLatin1(tool.description)},
                           {QStringLiteral("input_schema"),
                            QJsonDocument::fromJson(QString::fromLatin1(tool.schemaJson).toUtf8()).object()}});
  }
  return out;
}

QString BuiltinTools::workspaceRoot() const
{
  QString root = qEnvironmentVariable("LAZYCODER_WEB_WORKSPACE").trimmed();
  if (root.isEmpty())
    root = QDir::currentPath() + QStringLiteral("/lazycoder-workspace");
  QDir dir(root);
  if (!dir.exists()) dir.mkpath(QStringLiteral("."));
  return QDir(root).absolutePath();
}

bool BuiltinTools::resolveInWorkspace(const QString &relative, QString *absolute) const
{
  const QString root = workspaceRoot();
  const QString candidate = QDir::cleanPath(QDir(root).filePath(
      relative.isEmpty() ? QStringLiteral(".") : relative));
  if (candidate != root && !candidate.startsWith(root + QLatin1Char('/'))) return false;
  if (absolute) *absolute = candidate;
  return true;
}

QString BuiltinTools::call(const QString &qualifiedName, const QJsonObject &arguments,
                           const QString &userId, bool *ok)
{
  if (ok) *ok = true;
  const QString tool = qualifiedName;
  const auto fail = [&](const QString &message) {
    if (ok) *ok = false;
    return message;
  };
  if (tool == QLatin1String("lazy__web_search")) return callWebSearch(arguments, ok);
  if (tool == QLatin1String("lazy__web_fetch")) return callWebFetch(arguments, ok);
  if (tool == QLatin1String("lazy__datetime")) return callDatetime(arguments, ok);
  if (tool == QLatin1String("lazy__calculator")) return callCalculator(arguments, ok);
  if (tool == QLatin1String("lazy__list_files")) return callListFiles(arguments, ok);
  if (tool == QLatin1String("lazy__read_file")) return callReadFile(arguments, ok);
  if (tool == QLatin1String("lazy__write_file")) return callWriteFile(arguments, ok);
  if (tool.startsWith(QStringLiteral("lazy__git_"))) return callGit(tool, arguments, ok);
  if (tool == QLatin1String("lazy__postgres_query")) return callPostgresQuery(arguments, ok);
  if (tool == QLatin1String("lazy__sqlite_query")) return callSqliteQuery(arguments, ok);
  if (tool == QLatin1String("lazy__memory_search")) return callMemorySearch(arguments, userId, ok);
  if (tool == QLatin1String("lazy__remember")) return callRemember(arguments, userId, ok);
  if (tool == QLatin1String("lazy__sandbox_run")) return callSandboxRun(arguments, userId, ok);
  return fail(QStringLiteral("unknown built-in tool: %1").arg(tool));
}

QString BuiltinTools::callWebSearch(const QJsonObject &args, bool *ok)
{
  const QString query = args.value(QStringLiteral("query")).toString().trimmed();
  int count = args.value(QStringLiteral("count")).toInt(8);
  count = qBound(1, count, 20);
  if (query.isEmpty()) { if (ok) *ok = false; return QStringLiteral("query is required"); }
  const QUrl url(QStringLiteral("https://lite.duckduckgo.com/lite/?q=")
                 + QString::fromUtf8(QUrl::toPercentEncoding(query)));
  int status = 0;
  const QByteArray data = httpGet(url, 15000, &status, nullptr);
  if (status < 200 || status >= 300 || data.isEmpty()) {
    if (ok) *ok = false;
    return QStringLiteral("web search failed (HTTP %1)").arg(status);
  }
  const QString html = QString::fromUtf8(data);
  static const QRegularExpression resultRe(
      QStringLiteral("<a[^>]*class='result-link'[^>]*href=\"([^\"]+)\"[^>]*>(.*?)</a>.*?"
                     "class='result-snippet'[^>]*>(.*?)</td>"),
      QRegularExpression::DotMatchesEverythingOption);
  static const QRegularExpression resultRe2(
      QStringLiteral("<a[^>]*href=\"([^\"]+)\"[^>]*class='result-link'[^>]*>(.*?)</a>.*?"
                     "class='result-snippet'[^>]*>(.*?)</td>"),
      QRegularExpression::DotMatchesEverythingOption);
  QStringList lines;
  const auto collect = [&](const QRegularExpression &re) {
    QRegularExpressionMatchIterator it = re.globalMatch(html);
    while (it.hasNext() && lines.size() < count) {
      const QRegularExpressionMatch match = it.next();
      QString href = match.captured(1);
      const int uddg = href.indexOf(QStringLiteral("uddg="));
      if (uddg >= 0) {
        const int amp = href.indexOf(QLatin1Char('&'), uddg);
        href = QString::fromUtf8(QByteArray::fromPercentEncoding(
            href.mid(uddg + 5, (amp >= 0 ? amp : href.size()) - uddg - 5).toUtf8()));
      }
      const QString title = stripTags(match.captured(2));
      const QString snippet = stripTags(match.captured(3));
      lines << QStringLiteral("%1. %2\n   %3\n   %4")
                 .arg(QString::number(lines.size() + 1)).arg(title).arg(href).arg(snippet);
    }
  };
  collect(resultRe);
  if (lines.isEmpty()) collect(resultRe2);
  if (lines.isEmpty()) { if (ok) *ok = false; return QStringLiteral("no search results parsed"); }
  return lines.join(QLatin1Char('\n'));
}

QString BuiltinTools::callWebFetch(const QJsonObject &args, bool *ok)
{
  const QString urlText = args.value(QStringLiteral("url")).toString().trimmed();
  int maxChars = args.value(QStringLiteral("max_chars")).toInt(12000);
  maxChars = qBound(500, maxChars, 60000);
  const QUrl url(urlText);
  if (!url.isValid() || (url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("https"))) {
    if (ok) *ok = false;
    return QStringLiteral("a valid http(s) url is required");
  }
  int status = 0;
  QString finalUrl;
  const QByteArray data = httpGet(url, 20000, &status, &finalUrl);
  if (status < 200 || status >= 300) {
    if (ok) *ok = false;
    return QStringLiteral("fetch failed (HTTP %1) for %2").arg(status).arg(urlText);
  }
  QString text = stripTags(QString::fromUtf8(data));
  if (text.size() > maxChars) text = text.left(maxChars) + QStringLiteral("\n… (truncated)");
  return QStringLiteral("URL: %1\n\n%2").arg(finalUrl.isEmpty() ? urlText : finalUrl, text);
}

QString BuiltinTools::callDatetime(const QJsonObject &, bool *ok)
{
  Q_UNUSED(ok);
  const QDateTime now = QDateTime::currentDateTimeUtc();
  const QDateTime local = QDateTime::currentDateTime();
  return QStringLiteral("UTC: %1\nLocal: %2\nISO 8601 (UTC): %3\nUnix: %4")
      .arg(now.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss 'UTC'")),
           local.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
           now.toString(Qt::ISODateWithMs),
           QString::number(now.toSecsSinceEpoch()));
}

QString BuiltinTools::callCalculator(const QJsonObject &args, bool *ok)
{
  const QString expression = args.value(QStringLiteral("expression")).toString().trimmed();
  if (expression.isEmpty()) { if (ok) *ok = false; return QStringLiteral("expression is required"); }
  Calculator calc;
  calc.text = expression;
  const double value = calc.parseExpr();
  calc.skipWs();
  if (calc.failed || calc.pos != calc.text.size() || !std::isfinite(value)) {
    if (ok) *ok = false;
    return QStringLiteral("could not evaluate '%1'").arg(expression);
  }
  QString formatted = QString::number(value, 'g', 15);
  return QStringLiteral("%1 = %2").arg(expression, formatted);
}

QString BuiltinTools::callListFiles(const QJsonObject &args, bool *ok)
{
  QString absolute;
  if (!resolveInWorkspace(args.value(QStringLiteral("path")).toString(), &absolute)) {
    if (ok) *ok = false;
    return QStringLiteral("path escapes the workspace");
  }
  QDir dir(absolute);
  if (!dir.exists()) { if (ok) *ok = false; return QStringLiteral("directory does not exist: %1").arg(absolute); }
  QStringList lines;
  for (const QFileInfo &info : dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name)) {
    lines << QStringLiteral("%1 %2%3")
                 .arg(info.isDir() ? QStringLiteral("dir ") : QStringLiteral("file"),
                      info.fileName(),
                      info.isDir() ? QString() : QStringLiteral(" (%1 bytes)").arg(info.size()));
  }
  if (lines.isEmpty()) lines << QStringLiteral("(empty directory)");
  return lines.join(QLatin1Char('\n'));
}

QString BuiltinTools::callReadFile(const QJsonObject &args, bool *ok)
{
  QString absolute;
  if (!resolveInWorkspace(args.value(QStringLiteral("path")).toString(), &absolute)) {
    if (ok) *ok = false;
    return QStringLiteral("path escapes the workspace");
  }
  QFile file(absolute);
  if (!file.open(QIODevice::ReadOnly)) {
    if (ok) *ok = false;
    return QStringLiteral("cannot read file");
  }
  const QByteArray data = file.read(30000);
  return QString::fromUtf8(data) + (file.atEnd() ? QString() : QStringLiteral("\n… (truncated)"));
}

QString BuiltinTools::callWriteFile(const QJsonObject &args, bool *ok)
{
  QString absolute;
  if (!resolveInWorkspace(args.value(QStringLiteral("path")).toString(), &absolute)) {
    if (ok) *ok = false;
    return QStringLiteral("path escapes the workspace");
  }
  const QString content = args.value(QStringLiteral("content")).toString();
  if (content.size() > 200000) { if (ok) *ok = false; return QStringLiteral("content too large"); }
  QDir().mkpath(QFileInfo(absolute).absolutePath());
  QFile file(absolute);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (ok) *ok = false;
    return QStringLiteral("cannot write file");
  }
  file.write(content.toUtf8());
  file.close();
  return QStringLiteral("wrote %1 bytes to %2").arg(content.toUtf8().size()).arg(args.value(QStringLiteral("path")).toString());
}

QString BuiltinTools::callGit(const QString &tool, const QJsonObject &args, bool *ok)
{
  const QString root = workspaceRoot();
  QStringList gitArgs;
  if (tool == QLatin1String("lazy__git_status")) gitArgs << QStringLiteral("status") << QStringLiteral("--short") << QStringLiteral("--branch");
  else if (tool == QLatin1String("lazy__git_log")) {
    const int count = qBound(1, args.value(QStringLiteral("count")).toInt(10), 100);
    gitArgs << QStringLiteral("log") << QStringLiteral("--oneline") << QStringLiteral("-") + QString::number(count);
  } else {
    gitArgs << QStringLiteral("diff");
    const QString path = args.value(QStringLiteral("path")).toString().trimmed();
    if (!path.isEmpty()) gitArgs << QStringLiteral("--") << path;
  }
  QProcess process;
  process.setWorkingDirectory(root);
  process.start(QStringLiteral("git"), gitArgs);
  if (!process.waitForFinished(10000)) {
    if (ok) *ok = false;
    return QStringLiteral("git timed out or is not available");
  }
  QString out = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
  const QString err = QString::fromUtf8(process.readAllStandardError()).trimmed();
  if (out.isEmpty()) out = err.isEmpty() ? QStringLiteral("(no output — is %1 a git repository?)").arg(root) : err;
  return out.left(12000);
}

QString BuiltinTools::callPostgresQuery(const QJsonObject &args, bool *ok)
{
  const QString pg = qEnvironmentVariable("LAZYCODER_WEB_PG").trimmed();
  QString sql;
  if (!isReadOnlySql(args.value(QStringLiteral("sql")).toString(), &sql)) {
    if (ok) *ok = false;
    return QStringLiteral("only a single read-only SELECT/WITH query is allowed");
  }
  if (pg.isEmpty() || !QSqlDatabase::drivers().contains(QStringLiteral("QPSQL"))) {
    if (ok) *ok = false;
    return QStringLiteral("PostgreSQL is not configured on this server (LAZYCODER_WEB_PG / QPSQL driver)");
  }
  if (pgConnectionName_.isEmpty()) {
    pgConnectionName_ = QStringLiteral("builtin-pg-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QPSQL"), pgConnectionName_);
    if (pg.startsWith(QStringLiteral("postgres://")) || pg.startsWith(QStringLiteral("postgresql://"))) {
      const QUrl url(pg);
      db.setHostName(url.host());
      db.setPort(url.port() > 0 ? url.port() : 5432);
      db.setDatabaseName(url.path().mid(1).isEmpty() ? QStringLiteral("lazycoderweb") : url.path().mid(1));
      db.setUserName(url.userName());
      db.setPassword(url.password());
    } else {
      QHash<QString, QString> fields;
      for (const QString &part : pg.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        const int eq = part.indexOf(QLatin1Char('='));
        if (eq > 0) fields[part.left(eq)] = part.mid(eq + 1);
      }
      db.setHostName(fields.value(QStringLiteral("host"), QStringLiteral("localhost")));
      db.setPort(fields.value(QStringLiteral("port"), QStringLiteral("5432")).toInt());
      db.setDatabaseName(fields.value(QStringLiteral("dbname"), QStringLiteral("lazycoderweb")));
      db.setUserName(fields.value(QStringLiteral("user")));
      db.setPassword(fields.value(QStringLiteral("password")));
    }
    if (!db.open()) {
      if (ok) *ok = false;
      return QStringLiteral("Postgres connection failed: %1").arg(db.lastError().text());
    }
  }
  QSqlQuery query(QSqlDatabase::database(pgConnectionName_));
  if (!query.exec(sql)) {
    if (ok) *ok = false;
    return QStringLiteral("query failed: %1").arg(query.lastError().text());
  }
  return queryToText(query);
}

QString BuiltinTools::callSqliteQuery(const QJsonObject &args, bool *ok)
{
  QString sql;
  if (!isReadOnlySql(args.value(QStringLiteral("sql")).toString(), &sql)) {
    if (ok) *ok = false;
    return QStringLiteral("only a single read-only SELECT/WITH query is allowed");
  }
  QString absolute;
  if (!resolveInWorkspace(args.value(QStringLiteral("file")).toString(), &absolute)
      || !QFileInfo::exists(absolute)) {
    if (ok) *ok = false;
    return QStringLiteral("sqlite file not found inside the workspace");
  }
  const QString conn = QStringLiteral("builtin-sqlite-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
  {
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
    db.setDatabaseName(absolute);
    if (!db.open()) {
      if (ok) *ok = false;
      return QStringLiteral("could not open sqlite file");
    }
    QString result;
    QString error;
    {
      QSqlQuery query(db);
      if (!query.exec(sql)) error = query.lastError().text();
      else result = queryToText(query);
    }
    db.close();
    QSqlDatabase::removeDatabase(conn);
    if (!error.isEmpty()) {
      if (ok) *ok = false;
      return QStringLiteral("query failed: %1").arg(error);
    }
    return result;
  }
}

QString BuiltinTools::callMemorySearch(const QJsonObject &args, const QString &userId, bool *ok)
{
  if (!storage_) { if (ok) *ok = false; return QStringLiteral("memory storage unavailable"); }
  const QString needle = args.value(QStringLiteral("query")).toString().trimmed().toLower();
  QStringList facts;
  for (const QJsonValue &value : storage_->memoryFacts(userId)) {
    const QString fact = value.toString();
    if (needle.isEmpty() || fact.toLower().contains(needle)) facts << fact;
  }
  if (facts.isEmpty()) return QStringLiteral("no memories found");
  return facts.join(QLatin1Char('\n'));
}

QString BuiltinTools::callRemember(const QJsonObject &args, const QString &userId, bool *ok)
{
  if (!storage_) { if (ok) *ok = false; return QStringLiteral("memory storage unavailable"); }
  const QString fact = args.value(QStringLiteral("fact")).toString().trimmed();
  if (fact.isEmpty()) { if (ok) *ok = false; return QStringLiteral("fact is required"); }
  storage_->rememberFact(userId, fact);
  return QStringLiteral("remembered: %1").arg(fact.left(500));
}

QString BuiltinTools::callSandboxRun(const QJsonObject &args, const QString &userId, bool *ok)
{
  const QString code = args.value(QStringLiteral("code")).toString();
  if (code.trimmed().isEmpty()) {
    if (ok) *ok = false;
    return QStringLiteral("code is required");
  }
  if (code.size() > 200000) {
    if (ok) *ok = false;
    return QStringLiteral("code is too large");
  }
  const int timeout = qBound(1, args.value(QStringLiteral("timeout")).toInt(30), 120);
  const SandboxResult result = DockerSandbox::runPython(userId, code, timeout);
  QStringList lines;
  lines << QStringLiteral("Exit code: %1").arg(result.exitCode);
  if (!result.error.isEmpty()) lines << QStringLiteral("Sandbox error: ") + result.error;
  if (!result.output.isEmpty()) lines << result.output;
  else if (result.error.isEmpty()) lines << QStringLiteral("(no output)");
  if (!result.files.isEmpty()) {
    lines << QStringLiteral("Workspace files:") << result.files.join(QStringLiteral("\n"));
  }
  if (ok) *ok = result.ok;
  return lines.join(QLatin1Char('\n'));
}

} // namespace lcweb
