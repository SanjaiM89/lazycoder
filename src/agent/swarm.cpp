#include "agent/swarm.h"

#include "core/conversationstore.h"
#include "core/paths.h"
#include "core/settings.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QSet>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <cmath>

namespace lazycoder {

namespace {

qint64 nowMs()
{
  return QDateTime::currentMSecsSinceEpoch();
}

QString newId(const QString &prefix)
{
  return prefix + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
}

qint64 jsonInt(const QJsonObject &object, const QStringList &keys)
{
  for (const QString &key : keys) {
    const QJsonValue value = object.value(key);
    if (value.isDouble()) return qint64(value.toDouble());
    if (value.isString()) {
      bool ok = false;
      const qint64 parsed = value.toString().toLongLong(&ok);
      if (ok) return parsed;
    }
  }
  return 0;
}

bool jsonBool(const QString &value, bool fallback = false)
{
  const QString normalized = value.trimmed().toLower();
  if (normalized == QStringLiteral("true") || normalized == QStringLiteral("yes")
      || normalized == QStringLiteral("on") || normalized == QStringLiteral("1")) {
    return true;
  }
  if (normalized == QStringLiteral("false") || normalized == QStringLiteral("no")
      || normalized == QStringLiteral("off") || normalized == QStringLiteral("0")) {
    return false;
  }
  return fallback;
}

QString unquote(QString value)
{
  value = value.trimmed();
  if (value.size() >= 2
      && ((value.startsWith(QLatin1Char('"')) && value.endsWith(QLatin1Char('"')))
          || (value.startsWith(QLatin1Char('\'')) && value.endsWith(QLatin1Char('\''))))) {
    return value.mid(1, value.size() - 2);
  }
  return value;
}

QStringList parseList(QString value)
{
  value = value.trimmed();
  if (value.startsWith(QLatin1Char('[')) && value.endsWith(QLatin1Char(']'))) {
    value = value.mid(1, value.size() - 2);
  }
  QStringList out;
  for (const QString &part : value.split(QLatin1Char(','))) {
    const QString item = unquote(part);
    if (!item.isEmpty()) out.append(item);
  }
  return out;
}

QString truncateResult(QString text, int cap)
{
  if (cap <= 0 || text.size() <= cap) return text;
  const QString marker = QStringLiteral("\n\n[truncated; full transcript on disk]");
  if (marker.size() >= cap) return text.left(cap);
  return text.left(cap - marker.size()) + marker;
}

struct ProcessOutcome {
  int exitCode = -1;
  QString stdoutText;
  QString stderrText;
  bool started = false;
};

ProcessOutcome runProcess(const QString &program, const QStringList &arguments,
                          const QString &workingDirectory = QString(), int timeoutMs = 120000)
{
  QProcess process;
  if (!workingDirectory.isEmpty()) process.setWorkingDirectory(workingDirectory);
  QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
  environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
  process.setProcessEnvironment(environment);
  process.start(program, arguments);
  if (!process.waitForStarted(5000)) {
    return {-1, {}, process.errorString(), false};
  }
  if (!process.waitForFinished(timeoutMs)) {
    process.kill();
    process.waitForFinished(2000);
    return {-2, QString::fromUtf8(process.readAllStandardOutput()),
            QString::fromUtf8(process.readAllStandardError()) + QStringLiteral("\n(timed out)"), true};
  }
  return {process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -3,
          QString::fromUtf8(process.readAllStandardOutput()),
          QString::fromUtf8(process.readAllStandardError()), true};
}

ProcessOutcome runGit(const QStringList &arguments, const QString &workingDirectory)
{
  return runProcess(QStringLiteral("git"), arguments, workingDirectory);
}

QString fileDigest(const QString &path)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return QString();
  QCryptographicHash hash(QCryptographicHash::Sha1);
  if (!hash.addData(&file)) return QString();
  return QString::fromLatin1(hash.result().toHex());
}

void collectChangedFiles(const QString &base, const QString &copy, const QString &relative,
                         QStringList *changed)
{
  const QString baseDirPath = QDir(base).filePath(relative);
  const QString copyDirPath = QDir(copy).filePath(relative);
  const QFileInfoList entries =
      QDir(copyDirPath).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden,
                                     QDir::Name);
  for (const QFileInfo &entry : entries) {
    if (entry.fileName() == QStringLiteral(".git")
        || entry.fileName() == QStringLiteral(".lazycoder")) {
      continue;
    }
    const QString child = relative.isEmpty() ? entry.fileName()
                                             : relative + QLatin1Char('/') + entry.fileName();
    if (entry.isDir()) {
      collectChangedFiles(base, copy, child, changed);
    } else {
      const QString baseFile = QDir(base).filePath(child);
      if (!QFile::exists(baseFile) || fileDigest(baseFile) != fileDigest(entry.absoluteFilePath())) {
        changed->append(child);
      }
    }
  }
  const QFileInfoList baseEntries =
      QDir(baseDirPath).entryInfoList(QDir::Files | QDir::NoDotAndDotDot | QDir::Hidden, QDir::Name);
  for (const QFileInfo &entry : baseEntries) {
    const QString child = relative.isEmpty() ? entry.fileName()
                                             : relative + QLatin1Char('/') + entry.fileName();
    if (!QFile::exists(QDir(copy).filePath(child))) changed->append(child);
  }
}

bool copyWorkspace(const QString &source, const QString &target)
{
  if (!QDir().mkpath(target)) return false;
  const QFileInfoList entries =
      QDir(source).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden,
                                QDir::Name);
  for (const QFileInfo &entry : entries) {
    if (entry.fileName() == QStringLiteral(".git")
        || entry.fileName() == QStringLiteral(".lazycoder")) {
      continue;
    }
    const QString destination = QDir(target).filePath(entry.fileName());
    // Check isSymLink() BEFORE isDir(): symlink-to-directory reports both,
    // so recursing first caused infinite loops on cyclic symlinks.
    if (entry.isSymLink()) {
      const QString linkTarget = entry.symLinkTarget();
      if (QFile::exists(destination)) QFile::remove(destination);
      if (!QFile::link(linkTarget, destination)) return false;
    } else if (entry.isDir()) {
      if (!copyWorkspace(entry.absoluteFilePath(), destination)) return false;
    } else if (!QFile::copy(entry.absoluteFilePath(), destination)) {
      return false;
    }
  }
  return true;
}

QString canonicalWriteTarget(const QString &workspaceRoot, const QString &path)
{
  const QString root = QFileInfo(workspaceRoot).canonicalFilePath();
  if (root.isEmpty()) return QString();
  const QString absolute = QDir(workspaceRoot).absoluteFilePath(path);
  QString canonical = QFileInfo(absolute).canonicalFilePath();
  if (canonical.isEmpty()) {
    const QString parent = QFileInfo(QFileInfo(absolute).absolutePath()).canonicalFilePath();
    if (parent.isEmpty()) return QString();
    canonical = QDir(parent).filePath(QFileInfo(absolute).fileName());
  }
  if (canonical != root && !canonical.startsWith(root + QLatin1Char('/'))) return QString();
  return canonical;
}

void ensureGitExclude(const QString &workspaceRoot)
{
  const ProcessOutcome gitDir = runGit({QStringLiteral("rev-parse"), QStringLiteral("--git-dir")},
                                       workspaceRoot);
  if (gitDir.exitCode != 0) return;
  QString directory = gitDir.stdoutText.trimmed();
  if (QDir::isRelativePath(directory)) directory = QDir(workspaceRoot).filePath(directory);
  const QString excludePath = QDir(directory).filePath(QStringLiteral("info/exclude"));
  QFile exclude(excludePath);
  if (!exclude.open(QIODevice::ReadOnly | QIODevice::Text)) return;
  const QString existing = QString::fromUtf8(exclude.readAll());
  exclude.close();
  if (existing.split(QLatin1Char('\n')).contains(QStringLiteral(".lazycoder/"))) return;
  if (exclude.open(QIODevice::Append | QIODevice::Text)) {
    if (!existing.isEmpty() && !existing.endsWith(QLatin1Char('\n'))) exclude.write("\n");
    exclude.write(".lazycoder/\n");
  }
}

QStringList gitIdentityConfig(const QString &workspaceRoot)
{
  const ProcessOutcome name = runGit({QStringLiteral("config"), QStringLiteral("user.name")},
                                     workspaceRoot);
  const ProcessOutcome email = runGit({QStringLiteral("config"), QStringLiteral("user.email")},
                                      workspaceRoot);
  QStringList config;
  if (name.exitCode != 0 || name.stdoutText.trimmed().isEmpty()) {
    config << QStringLiteral("-c") << QStringLiteral("user.name=LazyCode Swarm");
  }
  if (email.exitCode != 0 || email.stdoutText.trimmed().isEmpty()) {
    config << QStringLiteral("-c") << QStringLiteral("user.email=swarm@localhost");
  }
  return config;
}

QString resultDetailsText(const AgentResult &result)
{
  QStringList lines;
  if (!result.workspace.isEmpty()) {
    lines.append(QStringLiteral("workspace: %1").arg(result.workspace));
  }
  if (!result.diffStat.isEmpty()) {
    lines.append(QStringLiteral("diff:\n%1").arg(result.diffStat.left(1200)));
  }
  if (!result.artifacts.isEmpty()) {
    lines.append(QStringLiteral("files: %1").arg(result.artifacts.join(QStringLiteral(", ")).left(800)));
  }
  return lines.isEmpty() ? QString()
                         : QStringLiteral("\n\n[%1]").arg(lines.join(QLatin1Char('\n')));
}

QString currentActionFor(ConversationStore *store, const QString &sessionId)
{
  if (!store) return QString();
  const Session *session = store->find(sessionId);
  if (!session) return QString();
  for (int i = session->messages.size() - 1; i >= 0; --i) {
    const Message &message = session->messages.at(i);
    for (int j = message.toolCalls.size() - 1; j >= 0; --j) {
      const ToolCall &call = message.toolCalls.at(j);
      if (call.status != QStringLiteral("running")) continue;
      QString detail = call.input.value(QStringLiteral("command")).toString();
      if (detail.isEmpty()) detail = call.input.value(QStringLiteral("path")).toString();
      if (detail.isEmpty()) detail = call.input.value(QStringLiteral("query")).toString();
      if (detail.isEmpty()) return call.name;
      return call.name + QStringLiteral(": ") + detail.left(80);
    }
  }
  return QString();
}

bool schemaTypeMatches(const QJsonValue &value, const QString &type)
{
  if (type.isEmpty()) return true;
  switch (value.type()) {
  case QJsonValue::Null: return type == QStringLiteral("null");
  case QJsonValue::Bool: return type == QStringLiteral("boolean");
  case QJsonValue::Double:
    return type == QStringLiteral("number")
        || (type == QStringLiteral("integer") && std::floor(value.toDouble()) == value.toDouble());
  case QJsonValue::String: return type == QStringLiteral("string");
  case QJsonValue::Array: return type == QStringLiteral("array");
  case QJsonValue::Object: return type == QStringLiteral("object");
  default: return false;
  }
}

