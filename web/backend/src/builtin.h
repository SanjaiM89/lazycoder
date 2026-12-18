// Built-in connector tools: capabilities implemented directly in the C++
// backend (no external MCP server to install), presented to models exactly
// like MCP tools with qualified names `lazy__<tool>`. Groups can be toggled
// per user from Settings -> Connectors (chat body field `builtins`).
//
//   web        web_search (DuckDuckGo, no key), web_fetch (URL -> text)
//   files      list_files / read_file / write_file inside a confined
//              workspace directory (LAZYCODER_WEB_WORKSPACE)
//   git        git_status / git_log / git_diff (read-only, workspace repo)
//   data       postgres_query (read-only SELECT on LAZYCODER_WEB_PG),
//              sqlite_query (read-only SELECT on a workspace .sqlite file)
//   memory     memory_search / remember (Neo4j facts via Storage)
//   utilities  datetime, calculator (safe expression parser)
//   sandbox    sandbox_run (Python inside a temporary Docker container,
//              one per user, removed after the run)
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace lcweb {

class Storage;

class BuiltinTools {
public:
  explicit BuiltinTools(Storage *storage = nullptr) { storage_ = storage; }
  void setStorage(Storage *storage) { storage_ = storage; }

  static QStringList groupNames();
  static QString groupOf(const QString &qualifiedName);
  // OpenAI-style function definitions for the enabled groups.
  QJsonArray toolDefinitions(const QStringList &enabledGroups) const;
  QJsonArray toolsJson(const QStringList &enabledGroups) const;

  bool handles(const QString &qualifiedName) const
  {
    return qualifiedName.startsWith(QStringLiteral("lazy__"));
  }
  // Executes one tool; returns model-visible text. Sets *ok when non-null.
  QString call(const QString &qualifiedName, const QJsonObject &arguments,
               const QString &userId, bool *ok = nullptr);

private:
  QString callWebSearch(const QJsonObject &args, bool *ok);
  QString callWebFetch(const QJsonObject &args, bool *ok);
  QString callDatetime(const QJsonObject &args, bool *ok);
  QString callCalculator(const QJsonObject &args, bool *ok);
  QString callListFiles(const QJsonObject &args, bool *ok);
  QString callReadFile(const QJsonObject &args, bool *ok);
  QString callWriteFile(const QJsonObject &args, bool *ok);
  QString callGit(const QString &tool, const QJsonObject &args, bool *ok);
  QString callPostgresQuery(const QJsonObject &args, bool *ok);
  QString callSqliteQuery(const QJsonObject &args, bool *ok);
  QString callMemorySearch(const QJsonObject &args, const QString &userId, bool *ok);
  QString callRemember(const QJsonObject &args, const QString &userId, bool *ok);
  QString callSandboxRun(const QJsonObject &args, const QString &userId, bool *ok);

  QString workspaceRoot() const;
  bool resolveInWorkspace(const QString &relative, QString *absolute) const;

  Storage *storage_ = nullptr;
  QString pgConnectionName_;
};

} // namespace lcweb