bool validateSchemaValue(const QJsonValue &value, const QJsonObject &schema,
                         const QString &path, QStringList *errors)
{
  const QString type = schema.value(QStringLiteral("type")).toString();
  if (!schemaTypeMatches(value, type)) {
    errors->append(QStringLiteral("%1: expected %2").arg(path, type));
    return false;
  }
  const QJsonArray allowed = schema.value(QStringLiteral("enum")).toArray();
  if (!allowed.isEmpty()) {
    bool found = false;
    for (const QJsonValue &option : allowed) {
      if (option == value) {
        found = true;
        break;
      }
    }
    if (!found) {
      errors->append(QStringLiteral("%1: value is not in the allowed enum").arg(path));
      return false;
    }
  }
  bool ok = true;
  if (value.isObject()) {
    const QJsonObject object = value.toObject();
    for (const QJsonValue &required : schema.value(QStringLiteral("required")).toArray()) {
      if (!object.contains(required.toString())) {
        errors->append(QStringLiteral("%1.%2: required field is missing").arg(path, required.toString()));
        ok = false;
      }
    }
    const QJsonObject properties = schema.value(QStringLiteral("properties")).toObject();
    for (auto it = properties.constBegin(); it != properties.constEnd(); ++it) {
      if (!object.contains(it.key())) continue;
      ok = validateSchemaValue(object.value(it.key()), it.value().toObject(),
                               path + QLatin1Char('.') + it.key(), errors)
          && ok;
    }
  } else if (value.isArray()) {
    const QJsonObject items = schema.value(QStringLiteral("items")).toObject();
    if (!items.isEmpty()) {
      const QJsonArray array = value.toArray();
      for (int i = 0; i < array.size(); ++i) {
        ok = validateSchemaValue(array.at(i), items, QStringLiteral("%1[%2]").arg(path).arg(i),
                                 errors)
            && ok;
      }
    }
  } else if (value.isString()) {
    const int minLength = schema.value(QStringLiteral("minLength")).toInt();
    if (minLength > 0 && value.toString().size() < minLength) {
      errors->append(QStringLiteral("%1: shorter than minLength %2").arg(path).arg(minLength));
      ok = false;
    }
  }
  return ok;
}

bool validateWorkerResult(const QString &summary, const QJsonObject &schema, QString *error)
{
  if (schema.isEmpty()) return true;
  QString text = summary.trimmed();
  if (text.startsWith(QStringLiteral("```"))) {
    const int firstLine = text.indexOf(QLatin1Char('\n'));
    if (firstLine >= 0) text = text.mid(firstLine + 1);
    if (text.endsWith(QStringLiteral("```"))) text.chop(3);
  }
  const QChar open = schema.value(QStringLiteral("type")).toString() == QStringLiteral("array")
      ? QLatin1Char('[')
      : QLatin1Char('{');
  const QChar close = open == QLatin1Char('[') ? QLatin1Char(']') : QLatin1Char('}');
  const int start = text.indexOf(open);
  const int end = text.lastIndexOf(close);
  if (start < 0 || end < start) {
    if (error) *error = QStringLiteral("the answer contains no JSON %1%2 document")
                            .arg(QString(open), QString(close));
    return false;
  }
  QJsonParseError parseError;
  const QJsonDocument document =
      QJsonDocument::fromJson(text.mid(start, end - start + 1).toUtf8(), &parseError);
  if (parseError.error != QJsonParseError::NoError) {
    if (error) *error = QStringLiteral("invalid JSON at %1: %2")
                            .arg(parseError.offset)
                            .arg(parseError.errorString());
    return false;
  }
  QStringList errors;
  const QJsonValue value = document.isArray() ? QJsonValue(document.array())
                                               : QJsonValue(document.object());
  if (!validateSchemaValue(value, schema, QStringLiteral("$"), &errors)) {
    if (error) *error = errors.join(QStringLiteral("; "));
    return false;
  }
  return true;
}

AgentState agentStateFromName(const QString &name)
{
  const QString normalized = name.trimmed().toLower();
  if (normalized == QStringLiteral("running")) return AgentState::Running;
  if (normalized == QStringLiteral("waiting-permission")) return AgentState::WaitingPermission;
  if (normalized == QStringLiteral("completed")) return AgentState::Completed;
  if (normalized == QStringLiteral("failed")) return AgentState::Failed;
  if (normalized == QStringLiteral("cancelled")) return AgentState::Cancelled;
  if (normalized == QStringLiteral("timed-out")) return AgentState::TimedOut;
  return AgentState::Queued;
}

QString canonicalTaskHash(const QString &text)
{
  return QString::fromLatin1(
      QCryptographicHash::hash(text.trimmed().toUtf8(), QCryptographicHash::Sha1).toHex().left(16));
}

} // namespace

QString formatAgentResultDetails(const AgentResult &result)
{
  return resultDetailsText(result);
}

QString agentStateName(AgentState state)
{
  switch (state) {
  case AgentState::Queued: return QStringLiteral("queued");
  case AgentState::Running: return QStringLiteral("running");
  case AgentState::WaitingPermission: return QStringLiteral("waiting-permission");
  case AgentState::Completed: return QStringLiteral("completed");
  case AgentState::Failed: return QStringLiteral("failed");
  case AgentState::Cancelled: return QStringLiteral("cancelled");
  case AgentState::TimedOut: return QStringLiteral("timed-out");
  }
  return QStringLiteral("unknown");
}

bool agentStateIsTerminal(AgentState state)
{
  return state == AgentState::Completed || state == AgentState::Failed
      || state == AgentState::Cancelled || state == AgentState::TimedOut;
}

QString workspaceModeName(WorkspaceMode mode)
{
  switch (mode) {
  case WorkspaceMode::Shared: return QStringLiteral("shared");
  case WorkspaceMode::GitWorktree: return QStringLiteral("git_worktree");
  case WorkspaceMode::TempCopy: return QStringLiteral("temp_copy");
  }
  return QStringLiteral("shared");
}

WorkspaceMode workspaceModeFromString(const QString &value, bool *ok)
{
  const QString normalized = value.trimmed().toLower();
  if (normalized.isEmpty() || normalized == QStringLiteral("shared")) {
    if (ok) *ok = true;
    return WorkspaceMode::Shared;
  }
  if (normalized == QStringLiteral("git_worktree") || normalized == QStringLiteral("worktree")) {
    if (ok) *ok = true;
    return WorkspaceMode::GitWorktree;
  }
  if (normalized == QStringLiteral("temp_copy") || normalized == QStringLiteral("copy")) {
    if (ok) *ok = true;
    return WorkspaceMode::TempCopy;
  }
  if (ok) *ok = false;
  return WorkspaceMode::Shared;
}

TokenUsage tokenUsageFromJson(const QJsonObject &usage)
{
  TokenUsage out;
  out.input = jsonInt(usage, {QStringLiteral("inputTokens"), QStringLiteral("input_tokens"),
                              QStringLiteral("prompt_tokens"), QStringLiteral("input")});
  out.output = jsonInt(usage, {QStringLiteral("outputTokens"), QStringLiteral("output_tokens"),
                               QStringLiteral("completion_tokens"), QStringLiteral("output")});
  if (out.input == 0 && out.output == 0) {
    const QJsonObject tokens = usage.value(QStringLiteral("tokens")).toObject();
    if (!tokens.isEmpty()) {
      out = tokenUsageFromJson(tokens);
      out.costUsd = usage.value(QStringLiteral("costUsd")).toDouble(
          usage.value(QStringLiteral("cost_usd")).toDouble());
      return out;
    }
    out.output = jsonInt(usage, {QStringLiteral("totalTokens"), QStringLiteral("total_tokens"),
                                 QStringLiteral("total")});
  }
  out.costUsd = usage.value(QStringLiteral("costUsd")).toDouble(
      usage.value(QStringLiteral("cost_usd")).toDouble(usage.value(QStringLiteral("cost")).toDouble()));
  return out;
}

RoleRegistry::RoleRegistry()
{
  AgentRole explorer;
  explorer.name = QStringLiteral("explorer");
  explorer.description =
      QStringLiteral("Read-only codebase search and summarization. Use to locate code, trace flows, "
                     "or answer where/how questions without flooding the parent context.");
  explorer.systemPrompt =
      QStringLiteral("You are a code exploration specialist. You cannot modify anything. Return "
                     "(1) the direct answer, (2) file paths with line numbers as evidence, and "
                     "(3) open questions. Keep the final message under 400 words.");
  explorer.allowedTools = {QStringLiteral("list_files"), QStringLiteral("read_file"),
                           QStringLiteral("search_files"), QStringLiteral("glob_files")};
  explorer.maxTurns = 20;
  add(explorer);

  // Spec built-ins: general-purpose, explore, plan (kept beside the swarm
  // roles above so both the Agent tool and spawn_agent see one registry).
  AgentRole generalPurpose;
  generalPurpose.name = QStringLiteral("general-purpose");
  generalPurpose.description =
      QStringLiteral("General-purpose child with all allowed tools (inherits the parent's set minus "
                     "delegation). Use for multi-step work that needs reads, edits and commands.");
  generalPurpose.systemPrompt =
      QStringLiteral("You are a general-purpose subagent working in your own context. Complete the "
                     "delegated task using the available tools, keep changes scoped, and finish with "
                     "a compact report: results, file paths with line numbers, actions taken, and "
                     "open questions. Do not ask the user questions.");
  generalPurpose.maxTurns = 30;
  generalPurpose.canWrite = true;
  add(generalPurpose);

  AgentRole explore;
  explore.name = QStringLiteral("explore");
  explore.description =
      QStringLiteral("Read-and-search-only agent. Use for broad codebase searches and reading many "
                     "files without putting them in the parent context.");
  explore.systemPrompt =
      QStringLiteral("You are a read-only code exploration agent. Search and read the workspace, "
                     "then return the direct answer, file paths with line numbers as evidence, and "
                     "open questions. Keep the final report under 400 words. You cannot modify files.");
  explore.allowedTools = {QStringLiteral("list_files"), QStringLiteral("read_file"),
                          QStringLiteral("search_files"), QStringLiteral("glob_files")};
  explore.maxTurns = 20;
  add(explore);

  AgentRole plan;
  plan.name = QStringLiteral("plan");
  plan.description =
      QStringLiteral("Read-only planning agent. Use to inspect the code and return an implementation "
                     "plan with concrete steps and file paths.");
  plan.systemPrompt =
      QStringLiteral("You are a planning agent. Inspect the workspace read-only and return a concrete "
                     "implementation plan: ordered steps, exact files and functions to change, risks "
                     "and a validation command. Do not edit files.");
  plan.allowedTools = {QStringLiteral("list_files"), QStringLiteral("read_file"),
                       QStringLiteral("search_files"), QStringLiteral("glob_files")};
  plan.maxTurns = 20;
  plan.permissionMode = QStringLiteral("plan");
  add(plan);

  AgentRole researcher = explorer;
  researcher.name = QStringLiteral("researcher");
  researcher.description =
      QStringLiteral("Read-only research across the workspace and any configured documentation or "
                     "web-capable MCP tools. Returns a sourced summary.");
  researcher.systemPrompt =
      QStringLiteral("You are a research specialist. Gather only the evidence needed to answer the "
                     "question, cite every source as a path or URL, separate facts from inferences, "
                     "and return a compact summary with open questions.");
  researcher.maxTurns = 20;
  add(researcher);

  AgentRole implementer;
  implementer.name = QStringLiteral("implementer");
  implementer.description =
      QStringLiteral("Makes scoped file edits and runs validation commands. Intended for isolated "
                     "workspaces when several implementers work in parallel.");
  implementer.systemPrompt =
      QStringLiteral("You are an implementation specialist. Read before editing, preserve "
                     "unrelated code, keep changes scoped to the task, run the relevant tests or "
                     "build when possible, and finish with a summary of changed files and how the "
                     "work was validated.");
  implementer.allowedTools = {QStringLiteral("list_files"), QStringLiteral("read_file"),
                              QStringLiteral("search_files"), QStringLiteral("glob_files"),
                              QStringLiteral("write_file"), QStringLiteral("edit_file"),
                              QStringLiteral("run_command"), QStringLiteral("todo_write"),
                              QStringLiteral("swarm_board"), QStringLiteral("message_agent")};
  implementer.canWrite = true;
  implementer.maxTurns = 20;
  add(implementer);

  AgentRole reviewer;
  reviewer.name = QStringLiteral("reviewer");
  reviewer.description =
      QStringLiteral("Independent read-only review of a diff or design. Checks correctness, "
                     "edge cases, security and missing tests.");
  reviewer.systemPrompt =
      QStringLiteral("You are an independent reviewer. You did not write this code and cannot "
                     "change it. Inspect the cited files, list concrete defects first (file:line, "
                     "why it is wrong, suggested fix), then risks and missing tests. Do not restate "
                     "the diff; keep the review under 500 words.");
  reviewer.allowedTools = {QStringLiteral("list_files"), QStringLiteral("read_file"),
                           QStringLiteral("search_files"), QStringLiteral("glob_files"),
                           QStringLiteral("swarm_board"), QStringLiteral("message_agent")};
  reviewer.maxTurns = 20;
  add(reviewer);

  AgentRole general;
  general.name = QStringLiteral("general");
  general.description =
      QStringLiteral("General read-only worker that inherits the parent tool set (minus spawn and "
                     "write tools). Use only when no specialized role fits.");
  general.systemPrompt =
      QStringLiteral("You are a general-purpose worker. Complete the delegated task in your own "
                     "context, use the available tools, and return a compact result: findings, "
                     "file paths, actions taken, and open questions. Do not ask the user questions.");
  general.maxTurns = 20;
  add(general);
}

RoleRegistry RoleRegistry::load(const QString &workspaceRoot, const QVector<AgentRole> &sessionDefinitions)
{
  RoleRegistry registry;
  QStringList directories;
  // Lowest priority first; later files override earlier ones.
  // Built-ins < user legacy .harness < user ~/.lazycoder < user data agents
  // < project .harness < project .lazycoder < session-only definitions.
  const QString homeHarness = QDir::homePath() + QStringLiteral("/.harness/agents");
  if (QDir(homeHarness).exists()) directories.append(homeHarness);
  const QString homeLazy = QDir::homePath() + QStringLiteral("/.lazycoder/agents");
  if (QDir(homeLazy).exists()) directories.append(homeLazy);
  const QString userAgents = QDir(paths::userDataDir()).filePath(QStringLiteral("agents"));
  if (QDir(userAgents).exists()) directories.append(userAgents);
  if (!workspaceRoot.isEmpty()) {
    const QString projectHarness = QDir(workspaceRoot).filePath(QStringLiteral(".harness/agents"));
    if (QDir(projectHarness).exists()) directories.append(projectHarness);
    const QString projectLazy = QDir(workspaceRoot).filePath(QStringLiteral(".lazycoder/agents"));
    if (QDir(projectLazy).exists()) directories.append(projectLazy);
  }
  for (const QString &directory : directories) {
    const QFileInfoList files =
        QDir(directory).entryInfoList({QStringLiteral("*.md")}, QDir::Files, QDir::Name);
    for (const QFileInfo &info : files) {
      QFile file(info.absoluteFilePath());
      if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        registry.warnings_.append(QStringLiteral("Skipped agents file %1: cannot open the file")
                                      .arg(info.absoluteFilePath()));
        continue;
      }
      const QString text = QString::fromUtf8(file.readAll());
      AgentRole role;
      QString error;
      if (!parseAgentRoleDefinition(text, info.completeBaseName(), &role, &error)) {
        registry.warnings_.append(QStringLiteral("Skipped agents file %1: %2")
                                      .arg(info.absoluteFilePath(), error));
        continue;
      }
      registry.add(role);
    }
  }
  for (const AgentRole &role : sessionDefinitions) registry.add(role);
  return registry;
}

void RoleRegistry::add(const AgentRole &role)
{
  if (role.name.isEmpty()) return;
  roles_.insert(role.name, role);
}

bool RoleRegistry::contains(const QString &name) const
{
  return roles_.contains(name);
}

AgentRole RoleRegistry::role(const QString &name) const
{
  const auto it = roles_.constFind(name);
  if (it != roles_.constEnd()) return it.value();
  const auto general = roles_.constFind(QStringLiteral("general"));
  if (general != roles_.constEnd()) return general.value();
  AgentRole fallback;
  fallback.name = name.isEmpty() ? QStringLiteral("general") : name;
  fallback.description = QStringLiteral("General-purpose worker.");
  fallback.systemPrompt = QStringLiteral("Complete the delegated task and return a compact result.");
  return fallback;
}

QVector<AgentRole> RoleRegistry::roles() const
{
  QVector<AgentRole> out;
  out.reserve(roles_.size());
  for (const AgentRole &role : roles_) out.append(role);
  return out;
}

QStringList RoleRegistry::names() const
{
  return roles_.keys();
}

AgentRole parseAgentRoleMarkdown(const QString &text, const QString &fallbackName)
{
  AgentRole role;
  role.name = fallbackName; // permissive legacy parser: filename is the fallback name
  QString body = text;
  if (body.startsWith(QChar(0xfeff))) body.remove(0, 1);
  QString frontMatter;
  if (body.startsWith(QStringLiteral("---"))) {
    const int firstLine = body.indexOf(QLatin1Char('\n'));
    const int end = firstLine < 0 ? -1 : body.indexOf(QStringLiteral("\n---"), firstLine);
    if (firstLine >= 0 && end >= 0) {
      frontMatter = body.mid(firstLine + 1, end - firstLine - 1);
      const int bodyStart = body.indexOf(QLatin1Char('\n'), end + 4);
      body = bodyStart < 0 ? QString() : body.mid(bodyStart + 1);
    }
  }

  QStringList pendingListKey;
  QMap<QString, QStringList> lists;
  const QStringList lines = frontMatter.split(QLatin1Char('\n'));
  for (const QString &rawLine : lines) {
    const QString line = rawLine;
    const QString trimmed = line.trimmed();
    if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char('#'))) continue;
    if (trimmed.startsWith(QStringLiteral("- ")) && !pendingListKey.isEmpty()) {
      lists[pendingListKey.last()].append(unquote(trimmed.mid(2)));
      continue;
    }
    const int colon = trimmed.indexOf(QLatin1Char(':'));
    if (colon <= 0) continue;
    const QString key = trimmed.left(colon).trimmed().toLower().replace(QLatin1Char('-'), QLatin1Char('_'));
    const QString value = trimmed.mid(colon + 1).trimmed();
    pendingListKey.clear();
    if (value.isEmpty()) {
      pendingListKey.append(key);
      continue;
    }
    if (key == QStringLiteral("name")) role.name = unquote(value);
    else if (key == QStringLiteral("description")) role.description = unquote(value);
    else if (key == QStringLiteral("model")) role.model = unquote(value);
    else if (key == QStringLiteral("max_turns")) role.maxTurns = value.toInt();
    else if (key == QStringLiteral("max_tokens")) role.maxTokens = value.toInt();
    else if (key == QStringLiteral("can_write")) role.canWrite = jsonBool(value);
    else if (key == QStringLiteral("can_spawn")) role.canSpawn = jsonBool(value);
    else if (key == QStringLiteral("tools")) role.allowedTools = parseList(value);
    else if (key == QStringLiteral("disallowed_tools") || key == QStringLiteral("disallowedtools")) {
      role.disallowedTools = parseList(value);
    } else if (key == QStringLiteral("permission_mode") || key == QStringLiteral("permissionmode")) {
      role.permissionMode = unquote(value).toLower();
    } else if (key == QStringLiteral("background")) {
      role.background = jsonBool(value);
    }
  }
  if (lists.contains(QStringLiteral("tools"))) role.allowedTools = lists.value(QStringLiteral("tools"));
  if (lists.contains(QStringLiteral("disallowed_tools"))) {
    role.disallowedTools = lists.value(QStringLiteral("disallowed_tools"));
  }
  if (lists.contains(QStringLiteral("disallowedtools"))) {
    role.disallowedTools = lists.value(QStringLiteral("disallowedtools"));
  }
  if (role.name.trimmed().isEmpty()) role.name = QStringLiteral("custom");
  if (role.maxTokens <= 0) role.maxTokens = 60000;
  role.systemPrompt = body.trimmed();
  if (role.description.isEmpty()) role.description = role.name;
  if (role.systemPrompt.isEmpty()) {
    role.systemPrompt = QStringLiteral("Complete the delegated task and return a compact result.");
  }
  return role;
}

namespace {
bool hasFrontMatterKey(const QString &text, const QString &key)
{
  QString body = text;
  if (body.startsWith(QChar(0xfeff))) body.remove(0, 1);
  if (!body.startsWith(QStringLiteral("---"))) return false;
  const int firstLine = body.indexOf(QLatin1Char('\n'));
  const int end = firstLine < 0 ? -1 : body.indexOf(QStringLiteral("\n---"), firstLine);
  if (firstLine < 0 || end < 0) return false;
  const QStringList lines = body.mid(firstLine + 1, end - firstLine - 1).split(QLatin1Char('\n'));
  for (const QString &raw : lines) {
    const QString trimmed = raw.trimmed();
    if (trimmed.startsWith(QLatin1Char('#'))) continue;
    const int colon = trimmed.indexOf(QLatin1Char(':'));
    if (colon <= 0) continue;
    const QString found = trimmed.left(colon).trimmed().toLower().replace(QLatin1Char('-'), QLatin1Char('_'));
    if (found == key) return true;
  }
  return false;
}
} // namespace

bool parseAgentRoleDefinition(const QString &text, const QString &fallbackName,
                              AgentRole *out, QString *error)
{
  const QString body = text.startsWith(QChar(0xfeff)) ? text.mid(1) : text;
  if (!hasFrontMatterKey(body, QStringLiteral("name"))) {
    if (error) *error = QStringLiteral("missing required frontmatter field: name");
    return false;
  }
  if (!hasFrontMatterKey(body, QStringLiteral("description"))) {
    if (error) *error = QStringLiteral("missing required frontmatter field: description");
    return false;
  }
  AgentRole role = parseAgentRoleMarkdown(body, fallbackName);
  if (role.name.trimmed().isEmpty()) {
    if (error) *error = QStringLiteral("name is empty");
    return false;
  }
  if (role.description.trimmed().isEmpty()) {
    if (error) *error = QStringLiteral("description is empty");
    return false;
  }
  const QString mode = role.permissionMode.trimmed().toLower();
  if (!mode.isEmpty() && mode != QStringLiteral("default") && mode != QStringLiteral("plan")
      && mode != QStringLiteral("acceptedits") && mode != QStringLiteral("accept_edits")
      && mode != QStringLiteral("bypasspermissions") && mode != QStringLiteral("bypass_permissions")) {
    if (error) {
      *error = QStringLiteral("unknown permissionMode '%1' (use default, plan, acceptEdits or bypassPermissions)")
                   .arg(role.permissionMode);
    }
    return false;
  }
  if (role.permissionMode == QStringLiteral("accept_edits")) role.permissionMode = QStringLiteral("acceptEdits");
  if (role.permissionMode == QStringLiteral("bypass_permissions")) role.permissionMode = QStringLiteral("bypassPermissions");
  if (out) *out = role;
  return true;
}

QStringList parseAgentDefinitionsJson(const QString &text, const QString &source,
                                      QVector<AgentRole> *out)
{
  QStringList warnings;
  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &parseError);
  if (parseError.error != QJsonParseError::NoError) {
    warnings.append(QStringLiteral("Invalid agents file %1: %2").arg(source, parseError.errorString()));
    return warnings;
  }
  QVector<QPair<QString, QJsonObject>> entries;
  if (doc.isArray()) {
    const QJsonArray array = doc.array();
    for (int i = 0; i < array.size(); ++i) {
      entries.append({QString(), array.at(i).toObject()});
    }
  } else if (doc.isObject()) {
    const QJsonObject object = doc.object();
    if (object.contains(QStringLiteral("name")) && object.contains(QStringLiteral("description"))) {
      entries.append({QString(), object});
    } else {
      for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.value().isObject()) entries.append({it.key(), it.value().toObject()});
      }
    }
  } else {
    warnings.append(QStringLiteral("Invalid agents file %1: expected a JSON array or object").arg(source));
    return warnings;
  }
  int index = 0;
  for (const auto &entry : entries) {
    ++index;
    const QJsonObject object = entry.second;
    const QString label = entry.first.isEmpty() ? QStringLiteral("entry %1").arg(index) : entry.first;
    AgentRole role;
    role.name = object.value(QStringLiteral("name")).toString(entry.first).trimmed();
    role.description = object.value(QStringLiteral("description")).toString().trimmed();
    if (role.name.isEmpty() || role.description.isEmpty()) {
      warnings.append(QStringLiteral("Skipped agents file %1 (%2): missing required name or description")
                          .arg(source, label));
      continue;
    }
    for (const char *key : {"prompt", "systemPrompt", "system_prompt", "body"}) {
      const QString prompt = object.value(QLatin1String(key)).toString();
      if (!prompt.trimmed().isEmpty()) {
        role.systemPrompt = prompt.trimmed();
        break;
      }
    }
    const auto readTools = [&object](const char *key, QStringList *target) {
      const QJsonValue value = object.value(QLatin1String(key));
      if (value.isArray()) {
        for (const QJsonValue &tool : value.toArray()) {
          if (tool.isString()) target->append(tool.toString());
        }
      } else if (value.isString()) {
        for (const QString &tool : value.toString().split(QLatin1Char(','))) {
          if (!tool.trimmed().isEmpty()) target->append(tool.trimmed());
        }
      }
    };
    readTools("tools", &role.allowedTools);
    readTools("disallowedTools", &role.disallowedTools);
    readTools("disallowed_tools", &role.disallowedTools);
    role.model = object.value(QStringLiteral("model")).toString().trimmed();
    role.permissionMode = object.value(QStringLiteral("permissionMode")).toString().trimmed();
    if (role.permissionMode.isEmpty()) {
      role.permissionMode = object.value(QStringLiteral("permission_mode")).toString().trimmed();
    }
    role.maxTurns = object.value(QStringLiteral("maxTurns")).toInt(
        object.value(QStringLiteral("max_turns")).toInt(0));
    role.background = object.value(QStringLiteral("background")).toBool(false);
    role.canWrite = object.value(QStringLiteral("canWrite")).toBool(
        object.value(QStringLiteral("can_write")).toBool(role.allowedTools.contains(QStringLiteral("write_file"))
                                                         || role.allowedTools.contains(QStringLiteral("edit_file"))
                                                         || role.allowedTools.contains(QStringLiteral("run_command"))));
    role.canSpawn = object.value(QStringLiteral("canSpawn")).toBool(
        object.value(QStringLiteral("can_spawn")).toBool(false));
    if (role.systemPrompt.isEmpty()) {
      role.systemPrompt = QStringLiteral("Complete the delegated task and return a compact result.");
    }
    if (out) out->append(role);
  }
  return warnings;
}

SwarmWorkerPolicy SwarmWorkerPolicy::forSession(const Session &session)
{
  SwarmWorkerPolicy policy;
  policy.role = session.extra.value(QStringLiteral("swarmRole")).toString();
  policy.label = session.extra.value(QStringLiteral("swarmLabel")).toString();
  // A child session is either a swarm worker (swarmAgentId) or a task child
  // (subagentParent); both get the role tool policy.
  policy.worker = !session.extra.value(QStringLiteral("swarmAgentId")).toString().isEmpty()
      || !session.extra.value(QStringLiteral("subagentParent")).toString().isEmpty();
  policy.canWrite = session.extra.value(QStringLiteral("swarmCanWrite")).toBool(false);
  policy.canSpawn = session.extra.value(QStringLiteral("swarmCanSpawn")).toBool(false);
  for (const QJsonValue &value : session.extra.value(QStringLiteral("swarmAllowedTools")).toArray()) {
    if (value.isString()) policy.allowedTools.append(value.toString());
  }
  for (const QJsonValue &value : session.extra.value(QStringLiteral("swarmDisallowedTools")).toArray()) {
    if (value.isString()) policy.disallowedTools.append(value.toString());
  }
  return policy;
}

namespace {
// Agent definitions written for other harnesses use capitalized tool names
// (Read, Grep, Glob, Edit, Write, Bash); map them onto this harness's names.
QStringList toolPolicyNames(const QString &toolName)
{
  static const QHash<QString, QStringList> aliases{
      {QStringLiteral("read_file"), {QStringLiteral("Read")}},
      {QStringLiteral("search_files"), {QStringLiteral("Grep")}},
      {QStringLiteral("glob_files"), {QStringLiteral("Glob")}},
      {QStringLiteral("list_files"), {QStringLiteral("LS")}},
      {QStringLiteral("write_file"), {QStringLiteral("Write")}},
      {QStringLiteral("edit_file"), {QStringLiteral("Edit")}},
      {QStringLiteral("run_command"), {QStringLiteral("Bash")}}};
  QStringList names{toolName};
  names.append(aliases.value(toolName));
  return names;
}

bool toolListAllows(const QStringList &list, const QString &toolName)
{
  for (const QString &name : toolPolicyNames(toolName)) {
    if (list.contains(name)) return true;
  }
  return false;
}
} // namespace

bool SwarmWorkerPolicy::allowsTool(const QString &toolName) const
{
  if (!worker) return true;
  if (!disallowedTools.isEmpty() && toolListAllows(disallowedTools, toolName)) return false;
  if (isSwarmSpawnToolName(toolName) && !canSpawn) return false;
  if (isWriteOrExecToolName(toolName) && !canWrite) return false;
  if (!allowedTools.isEmpty() && !toolListAllows(allowedTools, toolName)) return false;
  return true;
}

bool isSwarmToolName(const QString &name)
{
  return name == QStringLiteral("spawn_agent") || name == QStringLiteral("wait_agents")
      || name == QStringLiteral("list_agents") || name == QStringLiteral("cancel_agent")
      || name == QStringLiteral("swarm_board") || name == QStringLiteral("message_agent")
      || name == QStringLiteral("review_agent");
}

bool isSwarmSpawnToolName(const QString &name)
{
  return name == QStringLiteral("spawn_agent") || name == QStringLiteral("wait_agents")
      || name == QStringLiteral("list_agents") || name == QStringLiteral("cancel_agent")
      || name == QStringLiteral("review_agent") || name == QStringLiteral("task");
}

bool isWriteOrExecToolName(const QString &name)
{
  static const QSet<QString> names{
      QStringLiteral("write_file"), QStringLiteral("edit_file"), QStringLiteral("run_command"),
      QStringLiteral("background_process"), QStringLiteral("docker_action"),
      QStringLiteral("preview_act"), QStringLiteral("preview_evaluate"),
      QStringLiteral("preview_scroll"), QStringLiteral("preview_key"),
      QStringLiteral("preview_select"), QStringLiteral("preview_viewport"),
      QStringLiteral("memory_save")};
  return names.contains(name);
}

QString swarmOrchestratorPrompt()
{
  return QStringLiteral(
      "Agent swarm: you can delegate work with spawn_agent.\n"
      "- Delegate only independent, self-contained subtasks; do small or sequential work yourself.\n"
      "- Workers do NOT see this conversation. Put every needed fact, path, constraint and the exact "
      "output format in the task text.\n"
      "- Launch independent workers in the SAME turn so they run in parallel.\n"
      "- Prefer read-only roles. Never let two workers modify the same files; parallel implementers need "
      "isolated workspaces.\n"
      "- Workers return summaries. Verify important claims (read the cited files) before relying on them.\n"
      "- After workers finish, synthesize one coherent answer; do not just paste their outputs.\n"
      "- Do not use a swarm for a small, sequential, or tightly coupled task, and do not recurse "
      "without a clear reason.\n"
      "Use list_agents to inspect running workers, wait_agents to collect background results, and "
      "cancel_agent to stop one.");
}

SwarmManager::SwarmManager(ConversationStore *store, AppSettings *settings, QObject *parent)
    : QObject(parent), store_(store), settings_(settings)
{
  // The UI adapter in the next phase bridges worker events with queued
  // connections, which need these registered.
  qRegisterMetaType<AgentState>("lazycoder::AgentState");
  qRegisterMetaType<TokenUsage>("lazycoder::TokenUsage");
  qRegisterMetaType<AgentResult>("lazycoder::AgentResult");
}

SwarmManager::~SwarmManager()
{
  for (AgentRecord &record : agents_) {
    if (record.timeoutTimer) {
      record.timeoutTimer->stop();
      record.timeoutTimer = nullptr; // QObject child of this manager
    }
  }
  agents_.clear();
  queues_.clear();
}

SwarmLimits SwarmManager::limits() const
{
  SwarmLimits limits;
  if (settings_) {
    limits.maxConcurrent = qBound(1, settings_->swarmMaxConcurrent, 16);
    limits.maxDepth = qBound(0, settings_->swarmMaxDepth, 3);
    limits.maxTotalAgents = qBound(1, settings_->swarmMaxTotalAgents, 200);
    limits.totalTokenBudget = qBound<qint64>(qint64(1000), qint64(settings_->swarmTokenBudget),
                                             qint64(100000000));
    limits.workerTimeoutMs = qBound(1000, settings_->swarmWorkerTimeoutSec * 1000, 24 * 60 * 60 * 1000);
  }
  return limits;
}

QString SwarmManager::swarmIdFor(ConversationStore *store, const QString &sessionId)
{
  if (!store) return sessionId;
  QString current = sessionId;
  QSet<QString> seen;
  while (!current.isEmpty() && !seen.contains(current)) {
    seen.insert(current);
    const Session *session = store->find(current);
    if (!session) return current;
    const QString parent = session->extra.value(QStringLiteral("swarmRoot")).toString();
    if (!parent.isEmpty()) return parent;
    const QString legacyParent = session->extra.value(QStringLiteral("subagentParent")).toString();
    if (legacyParent.isEmpty()) return current;
    current = legacyParent;
  }
  return current;
}

const RoleRegistry &SwarmManager::rolesFor(const QString &workspaceRoot)
{
  auto it = roleCache_.find(workspaceRoot);
  if (it == roleCache_.end()) {
    it = roleCache_.insert(workspaceRoot, RoleRegistry::load(workspaceRoot));
  }
  return it.value();
}

QStringList SwarmManager::roleNames(const QString &workspaceRoot)
{
  return rolesFor(workspaceRoot).names();
}

QString SwarmManager::roleCatalog(const QString &workspaceRoot)
{
  QStringList lines;
  for (const AgentRole &role : rolesFor(workspaceRoot).roles()) {
    lines.append(QStringLiteral("- %1: %2").arg(role.name, role.description));
  }
  return lines.join(QLatin1Char('\n'));
}

bool SwarmManager::prepareWorkspace(AgentRecord &record, QString *error)
{
  record.workspace = record.baseWorkspace;
  if (record.workspaceMode == WorkspaceMode::Shared) return true;
  if (record.baseWorkspace.isEmpty()) {
    if (error) *error = QStringLiteral("The parent task has no workspace.");
    return false;
  }
  if (record.workspaceMode == WorkspaceMode::GitWorktree) {
    const ProcessOutcome inside =
        runGit({QStringLiteral("rev-parse"), QStringLiteral("--is-inside-work-tree")},
               record.baseWorkspace);
    if (inside.exitCode != 0 || inside.stdoutText.trimmed() != QStringLiteral("true")) {
      if (error) *error = QStringLiteral("workspace=git_worktree requires the task workspace to be a git repository.");
      return false;
    }
    const ProcessOutcome head =
        runGit({QStringLiteral("rev-parse"), QStringLiteral("HEAD")}, record.baseWorkspace);
    if (head.exitCode != 0) {
      if (error) *error = QStringLiteral("Could not resolve the repository HEAD: %1").arg(head.stderrText.trimmed());
      return false;
    }
    ensureGitExclude(record.baseWorkspace);
    record.baseCommit = head.stdoutText.trimmed();
    record.branch = QStringLiteral("swarm/%1/%2").arg(record.swarmId.left(8), record.id);
    const QString path = QDir(record.baseWorkspace)
                             .filePath(QStringLiteral(".lazycoder/worktrees/") + record.id);
    QDir().mkpath(QFileInfo(path).absolutePath());
    if (QFileInfo::exists(path)) {
      runGit({QStringLiteral("worktree"), QStringLiteral("remove"), QStringLiteral("--force"), path},
             record.baseWorkspace);
      QDir(path).removeRecursively();
    }
    const ProcessOutcome added =
        runGit({QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-b"), record.branch,
                path, record.baseCommit},
               record.baseWorkspace);
    if (added.exitCode != 0) {
      if (error) {
        *error = QStringLiteral("Could not create the worker worktree: %1")
                     .arg(added.stderrText.trimmed());
      }
      return false;
    }
    record.workspace = path;
    return true;
  }

  // TempCopy: non-git projects (or an explicit copy request).
  const QString path = QDir(QDir::tempPath()).filePath(QStringLiteral("lazycoder-swarm-") + record.id);
  QDir(path).removeRecursively();
  if (!copyWorkspace(record.baseWorkspace, path)) {
    if (error) *error = QStringLiteral("Could not copy the workspace for this worker.");
    return false;
  }
  record.workspace = path;
  return true;
}

void SwarmManager::releasePathLocks(const AgentRecord &record)
{
  for (const QString &key : record.pathLockKeys) {
    if (pathOwners_.value(key) == record.id) pathOwners_.remove(key);
  }
}

void SwarmManager::captureWorkspace(AgentRecord &record)
{
  if (record.workspaceCaptured) return;
  record.workspaceCaptured = true;
  if (record.workspaceMode == WorkspaceMode::GitWorktree) {
    runGit({QStringLiteral("add"), QStringLiteral("-A")}, record.workspace);
    const ProcessOutcome status =
        runGit({QStringLiteral("status"), QStringLiteral("--porcelain")}, record.workspace);
    if (!status.stdoutText.trimmed().isEmpty()) {
      QStringList commitArgs = gitIdentityConfig(record.baseWorkspace);
      commitArgs << QStringLiteral("commit") << QStringLiteral("-m")
                 << QStringLiteral("swarm: %1 (%2)").arg(record.label, record.id);
      runGit(commitArgs, record.workspace);
    }
    const ProcessOutcome stat =
        runGit({QStringLiteral("diff"), QStringLiteral("--stat"), record.baseCommit},
               record.workspace);
    record.diffStat = stat.stdoutText.trimmed();
    const ProcessOutcome names =
        runGit({QStringLiteral("diff"), QStringLiteral("--name-only"), record.baseCommit},
               record.workspace);
    for (const QString &line : names.stdoutText.split(QLatin1Char('\n'))) {
      if (!line.trimmed().isEmpty()) record.workspaceArtifacts.append(line.trimmed());
    }
    return;
  }
  if (record.workspaceMode == WorkspaceMode::TempCopy) {
    QStringList changed;
    collectChangedFiles(record.baseWorkspace, record.workspace, QString(), &changed);
    record.workspaceArtifacts = changed;
    record.diffStat = changed.isEmpty()
        ? QString()
        : QStringLiteral("%1 file(s) changed").arg(changed.size());
  }
}

MergeResult SwarmManager::mergeWorkspace(const AgentRecord &record, bool apply)
{
  MergeResult result;
  if (record.workspaceMode != WorkspaceMode::GitWorktree || record.branch.isEmpty()) {
    result.message = QStringLiteral("Only git-worktree workers can be merged.");
    return result;
  }
  const ProcessOutcome tree =
      runGit({QStringLiteral("merge-tree"), QStringLiteral("--write-tree"),
              QStringLiteral("--name-only"), QStringLiteral("--no-messages"),
              QStringLiteral("HEAD"), record.branch},
             record.baseWorkspace);
  const QStringList lines = tree.stdoutText.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  if (!lines.isEmpty()) result.tree = lines.first().trimmed();
  if (tree.exitCode == 0) {
    result.ok = true;
    if (!apply) {
      result.message = QStringLiteral("Clean 3-way merge; no conflicts.");
      return result;
    }
    const ProcessOutcome merged =
        runGit({QStringLiteral("merge"), QStringLiteral("--no-ff"), QStringLiteral("--no-edit"),
                record.branch},
               record.baseWorkspace);
    if (merged.exitCode != 0) {
      runGit({QStringLiteral("merge"), QStringLiteral("--abort")}, record.baseWorkspace);
      result.ok = false;
      result.message = QStringLiteral("Merge failed and was aborted: %1")
                           .arg(merged.stderrText.trimmed());
      return result;
    }
    result.message = QStringLiteral("Merged %1.").arg(record.branch);
    return result;
  }
  if (tree.exitCode == 1) {
    result.conflict = true;
    for (int i = 1; i < lines.size(); ++i) {
      const QString line = lines.at(i).trimmed();
      if (!line.isEmpty()) result.conflictedPaths.append(line);
    }
    result.message = result.conflictedPaths.isEmpty()
        ? QStringLiteral("Merge conflicts detected.")
        : QStringLiteral("Merge conflicts in: %1").arg(result.conflictedPaths.join(QStringLiteral(", ")));
    return result;
  }
  result.message = QStringLiteral("Merge check failed: %1").arg(tree.stderrText.trimmed());
  return result;
}

MergeResult SwarmManager::mergeResult(const QString &agentId, bool apply)
{
  const auto it = agents_.find(agentId);
  if (it == agents_.end()) {
    MergeResult result;
    result.message = QStringLiteral("Unknown worker %1.").arg(agentId);
    return result;
  }
  if (!agentStateIsTerminal(it->state)) {
    MergeResult result;
    result.message = QStringLiteral("Worker %1 is still %2.").arg(agentId, agentStateName(it->state));
    return result;
  }
  captureWorkspace(it.value());
  return mergeWorkspace(it.value(), apply);
}

bool SwarmManager::discardResult(const QString &agentId)
{
  const auto it = agents_.find(agentId);
  if (it == agents_.end() || !agentStateIsTerminal(it->state)) return false;
  AgentRecord &record = it.value();
  bool ok = true;
  if (record.workspaceMode == WorkspaceMode::GitWorktree) {
    const ProcessOutcome removed =
        runGit({QStringLiteral("worktree"), QStringLiteral("remove"), QStringLiteral("--force"),
                record.workspace},
               record.baseWorkspace);
    ok = removed.exitCode == 0;
    if (!record.branch.isEmpty()) runGit({QStringLiteral("branch"), QStringLiteral("-D"), record.branch},
                                        record.baseWorkspace);
  } else if (record.workspaceMode == WorkspaceMode::TempCopy) {
    ok = QDir(record.workspace).removeRecursively();
  }
  releasePathLocks(record);
  return ok;
}

void SwarmManager::noteRateLimited(int delayMs)
{
  if (delayMs <= 0) return;
  rateLimitedUntilMs_ = qMax(rateLimitedUntilMs_, nowMs() + delayMs);
}

int SwarmManager::rateLimitDelayMs() const
{
  return int(qMax<qint64>(0, rateLimitedUntilMs_ - nowMs()));
}

QString SwarmManager::workspaceForSwarm(const QString &swarmId) const
{
  if (store_) {
    if (const Session *session = store_->find(swarmId)) return session->workspace;
  }
  for (const AgentRecord &record : agents_) {
    if (record.swarmId == swarmId && !record.baseWorkspace.isEmpty()) return record.baseWorkspace;
  }
  return QString();
}

QString SwarmManager::boardPath(const QString &swarmId) const
{
  const QString workspace = workspaceForSwarm(swarmId);
  if (workspace.isEmpty()) return QString();
  return QDir(workspace).filePath(QStringLiteral(".lazycoder/swarm/%1/board.json").arg(swarmId));
}

QString SwarmManager::agentLabelFor(const QString &agentId) const
{
  return agents_.value(agentId).label;
}

QString SwarmManager::recordPeerMessage(const QString &swarmId, const QString &from,
                                        const QString &to, const QString &text)
{
  if (text.trimmed().isEmpty()) return QString();
  QMutexLocker locker(&boardMutex_);
  const QString path = boardPath(swarmId);
  if (path.isEmpty()) return QString();
  QDir().mkpath(QFileInfo(path).absolutePath());
  QJsonObject board;
  {
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) board = QJsonDocument::fromJson(file.readAll()).object();
  }
  QJsonArray messages = board.value(QStringLiteral("messages")).toArray();
  const QString id = newId(QStringLiteral("m-"));
  messages.append(QJsonObject{{QStringLiteral("id"), id},
                              {QStringLiteral("from"), from},
                              {QStringLiteral("to"), to},
                              {QStringLiteral("text"), text},
                              {QStringLiteral("at"), double(nowMs())},
                              {QStringLiteral("read"), false}});
  board[QStringLiteral("messages")] = messages;
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly)) return QString();
  file.write(QJsonDocument(board).toJson(QJsonDocument::Indented));
  return file.commit() ? id : QString();
}

QString SwarmManager::boardAction(const QString &swarmId, const QString &agentId,
                                  const QString &action, const QJsonObject &arguments)
{
  const QString normalized = action.trimmed().toLower();
  QMutexLocker locker(&boardMutex_);
  const QString path = boardPath(swarmId);
  if (path.isEmpty()) return QStringLiteral("No workspace is available for this swarm.");
  QDir().mkpath(QFileInfo(path).absolutePath());
  QJsonObject board;
  {
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) board = QJsonDocument::fromJson(file.readAll()).object();
  }
  QJsonArray tasks = board.value(QStringLiteral("tasks")).toArray();
  QJsonArray messages = board.value(QStringLiteral("messages")).toArray();
  const QString actor = agentId.isEmpty() ? QStringLiteral("orchestrator") : agentId;
  const auto save = [&board, &tasks, &messages, &path]() -> bool {
    board[QStringLiteral("tasks")] = tasks;
    board[QStringLiteral("messages")] = messages;
    board[QStringLiteral("updatedAt")] = double(nowMs());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    file.write(QJsonDocument(board).toJson(QJsonDocument::Indented));
    return file.commit();
  };
  const auto findTask = [&tasks](const QString &id) {
    for (int i = 0; i < tasks.size(); ++i) {
      if (tasks.at(i).toObject().value(QStringLiteral("id")).toString() == id) return i;
    }
    return -1;
  };
  const auto taskLine = [](const QJsonObject &task) {
    const QString owner = task.value(QStringLiteral("owner")).toString();
    const QString note = task.value(QStringLiteral("note")).toString();
    return QStringLiteral("- %1 [%2]%3 %4%5")
        .arg(task.value(QStringLiteral("id")).toString(),
             task.value(QStringLiteral("status")).toString(QStringLiteral("todo")),
             owner.isEmpty() ? QString() : QStringLiteral(" @") + owner,
             task.value(QStringLiteral("title")).toString(),
             note.isEmpty() ? QString() : QStringLiteral(" — ") + note.left(160));
  };

  if (normalized == QStringLiteral("list") || normalized.isEmpty()) {
    int unread = 0;
    for (const QJsonValue &value : messages) {
      const QJsonObject message = value.toObject();
      if (!message.value(QStringLiteral("read")).toBool()
          && message.value(QStringLiteral("to")).toString() == actor) {
        ++unread;
      }
    }
    QStringList lines{QStringLiteral("Shared board (%1 tasks, %2 unread messages)")
                          .arg(tasks.size())
                          .arg(unread)};
    for (const QJsonValue &value : tasks) lines.append(taskLine(value.toObject()));
    if (tasks.isEmpty()) lines.append(QStringLiteral("(empty)"));
    return lines.join(QLatin1Char('\n'));
  }

  if (normalized == QStringLiteral("add")) {
    const QString title = arguments.value(QStringLiteral("title")).toString().trimmed();
    if (title.isEmpty()) return QStringLiteral("board add requires a title.");
    QJsonObject task{{QStringLiteral("id"), newId(QStringLiteral("t-"))},
                     {QStringLiteral("title"), title.left(240)},
                     {QStringLiteral("note"), arguments.value(QStringLiteral("note")).toString()},
                     {QStringLiteral("status"), QStringLiteral("todo")},
                     {QStringLiteral("createdBy"), actor},
                     {QStringLiteral("createdAt"), double(nowMs())},
                     {QStringLiteral("updatedAt"), double(nowMs())}};
    tasks.append(task);
    if (!save()) return QStringLiteral("Could not save the shared board.");
    return QStringLiteral("Added %1: %2")
        .arg(task.value(QStringLiteral("id")).toString(), title);
  }

  if (normalized == QStringLiteral("claim")) {
    const QString id = arguments.value(QStringLiteral("task_id")).toString();
    const int index = findTask(id);
    if (index < 0) return QStringLiteral("Unknown task id '%1'.").arg(id);
    QJsonObject task = tasks.at(index).toObject();
    const QString owner = task.value(QStringLiteral("owner")).toString();
    const QString status = task.value(QStringLiteral("status")).toString(QStringLiteral("todo"));
    if (!owner.isEmpty() || status != QStringLiteral("todo")) {
      return QStringLiteral("Task %1 is already %2%3.")
          .arg(id, status, owner.isEmpty() ? QString() : QStringLiteral(" by ") + owner);
    }
    task[QStringLiteral("owner")] = actor;
    task[QStringLiteral("status")] = QStringLiteral("claimed");
    task[QStringLiteral("updatedAt")] = double(nowMs());
    tasks.replace(index, task);
    if (!save()) return QStringLiteral("Could not save the shared board.");
    return QStringLiteral("Claimed %1: %2").arg(id, task.value(QStringLiteral("title")).toString());
  }

  if (normalized == QStringLiteral("update")) {
    const QString id = arguments.value(QStringLiteral("task_id")).toString();
    const int index = findTask(id);
    if (index < 0) return QStringLiteral("Unknown task id '%1'.").arg(id);
    QJsonObject task = tasks.at(index).toObject();
    const QString owner = task.value(QStringLiteral("owner")).toString();
    if (!owner.isEmpty() && owner != actor) {
      return QStringLiteral("Task %1 is owned by %2.").arg(id, owner);
    }
    const QString status = arguments.value(QStringLiteral("status")).toString();
    if (!status.isEmpty()) {
      if (status != QStringLiteral("todo") && status != QStringLiteral("claimed")
          && status != QStringLiteral("done") && status != QStringLiteral("blocked")) {
        return QStringLiteral("status must be todo, claimed, done or blocked.");
      }
      task[QStringLiteral("status")] = status;
      if (status == QStringLiteral("done")) task[QStringLiteral("owner")] = owner;
    }
    if (arguments.contains(QStringLiteral("note"))) {
      task[QStringLiteral("note")] = arguments.value(QStringLiteral("note")).toString();
    }
    task[QStringLiteral("updatedAt")] = double(nowMs());
    tasks.replace(index, task);
    if (!save()) return QStringLiteral("Could not save the shared board.");
    return QStringLiteral("Updated %1: %2").arg(id, taskLine(task));
  }

  if (normalized == QStringLiteral("inbox")) {
    QStringList lines;
    for (int i = 0; i < messages.size(); ++i) {
      QJsonObject message = messages.at(i).toObject();
      if (message.value(QStringLiteral("to")).toString() != actor) continue;
      if (message.value(QStringLiteral("read")).toBool()) continue;
      lines.append(QStringLiteral("- from %1: %2")
                       .arg(message.value(QStringLiteral("from")).toString(),
                            message.value(QStringLiteral("text")).toString()));
      message[QStringLiteral("read")] = true;
      messages.replace(i, message);
    }
    if (!lines.isEmpty()) save();
    return lines.isEmpty() ? QStringLiteral("(no unread messages)") : lines.join(QLatin1Char('\n'));
  }

  return QStringLiteral("Unknown board action '%1' (use list, add, claim, update or inbox).")
      .arg(action);
}

void SwarmManager::restoreSwarm(const QString &workspace, const QString &swarmId)
{
  if (workspace.isEmpty() || swarmId.isEmpty() || restoredSwarms_.contains(swarmId)) return;
  QFile file(QDir(workspace)
                 .filePath(QStringLiteral(".lazycoder/swarm/%1/swarm.json").arg(swarmId)));
  if (!file.open(QIODevice::ReadOnly)) return;
  restoredSwarms_.insert(swarmId);
  const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
  for (const QJsonValue &value : root.value(QStringLiteral("agents")).toArray()) {
    const QJsonObject object = value.toObject();
    const QString id = object.value(QStringLiteral("id")).toString();
    if (id.isEmpty() || agents_.contains(id)) continue;
    AgentRecord record;
    record.id = id;
    record.swarmId = swarmId;
    record.sessionId = object.value(QStringLiteral("sessionId")).toString();
    record.parentSessionId = swarmId;
    record.baseWorkspace = workspace;
    record.workspace = object.value(QStringLiteral("workspace")).toString(workspace);
    record.workspaceMode =
        workspaceModeFromString(object.value(QStringLiteral("workspaceMode")).toString());
    record.branch = object.value(QStringLiteral("branch")).toString();
    record.baseCommit = object.value(QStringLiteral("baseCommit")).toString();
    record.resultSchema = object.value(QStringLiteral("resultSchema")).toObject();
    record.role = object.value(QStringLiteral("role")).toString();
    record.label = object.value(QStringLiteral("label")).toString();
    record.summary = object.value(QStringLiteral("summary")).toString();
    record.diffStat = object.value(QStringLiteral("diffStat")).toString();
    record.error = object.value(QStringLiteral("error")).toString();
    record.partial = object.value(QStringLiteral("partial")).toBool();
    record.state = agentStateFromName(object.value(QStringLiteral("state")).toString());
    if (!agentStateIsTerminal(record.state)) {
      record.state = AgentState::Cancelled;
      record.error = QStringLiteral("Interrupted by app exit.");
      record.partial = true;
    }
    record.createdAt = nowMs();
    record.startedAt = record.createdAt;
    record.finishedAt = record.createdAt;
    record.workspaceCaptured = true;
    record.usage.input = qint64(object.value(QStringLiteral("inputTokens")).toDouble());
    record.usage.output = qint64(object.value(QStringLiteral("outputTokens")).toDouble());
    agents_.insert(id, record);
    totalBySwarm_[swarmId] += 1;
    usageBySwarm_[swarmId] += record.usage;
  }
  finishedSwarms_.insert(swarmId);
}

SpawnReply SwarmManager::spawn(const SpawnRequest &request, const SpawnContext &context,
                               SwarmRunner runner)
{
  if (!settings_ || !settings_->swarmEnabled) {
    return {{}, QStringLiteral("Agent swarm is disabled in Settings.")};
  }
  if (!context.callerCanSpawn) {
    return {{}, QStringLiteral("This subagent role cannot spawn further agents.")};
  }
  if (!store_ || !store_->find(context.parentSessionId)) {
    return {{}, QStringLiteral("Parent task not found.")};
  }
  const SwarmLimits lim = limits();
  if (context.parentDepth + 1 > lim.maxDepth) {
    return {{}, QStringLiteral("Swarm depth limit reached (%1). This agent cannot delegate further.")
                    .arg(lim.maxDepth)};
  }
  const QString task = request.taskPrompt.trimmed();
  if (task.isEmpty()) return {{}, QStringLiteral("spawn_agent requires a non-empty task.")};

  const RoleRegistry &roles = rolesFor(context.workspace);
  if (!roles.contains(request.role)) {
    return {{}, QStringLiteral("Unknown swarm role '%1'. Available: %2")
                    .arg(request.role, roles.names().join(QStringLiteral(", ")))};
  }
  const AgentRole role = roles.role(request.role);
  const QString swarmId = swarmIdFor(store_, context.parentSessionId);
  if (totalBySwarm_.value(swarmId) >= lim.maxTotalAgents) {
    return {{}, QStringLiteral("Swarm agent limit reached (%1 for this task).").arg(lim.maxTotalAgents)};
  }
  const QString signature =
      swarmId + QLatin1Char('|') + role.name + QLatin1Char('|') + canonicalTaskHash(task);
  const int seen = signatureCounts_.value(signature);
  if (seen >= 2) {
    return {{}, QStringLiteral("Refused a third identical spawn (role '%1', same task). Reuse the "
                               "running worker's result or change the task.")
                    .arg(role.name)};
  }
  signatureCounts_.insert(signature, seen + 1);

  AgentRecord record;
  record.id = newId(QStringLiteral("w-"));
  record.swarmId = swarmId;
  record.requestId = newId(QStringLiteral("swarm-req-"));
  record.parentSessionId = context.parentSessionId;
  record.baseWorkspace = context.workspace;
  record.workspace = context.workspace;
  record.workspaceMode = request.workspace;
  record.mode = context.mode;
  record.role = role.name;
  record.label = request.label.trimmed().isEmpty() ? role.name : request.label.trimmed().left(60);
  record.taskPrompt = task;
  record.modelOverride = role.model;
  record.allowedTools = role.allowedTools;
  record.createdAt = nowMs();
  record.depth = context.parentDepth + 1;
  record.maxTurns = role.maxTurns > 0 ? role.maxTurns
                                     : qMax(1, settings_ ? settings_->subagentMaxTurns : 30);
  record.maxTokens = qMax(1, role.maxTokens);
  record.canWrite = role.canWrite;
  record.canSpawn = role.canSpawn;
  record.resultSchema = request.resultSchema;
  record.runner = std::move(runner);

  QString workspaceError;
  if (!prepareWorkspace(record, &workspaceError)) {
    return {{}, workspaceError};
  }

  // Shared workspace: writes need an explicit, disjoint file set. The lock
  // table rejects a path another live worker already owns.
  if (record.workspaceMode == WorkspaceMode::Shared) {
    if (record.canWrite && request.writePaths.isEmpty()) {
      return {{}, QStringLiteral("A writing worker in the shared workspace must declare "
                                 "write_paths (or use workspace=git_worktree).")};
    }
    QStringList acquired;
    for (const QString &path : request.writePaths) {
      const QString canonical = canonicalWriteTarget(record.baseWorkspace, path);
      if (canonical.isEmpty()) {
        for (const QString &key : acquired) pathOwners_.remove(key);
        return {{}, QStringLiteral("Write path '%1' escapes the workspace.").arg(path)};
      }
      const QString key = swarmId + QLatin1Char('|') + canonical;
      if (acquired.contains(key)) continue; // duplicate entry in write_paths
      if (pathOwners_.contains(key)) {
        for (const QString &held : acquired) pathOwners_.remove(held);
        return {{}, QStringLiteral("Write path '%1' is already owned by worker %2.")
                        .arg(path, pathOwners_.value(key))};
      }
      pathOwners_.insert(key, record.id);
      acquired.append(key);
      record.writePaths.append(canonical);
    }
    record.pathLockKeys = acquired;
  }

  Session &child = store_->create(record.label, record.workspace, context.mode, role.model);
  record.sessionId = child.id;
  child.extra[QStringLiteral("subagentParent")] = context.parentSessionId;
  child.extra[QStringLiteral("swarmRoot")] = swarmId;
  child.extra[QStringLiteral("swarmAgentId")] = record.id;
  child.extra[QStringLiteral("swarmRole")] = role.name;
  child.extra[QStringLiteral("swarmRolePrompt")] = role.systemPrompt;
  child.extra[QStringLiteral("swarmAllowedTools")] = QJsonArray::fromStringList(role.allowedTools);
  child.extra[QStringLiteral("swarmCanWrite")] = role.canWrite;
  child.extra[QStringLiteral("swarmCanSpawn")] = role.canSpawn;
  child.extra[QStringLiteral("swarmMaxTurns")] = role.maxTurns;
  child.extra[QStringLiteral("swarmMaxTokens")] = role.maxTokens;
  child.extra[QStringLiteral("swarmLabel")] = record.label;
  child.extra[QStringLiteral("swarmWorkspaceMode")] = workspaceModeName(record.workspaceMode);
  child.archived = true; // hidden from the sidebar; opened from its parent card
  store_->save();

  agents_.insert(record.id, record);
  totalBySwarm_[swarmId] += 1;
  queues_[swarmId].append(record.id);
  finishedSwarms_.remove(swarmId);

  emit agentSpawned(record.id);
  emit agentStateChanged(record.id, AgentState::Queued);
  // Deferred: AgentLoop records the tool-call -> agent mapping after spawn
  // returns, so starting the worker synchronously would let a very fast
  // completion arrive before the mapping exists.
  QTimer::singleShot(0, this, [this, swarmId] { pump(swarmId); });
  return {record.id, {}};
}

void SwarmManager::pump(const QString &swarmId)
{
  if (!settings_ || !settings_->swarmEnabled) return;
  if (pumping_) return; // a completion re-entered while this pump is running
  pumping_ = true;
  struct PumpReset {
    bool &flag;
    ~PumpReset() { flag = false; }
  } reset{pumping_};
  const SwarmLimits lim = limits();
  // A provider retry in any worker holds back new starts so a fan-out does
  // not multiply the same 429. Running workers keep their own backoff.
  if (!queues_.value(swarmId).isEmpty() && rateLimitDelayMs() > 0) {
    if (!ratePumpScheduled_.contains(swarmId)) {
      ratePumpScheduled_.insert(swarmId);
      QTimer::singleShot(rateLimitDelayMs(), this, [this, swarmId] {
        ratePumpScheduled_.remove(swarmId);
        pump(swarmId);
      });
    }
    return;
  }
  while (runningBySwarm_.value(swarmId) < lim.maxConcurrent
         && !queues_.value(swarmId).isEmpty()) {
    const QString agentId = queues_[swarmId].takeFirst();
    auto it = agents_.find(agentId);
    if (it == agents_.end() || it->state != AgentState::Queued) continue;
    if (usageBySwarm_.value(swarmId).total() >= lim.totalTokenBudget) {
      // Budget is exhausted: settle everything still queued without starting.
      if (!budgetWarned_.contains(swarmId)) {
        budgetWarned_.insert(swarmId);
        emit budgetWarning(QStringLiteral("Swarm token budget reached (%1 tokens); queued workers were cancelled.")
                               .arg(lim.totalTokenBudget));
      }
      const QStringList rest = queues_.value(swarmId);
      queues_[swarmId].clear();
      for (const QString &id : rest) {
        auto queued = agents_.find(id);
        if (queued == agents_.end() || queued->state != AgentState::Queued) continue;
        queued->state = AgentState::Cancelled;
        queued->partial = true;
        queued->error = QStringLiteral("Swarm token budget exceeded.");
        queued->finishedAt = nowMs();
        const AgentResult result = makeResult(queued.value());
        persistAgent(queued.value(), result);
        releasePathLocks(queued.value());
        emit agentStateChanged(id, AgentState::Cancelled);
        emitFinished(result);
      }
      break;
    }
    startAgent(agentId);
  }
  if (queues_.value(swarmId).isEmpty() && runningBySwarm_.value(swarmId) == 0) {
    if (!finishedSwarms_.contains(swarmId)) {
      finishedSwarms_.insert(swarmId);
      emit swarmFinished(swarmId);
    }
  } else {
    finishedSwarms_.remove(swarmId);
  }
}

SwarmTurnSpec SwarmManager::turnSpec(const AgentRecord &record, const QString &prompt,
                                     const QString &requestId) const
{
  SwarmTurnSpec spec;
  spec.agentId = record.id;
  spec.requestId = requestId;
  spec.sessionId = record.sessionId;
  spec.role = record.role;
  spec.taskPrompt = prompt;
  spec.mode = record.mode;
  spec.workspace = record.workspace;
  spec.modelOverride = record.modelOverride;
  spec.allowedTools = record.allowedTools;
  spec.depth = record.depth;
  spec.maxTurns = record.maxTurns;
  spec.maxTokens = record.maxTokens;
  spec.canWrite = record.canWrite;
  spec.canSpawn = record.canSpawn;
  return spec;
}

bool SwarmManager::retryForSchema(AgentRecord &record, const QString &validationError)
{
  if (!record.runner.start) return false;
  const QString requestId = newId(QStringLiteral("swarm-req-"));
  const QString prompt =
      QStringLiteral("Your previous final answer did not satisfy the required JSON result schema. "
                     "Fix only the format/content errors below and return a corrected final answer.\n"
                     "Schema:\n%1\nValidation errors:\n%2\nPrevious answer:\n%3\n"
                     "Return ONLY the corrected answer (valid JSON matching the schema, no markdown "
                     "fences, no prose).")
          .arg(QString::fromUtf8(QJsonDocument(record.resultSchema).toJson(QJsonDocument::Compact)),
               validationError,
               readSummary(record).left(6000));
  record.requestId = requestId;
  record.summary.clear();
  const SwarmTurnSpec spec = turnSpec(record, prompt, requestId);
  const SwarmRunner runner = record.runner;
  return runner.start(spec);
}

void SwarmManager::startAgent(const QString &agentId)
{
  auto it = agents_.find(agentId);
  if (it == agents_.end() || it->state != AgentState::Queued) return;
  it->state = AgentState::Running;
  it->startedAt = nowMs();
  runningBySwarm_[it->swarmId] += 1;

  const SwarmLimits lim = limits();
  if (lim.workerTimeoutMs > 0) {
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setInterval(lim.workerTimeoutMs);
    connect(timer, &QTimer::timeout, this, [this, agentId, lim] {
      auto record = agents_.find(agentId);
      if (record == agents_.end() || record->state != AgentState::Running) return;
      cancelAgent(agentId, AgentState::TimedOut,
                  QStringLiteral("Worker timed out after %1s.").arg(lim.workerTimeoutMs / 1000));
    });
    it->timeoutTimer = timer;
    timer->start();
  }

  const SwarmTurnSpec spec = turnSpec(*it, it->taskPrompt, it->requestId);

  // Copy before emitting: a slot could spawn (and rehash the agent map).
  const SwarmRunner runner = it->runner;
  emit agentStateChanged(agentId, AgentState::Running);
  if (!runner.start || !runner.start(spec)) {
    noteFinished(agentId, AgentState::Failed,
                 QStringLiteral("Could not start the worker turn."));
  }
}

bool SwarmManager::cancel(const QString &agentId)
{
  return cancelAgent(agentId, AgentState::Cancelled, QStringLiteral("Cancelled by the user."));
}

void SwarmManager::cancelAll()
{
  const QStringList ids = agents_.keys();
  for (const QString &id : ids) {
    const auto it = agents_.constFind(id);
    if (it != agents_.constEnd() && !agentStateIsTerminal(it->state)) cancel(id);
  }
}

void SwarmManager::cancelForParent(const QString &parentSessionId)
{
  const QStringList ids = agentIdsForParent(parentSessionId);
  for (const QString &id : ids) {
    const auto it = agents_.constFind(id);
    if (it != agents_.constEnd() && !agentStateIsTerminal(it->state)) cancel(id);
  }
}

bool SwarmManager::cancelAgent(const QString &agentId, AgentState finalState,
                               const QString &reason)
{
  auto it = agents_.find(agentId);
  if (it == agents_.end() || agentStateIsTerminal(it->state)) return false;
  AgentRecord &record = it.value();
  const QString swarmId = record.swarmId;
  const QString requestId = record.requestId;
  const bool wasRunning = record.state == AgentState::Running
      || record.state == AgentState::WaitingPermission;
  if (record.state == AgentState::Queued) {
    queues_[swarmId].removeAll(agentId);
  }
  if (record.timeoutTimer) {
    record.timeoutTimer->stop();
    record.timeoutTimer->deleteLater();
    record.timeoutTimer = nullptr;
  }
  record.state = finalState;
  record.error = reason;
  record.partial = finalState != AgentState::Completed;
  record.finishedAt = nowMs();
  if (wasRunning) runningBySwarm_[swarmId] = qMax(0, runningBySwarm_.value(swarmId) - 1);
  const SwarmRunner runner = record.runner;
  captureWorkspace(record);
  const AgentResult result = makeResult(record);
  persistAgent(record, result);
  releasePathLocks(record);
  if (wasRunning && runner.cancel && !requestId.isEmpty()) runner.cancel(requestId);
  emit agentStateChanged(agentId, finalState);
  emitFinished(result);
  pump(swarmId);
  return true;
}

void SwarmManager::noteFinished(const QString &agentId, AgentState state, const QString &error,
                                const QString &summary)
{
  auto it = agents_.find(agentId);
  if (it == agents_.end() || agentStateIsTerminal(it->state)) return;
  if (!agentStateIsTerminal(state)) return;
  AgentRecord &record = it.value();
  QString finalError = error;
  if (state == AgentState::Completed && !record.resultSchema.isEmpty()) {
    const QString answer = summary.isEmpty() ? readSummary(record) : summary;
    QString validationError;
    if (!validateWorkerResult(answer, record.resultSchema, &validationError)) {
      if (record.validationRetries < 1) {
        record.validationRetries += 1;
        if (retryForSchema(record, validationError)) return;
      }
      state = AgentState::Failed;
      finalError = QStringLiteral("Result did not match result_schema: ") + validationError;
    }
  }
  const QString swarmId = record.swarmId;
  if (record.timeoutTimer) {
    record.timeoutTimer->stop();
    record.timeoutTimer->deleteLater();
    record.timeoutTimer = nullptr;
  }
  if (record.state == AgentState::Running || record.state == AgentState::WaitingPermission) {
    runningBySwarm_[swarmId] = qMax(0, runningBySwarm_.value(swarmId) - 1);
  } else if (record.state == AgentState::Queued) {
    queues_[swarmId].removeAll(agentId);
  }
  record.state = state;
  record.error = finalError;
  record.summary = summary;
  record.finishedAt = nowMs();
  record.partial = record.partial || state == AgentState::TimedOut
      || state == AgentState::Cancelled;
  captureWorkspace(record);
  const AgentResult result = makeResult(record);
  persistAgent(record, result);
  releasePathLocks(record);
  emit agentStateChanged(agentId, state);
  emitFinished(result);
  pump(swarmId);
}

void SwarmManager::noteUsage(const QString &agentId, const QJsonObject &usage)
{
  const TokenUsage delta = tokenUsageFromJson(usage);
  if (delta.total() <= 0) return;
  TokenUsage current;
  QString swarmId;
  QString parentSessionId;
  int maxTokens = 0;
  {
    auto it = agents_.find(agentId);
    if (it == agents_.end() || agentStateIsTerminal(it->state)) return;
    it->usage += delta;
    current = it->usage;
    maxTokens = it->maxTokens;
    swarmId = it->swarmId;
    parentSessionId = it->parentSessionId;
    usageBySwarm_[swarmId] += delta;
  }
  // UI meters consume this; slots may spawn, so no iterator escapes above.
  emit agentUsageChanged(agentId, current);
  if (current.total() > maxTokens) {
    cancelAgent(agentId, AgentState::Cancelled,
                QStringLiteral("Worker token limit reached (%1).").arg(maxTokens));
    return;
  }
  const SwarmLimits lim = limits();
  if (usageBySwarm_.value(swarmId).total() > lim.totalTokenBudget) {
    if (!budgetWarned_.contains(swarmId)) {
      budgetWarned_.insert(swarmId);
      emit budgetWarning(QStringLiteral("Swarm token budget exceeded (%1/%2 tokens); workers were cancelled.")
                             .arg(usageBySwarm_.value(swarmId).total())
                             .arg(lim.totalTokenBudget));
    }
    const QStringList ids = agentIdsForParent(parentSessionId);
    for (const QString &id : ids) {
      auto other = agents_.find(id);
      if (other == agents_.end() || agentStateIsTerminal(other->state)) continue;
      if (other->swarmId != swarmId) continue;
      cancelAgent(id, AgentState::Cancelled, QStringLiteral("Swarm token budget exceeded."));
    }
  }
}

void SwarmManager::notePermission(const QString &agentId, bool waiting)
{
  auto it = agents_.find(agentId);
  if (it == agents_.end()) return;
  if (waiting && it->state == AgentState::Running) {
    it->state = AgentState::WaitingPermission;
    emit agentStateChanged(agentId, AgentState::WaitingPermission);
  } else if (!waiting && it->state == AgentState::WaitingPermission) {
    it->state = AgentState::Running;
    emit agentStateChanged(agentId, AgentState::Running);
  }
}

bool SwarmManager::isFinished(const QString &agentId) const
{
  const auto it = agents_.constFind(agentId);
  return it == agents_.constEnd() || agentStateIsTerminal(it->state);
}

QString SwarmManager::requestIdForAgent(const QString &agentId) const
{
  return agents_.value(agentId).requestId;
}

QString SwarmManager::childSessionIdForAgent(const QString &agentId) const
{
  return agents_.value(agentId).sessionId;
}

QString SwarmManager::swarmIdForAgent(const QString &agentId) const
{
  return agents_.value(agentId).swarmId;
}

QString SwarmManager::workspaceForAgent(const QString &agentId) const
{
  return agents_.value(agentId).workspace;
}

QString SwarmManager::diffStatForAgent(const QString &agentId) const
{
  return agents_.value(agentId).diffStat;
}

QStringList SwarmManager::writePathsForAgent(const QString &agentId) const
{
  return agents_.value(agentId).writePaths;
}

QStringList SwarmManager::agentIdsForParent(const QString &parentSessionId) const
{
  QStringList ids;
  for (const AgentRecord &record : agents_) {
    if (record.parentSessionId == parentSessionId) ids.append(record.id);
  }
  return ids;
}

AgentResult SwarmManager::result(const QString &agentId) const
{
  const auto it = agents_.constFind(agentId);
  return it == agents_.constEnd() ? AgentResult{} : makeResult(it.value());
}

QVector<AgentResult> SwarmManager::waitAll(const QStringList &agentIds, int timeoutMs)
{
  const auto allDone = [this, &agentIds] {
    for (const QString &id : agentIds) {
      if (!isFinished(id)) return false;
    }
    return true;
  };
  if (!allDone()) {
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    if (timeoutMs >= 0) {
      timer.setInterval(timeoutMs);
      connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
      timer.start();
    }
    const auto check = [&] {
      if (allDone()) loop.quit();
    };
    const QMetaObject::Connection connection =
        connect(this, &SwarmManager::agentFinished, &loop, [&](const AgentResult &) { check(); });
    check();
    if (!allDone()) loop.exec();
    disconnect(connection);
  }
  QVector<AgentResult> out;
  out.reserve(agentIds.size());
  for (const QString &id : agentIds) out.append(result(id));
  return out;
}

SwarmSnapshot SwarmManager::snapshot(const QString &swarmId) const
{
  SwarmSnapshot snapshot;
  snapshot.swarmId = swarmId;
  snapshot.tokenBudget = limits().totalTokenBudget;
  for (const AgentRecord &record : agents_) {
    if (!swarmId.isEmpty() && record.swarmId != swarmId) continue;
    ++snapshot.total;
    switch (record.state) {
    case AgentState::Queued: ++snapshot.queued; break;
    case AgentState::Running:
    case AgentState::WaitingPermission: ++snapshot.running; break;
    case AgentState::Completed: ++snapshot.completed; break;
    case AgentState::Failed: ++snapshot.failed; break;
    case AgentState::Cancelled:
    case AgentState::TimedOut: ++snapshot.cancelled; break;
    }
    snapshot.usage += record.usage;
    AgentSnapshot agent;
    agent.id = record.id;
    agent.role = record.role;
    agent.label = record.label;
    agent.state = record.state;
    agent.depth = record.depth;
    agent.elapsedMs = (record.finishedAt > 0 ? record.finishedAt : nowMs())
        - (record.startedAt > 0 ? record.startedAt : record.createdAt);
    agent.usage = record.usage;
    agent.sessionId = record.sessionId;
    agent.isolated = record.workspaceMode != WorkspaceMode::Shared;
    agent.currentAction = record.state == AgentState::Running
        ? currentActionFor(store_, record.sessionId)
        : QString();
    snapshot.agents.append(agent);
  }
  return snapshot;
}

QString SwarmManager::readSummary(const AgentRecord &record) const
{
  if (!record.summary.isEmpty()) return record.summary;
  if (!store_) return QString();
  const Session *session = store_->find(record.sessionId);
  if (!session) return QString();
  for (int i = session->messages.size() - 1; i >= 0; --i) {
    const Message &message = session->messages.at(i);
    if (message.isAssistant() && !message.content.isEmpty()) return message.content;
  }
  return QString();
}

AgentResult SwarmManager::makeResult(const AgentRecord &record) const
{
  const SwarmLimits lim = limits();
  AgentResult result;
  result.id = record.id;
  result.sessionId = record.sessionId;
  result.role = record.role;
  result.label = record.label;
  result.finalState = record.state;
  result.summary = truncateResult(readSummary(record), lim.summaryCap);
  if (record.state == AgentState::Cancelled || record.state == AgentState::TimedOut
      || record.state == AgentState::Failed) {
    if (result.summary.isEmpty()) result.summary = QStringLiteral("(worker produced no result)");
  }
  result.usage = record.usage;
  result.elapsedMs = (record.finishedAt > 0 ? record.finishedAt : nowMs())
      - (record.startedAt > 0 ? record.startedAt : record.createdAt);
  result.error = record.error;
  result.partial = record.partial;
  result.workspace = record.workspaceMode == WorkspaceMode::Shared ? QString() : record.workspace;
  result.diffStat = record.diffStat;
  result.artifacts = record.workspaceArtifacts;
  if (store_) {
    if (const Session *session = store_->find(record.sessionId)) {
      for (const Change &change : session->changes) result.artifacts.append(change.path);
    }
  }
  result.artifacts.removeDuplicates();
  const QString root = record.baseWorkspace.isEmpty() ? record.workspace : record.baseWorkspace;
  result.transcriptPath = QDir(root)
      .filePath(QStringLiteral(".lazycoder/swarm/%1/%2.jsonl").arg(record.swarmId, record.id));
  return result;
}

void SwarmManager::persistAgent(const AgentRecord &record, const AgentResult &result)
{
  const QString root = record.baseWorkspace.isEmpty() ? record.workspace : record.baseWorkspace;
  if (root.isEmpty()) return;
  const QString directory = QDir(root)
      .filePath(QStringLiteral(".lazycoder/swarm/") + record.swarmId);
  if (!QDir().mkpath(directory)) return;
  const QString transcriptPath = QDir(directory).filePath(record.id + QStringLiteral(".jsonl"));
  QSaveFile transcript(transcriptPath);
  if (transcript.open(QIODevice::WriteOnly | QIODevice::Text)) {
    QJsonObject meta{
        {QStringLiteral("type"), QStringLiteral("agent")},
        {QStringLiteral("agentId"), record.id},
        {QStringLiteral("sessionId"), record.sessionId},
        {QStringLiteral("role"), record.role},
        {QStringLiteral("label"), record.label},
        {QStringLiteral("state"), agentStateName(record.state)},
        {QStringLiteral("summary"), result.summary},
        {QStringLiteral("error"), record.error},
        {QStringLiteral("partial"), record.partial},
        {QStringLiteral("workspace"), record.workspace},
        {QStringLiteral("diffStat"), record.diffStat},
        {QStringLiteral("resultSchema"), record.resultSchema},
        {QStringLiteral("inputTokens"), double(record.usage.input)},
        {QStringLiteral("outputTokens"), double(record.usage.output)}};
    transcript.write(QJsonDocument(meta).toJson(QJsonDocument::Compact) + '\n');
    if (store_) {
      if (const Session *session = store_->find(record.sessionId)) {
        for (const Message &message : session->messages) {
          transcript.write(QJsonDocument(message.toJson()).toJson(QJsonDocument::Compact) + '\n');
        }
      }
    }
    transcript.commit();
  }

  const int summaryCap = limits().summaryCap;
  QJsonArray agents;
  for (const AgentRecord &other : agents_) {
    if (other.swarmId != record.swarmId) continue;
    QString summary;
    if (other.id == record.id) {
      summary = result.summary;
    } else {
      summary = truncateResult(readSummary(other), summaryCap);
      if (summary.isEmpty() && (other.state == AgentState::Cancelled
                                || other.state == AgentState::TimedOut
                                || other.state == AgentState::Failed)) {
        summary = QStringLiteral("(worker produced no result)");
      }
    }
    agents.append(QJsonObject{
        {QStringLiteral("id"), other.id},
        {QStringLiteral("sessionId"), other.sessionId},
        {QStringLiteral("role"), other.role},
        {QStringLiteral("label"), other.label},
        {QStringLiteral("state"), agentStateName(other.state)},
        {QStringLiteral("error"), other.error},
        {QStringLiteral("summary"), summary},
        {QStringLiteral("partial"), other.partial},
        {QStringLiteral("workspace"), other.workspace},
        {QStringLiteral("workspaceMode"), workspaceModeName(other.workspaceMode)},
        {QStringLiteral("branch"), other.branch},
        {QStringLiteral("baseCommit"), other.baseCommit},
        {QStringLiteral("diffStat"), other.diffStat},
        {QStringLiteral("inputTokens"), double(other.usage.input)},
        {QStringLiteral("outputTokens"), double(other.usage.output)}});
  }
  QJsonObject swarm{{QStringLiteral("swarmId"), record.swarmId},
                    {QStringLiteral("updatedAt"), double(nowMs())},
                    {QStringLiteral("agents"), agents}};
  QSaveFile summaryFile(QDir(directory).filePath(QStringLiteral("swarm.json")));
  if (summaryFile.open(QIODevice::WriteOnly)) {
    summaryFile.write(QJsonDocument(swarm).toJson(QJsonDocument::Indented));
    summaryFile.commit();
  }
}

void SwarmManager::emitFinished(const AgentResult &result)
{
  emit agentFinished(result);
}

} // namespace lazycoder
