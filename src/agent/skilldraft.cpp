#include "agent/skilldraft.h"

#include "agent/chatclient.h"
#include "agent/skills.h"
#include "core/paths.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <memory>

namespace lazycoder {

namespace {

constexpr int kMaxSkillBytes = 256 * 1024;

qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

QString uuid()
{
  return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QString collapsed(const QString &text, int maxChars = 240)
{
  const QString clean = text.simplified();
  return maxChars > 0 ? clean.left(maxChars) : clean;
}

QString stripCodeFences(QString text)
{
  text = text.trimmed();
  if (!text.startsWith(QStringLiteral("```"))) return text;
  const int firstNewline = text.indexOf(QLatin1Char('\n'));
  if (firstNewline < 0) return text;
  text = text.mid(firstNewline + 1);
  if (text.endsWith(QStringLiteral("```"))) {
    text.chop(3);
  } else {
    const int lastFence = text.lastIndexOf(QStringLiteral("```"));
    if (lastFence >= 0) text = text.left(lastFence);
  }
  return text.trimmed();
}

// ---------------------------------------------------------- path helpers
bool startsWithPath(const QString &path, const QString &root, bool *exact = nullptr)
{
  if (root.isEmpty()) return false;
  const QString cleanPath = QDir::cleanPath(path);
  const QString cleanRoot = QDir::cleanPath(root);
  const bool insensitive = false
#ifdef Q_OS_WIN
      || true
#endif
      ;
  const Qt::CaseSensitivity cs = insensitive ? Qt::CaseInsensitive : Qt::CaseSensitive;
  if (cleanPath.compare(cleanRoot, cs) == 0) {
    if (exact) *exact = true;
    return true;
  }
  const QString prefix = cleanRoot.endsWith(QLatin1Char('/')) ? cleanRoot : cleanRoot + QLatin1Char('/');
  if (cleanPath.startsWith(prefix, cs)) {
    if (exact) *exact = false;
    return true;
  }
  return false;
}

QString normalizedSkillPath(const QString &rawPath, const QString &workspaceRoot)
{
  QString path = rawPath.trimmed();
  if (path.isEmpty()) return {};
  const QString clean = QDir::cleanPath(path);
  if (!workspaceRoot.trimmed().isEmpty()) {
    bool exact = false;
    if (startsWithPath(clean, workspaceRoot, &exact)) {
      if (exact) return QStringLiteral("${workspace}");
      const QString rel = QDir(QDir::cleanPath(workspaceRoot)).relativeFilePath(clean);
      return QStringLiteral("${workspace}/") + rel;
    }
  }
  return sanitizeSkillBody(path, workspaceRoot);
}

QString toolInputValue(const QJsonObject &input)
{
  for (const char *key : {"command", "cmd", "url", "query", "path", "filePath", "file_path",
                          "file", "target", "pattern", "description", "title", "name"}) {
    const QString value = input.value(QLatin1String(key)).toString();
    if (!value.trimmed().isEmpty()) return value;
  }
  return {};
}

QString toolPathValue(const QJsonObject &input)
{
  for (const char *key : {"path", "filePath", "file_path", "file", "target"}) {
    const QString value = input.value(QLatin1String(key)).toString();
    if (!value.trimmed().isEmpty()) return value;
  }
  return {};
}

bool isWorkflowTool(const QString &name)
{
  static const QSet<QString> skip{
      QStringLiteral("skill"), QStringLiteral("memory_recall"),
      QStringLiteral("memory_save"), QStringLiteral("memory_forget"),
      QStringLiteral("update_todo"), QStringLiteral("update_goal"),
      QStringLiteral("todo_write"), QStringLiteral("question")};
  return !name.isEmpty() && !skip.contains(name.toLower());
}

QString normalizedStepToken(const QString &tool, const QString &command)
{
  const QString low = tool.toLower();
  if (low == QStringLiteral("run_command") || low == QStringLiteral("shell")
      || low == QStringLiteral("bash") || low == QStringLiteral("terminal")) {
    return QStringLiteral("run:") + normalizedCommand(command);
  }
  if (low == QStringLiteral("read_file") || low == QStringLiteral("read")
      || low == QStringLiteral("list_files") || low == QStringLiteral("list_directory")
      || low == QStringLiteral("list_dir") || low == QStringLiteral("list")
      || low == QStringLiteral("ls") || low == QStringLiteral("glob_files")
      || low == QStringLiteral("glob")) {
    return QStringLiteral("inspect");
  }
  if (low == QStringLiteral("grep") || low == QStringLiteral("search_files")
      || low == QStringLiteral("search")) {
    return QStringLiteral("search");
  }
  if (low == QStringLiteral("edit_file") || low == QStringLiteral("edit")
      || low == QStringLiteral("write_file") || low == QStringLiteral("write")
      || low == QStringLiteral("replace_file_content") || low == QStringLiteral("apply_patch")
      || low == QStringLiteral("multi_edit") || low == QStringLiteral("create_file")) {
    return QStringLiteral("edit");
  }
  if (low == QStringLiteral("delete_file") || low == QStringLiteral("delete")
      || low == QStringLiteral("remove") || low == QStringLiteral("remove_file")) {
    return QStringLiteral("delete");
  }
  if (low.startsWith(QStringLiteral("app_"))) {
    return low;
  }
  if (low.startsWith(QStringLiteral("preview_"))) {
    return low;
  }
  return low;
}

QString stepSummary(const QString &tool, const QString &command, const QString &target,
                    const QString &rawValue)
{
  const QString low = tool.toLower();
  if (low == QStringLiteral("run_command") || low == QStringLiteral("shell")
      || low == QStringLiteral("bash") || low == QStringLiteral("terminal")) {
    if (!command.trimmed().isEmpty())
      return QStringLiteral("Run `%1`").arg(collapsed(command, 160));
    return QStringLiteral("Run a command");
  }
  if (low == QStringLiteral("edit_file") || low == QStringLiteral("edit")
      || low == QStringLiteral("replace_file_content") || low == QStringLiteral("multi_edit")) {
    return target.isEmpty() ? QStringLiteral("Edit a file")
                            : QStringLiteral("Edit `%1`").arg(target);
  }
  if (low == QStringLiteral("write_file") || low == QStringLiteral("write")
      || low == QStringLiteral("create_file")) {
    return target.isEmpty() ? QStringLiteral("Write a file")
                            : QStringLiteral("Write `%1`").arg(target);
  }
  if (low == QStringLiteral("delete_file") || low == QStringLiteral("delete")
      || low == QStringLiteral("remove") || low == QStringLiteral("remove_file")) {
    return target.isEmpty() ? QStringLiteral("Delete a file")
                            : QStringLiteral("Delete `%1`").arg(target);
  }
  if (low == QStringLiteral("read_file") || low == QStringLiteral("read")) {
    return target.isEmpty() ? QStringLiteral("Read a file")
                            : QStringLiteral("Read `%1`").arg(target);
  }
  if (low == QStringLiteral("grep") || low == QStringLiteral("search_files")
      || low == QStringLiteral("search")) {
    const QString query = rawValue.trimmed();
    return query.isEmpty() ? QStringLiteral("Search the project")
                           : QStringLiteral("Search for `%1`").arg(collapsed(query, 100));
  }
  if (low == QStringLiteral("list_files") || low == QStringLiteral("list_directory")
      || low == QStringLiteral("list_dir") || low == QStringLiteral("list")
      || low == QStringLiteral("ls") || low == QStringLiteral("glob_files")
      || low == QStringLiteral("glob")) {
    return target.isEmpty() ? QStringLiteral("List project files")
                            : QStringLiteral("List `%1`").arg(target);
  }
  if (!rawValue.trimmed().isEmpty())
    return QStringLiteral("Use `%1` on `%2`").arg(tool, collapsed(rawValue, 120));
  return QStringLiteral("Use `%1`").arg(tool);
}

QStringList placeholdersIn(const QString &text)
{
  QStringList out;
  static const QRegularExpression placeholderRe(
      QStringLiteral("\\$\\{([A-Za-z_][A-Za-z0-9_]*)\\}"));
  auto it = placeholderRe.globalMatch(text);
  while (it.hasNext()) {
    const QRegularExpressionMatch match = it.next();
    const QString name = match.captured(1);
    if (!out.contains(name)) out.append(name);
  }
  return out;
}

// ---------------------------------------------------------- frontmatter
struct ParsedFrontmatter {
  bool present = false;
  QString name;
  QString description;
  int bodyStartLine = 0;
};

ParsedFrontmatter parseFrontmatter(const QString &body)
{
  ParsedFrontmatter out;
  const QStringList lines = body.split(QLatin1Char('\n'));
  if (lines.isEmpty() || lines.first().trimmed() != QStringLiteral("---")) return out;
  out.present = true;
  int index = 1;
  for (; index < lines.size(); ++index) {
    const QString line = lines.at(index).trimmed();
    if (line == QStringLiteral("---")) {
      ++index;
      break;
    }
    const int colon = line.indexOf(QLatin1Char(':'));
    if (colon <= 0) continue;
    const QString key = line.left(colon).trimmed().toLower();
    QString value = line.mid(colon + 1).trimmed();
    if (value.startsWith(QLatin1Char('>')) || value.startsWith(QLatin1Char('|'))) {
      const bool folded = value.startsWith(QLatin1Char('>'));
      QStringList block;
      int next = index + 1;
      while (next < lines.size()) {
        const QString nextRaw = lines.at(next);
        const QString nextTrim = nextRaw.trimmed();
        if (nextTrim == QStringLiteral("---")) break;
        const bool indented = !nextRaw.isEmpty()
            && (nextRaw.startsWith(QLatin1Char(' ')) || nextRaw.startsWith(QLatin1Char('\t')));
        if (!nextTrim.isEmpty() && !indented) break;
        block.append(nextTrim);
        ++next;
      }
      while (!block.isEmpty() && block.last().isEmpty()) block.removeLast();
      value = folded ? block.join(QLatin1Char(' ')) : block.join(QLatin1Char('\n'));
      index = next - 1;
    } else {
      if (value.size() >= 2) {
        const QChar first = value.front();
        const QChar last = value.back();
        if ((first == QLatin1Char('"') && last == QLatin1Char('"'))
            || (first == QLatin1Char('\'') && last == QLatin1Char('\''))) {
          value = value.mid(1, value.size() - 2);
          if (first == QLatin1Char('"')) {
            value.replace(QStringLiteral("\\n"), QStringLiteral("\n"));
            value.replace(QStringLiteral("\\\""), QStringLiteral("\""));
            value.replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
          }
        }
      }
    }
    if (key == QStringLiteral("name") && !value.trimmed().isEmpty()) out.name = value.trimmed();
    else if (key == QStringLiteral("description") && !value.trimmed().isEmpty())
      out.description = value.trimmed();
  }
  out.bodyStartLine = index;
  return out;
}

QString yamlScalar(QString value)
{
  value = collapsed(value, 1024);
  bool needsQuote = value.isEmpty();
  static const QRegularExpression special(QStringLiteral("[:#\\[\\]\\{\\},\"'&*!|>%@`]"));
  if (special.match(value).hasMatch() || value.startsWith(QLatin1Char('-'))
      || value.startsWith(QLatin1Char('?'))) {
    needsQuote = true;
  }
  if (!needsQuote) return value;
  value.replace(QStringLiteral("\\"), QStringLiteral("\\\\"));
  value.replace(QStringLiteral("\""), QStringLiteral("\\\""));
  return QStringLiteral("\"") + value + QStringLiteral("\"");
}

void appendListSection(QStringList *lines, const QString &heading, const QStringList &items,
                       bool numbered)
{
  lines->append(QString());
  lines->append(QStringLiteral("## ") + heading);
  lines->append(QString());
  if (items.isEmpty()) {
    lines->append(QStringLiteral("- None."));
    return;
  }
  for (int i = 0; i < items.size(); ++i) {
    const QString item = items.at(i).trimmed();
    if (numbered) lines->append(QStringLiteral("%1. %2").arg(i + 1).arg(item));
    else lines->append(QStringLiteral("- ") + item);
  }
}

QString composeSkillBody(const QString &name, const QString &title, const QString &description,
                         const QStringList &steps, const QStringList &checks,
                         const QStringList &parameters)
{
  QStringList lines;
  lines << QStringLiteral("---")
        << QStringLiteral("name: ") + name
        << QStringLiteral("description: ") + yamlScalar(description)
        << QStringLiteral("---")
        << QString()
        << QStringLiteral("# ") + (title.trimmed().isEmpty() ? name : title.trimmed());
  appendListSection(&lines, QStringLiteral("Steps"), steps, true);
  appendListSection(&lines, QStringLiteral("Checks"), checks, false);
  appendListSection(&lines, QStringLiteral("Parameters"), parameters, false);
  lines << QString();
  return lines.join(QLatin1Char('\n'));
}

QStringList linesOfSection(const QString &body, const QString &heading)
{
  QStringList out;
  const QStringList lines = body.split(QLatin1Char('\n'));
  bool inSection = false;
  const QString target = QStringLiteral("## ") + heading;
  for (const QString &raw : lines) {
    const QString line = raw.trimmed();
    if (line.startsWith(QStringLiteral("## "))) {
      inSection = line.compare(target, Qt::CaseInsensitive) == 0;
      continue;
    }
    if (!inSection || line.isEmpty()) continue;
    QString item = line;
    static const QRegularExpression itemPrefix(QStringLiteral("^(?:\\d+[.)]|[-*+])\\s+"));
    item.remove(itemPrefix);
    if (!item.trimmed().isEmpty()) out.append(item.trimmed());
  }
  return out;
}

// ------------------------------------------------------------- secrets / paths
QString redactMatches(const QString &text, const QRegularExpression &re,
                      const std::function<QString(const QRegularExpressionMatch &)> &replacement)
{
  QString out;
  out.reserve(text.size());
  int last = 0;
  auto it = re.globalMatch(text);
  while (it.hasNext()) {
    const QRegularExpressionMatch match = it.next();
    if (match.capturedStart() < last) continue;
    out += text.mid(last, match.capturedStart() - last);
    out += replacement(match);
    last = match.capturedEnd();
  }
  out += text.mid(last);
  return out;
}

const QVector<QRegularExpression> &secretPatterns()
{
  static const QVector<QRegularExpression> patterns{
      QRegularExpression(QStringLiteral("-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----[\\s\\S]*?-----END [A-Z0-9 ]*PRIVATE KEY-----")),
      QRegularExpression(QStringLiteral("\\bsk-(?:ant-|proj-)?[A-Za-z0-9_-]{16,}")),
      QRegularExpression(QStringLiteral("\\bAIza[0-9A-Za-z_-]{35}\\b")),
      QRegularExpression(QStringLiteral("\\bAKIA[0-9A-Z]{16}\\b")),
      QRegularExpression(QStringLiteral("\\b(?:ghp|gho|ghu|ghs|ghr)_[A-Za-z0-9]{20,}\\b")),
      QRegularExpression(QStringLiteral("\\bgithub_pat_[A-Za-z0-9_]{20,}\\b")),
      QRegularExpression(QStringLiteral("\\bxox[baprs]-[A-Za-z0-9-]{10,}\\b")),
      QRegularExpression(QStringLiteral("(?i)\\bBearer\\s+[A-Za-z0-9._~+/-]{12,}=*")),
      QRegularExpression(QStringLiteral("(?i)\\b(?:api[_-]?key|apikey|secret|token|password|passwd|pwd|access[_-]?key|client[_-]?secret)\\b\\s*[:=]\\s*[\"']?[A-Za-z0-9_./+=-]{8,}[\"']?"))};
  return patterns;
}

QRegularExpression oneOffPathPattern()
{
  return QRegularExpression(QStringLiteral(
      "(?<![A-Za-z0-9_])(?:/(?:home|Users)/[A-Za-z0-9._-]+|/tmp/[^\\s\"'`<>()\\[\\],;]+|"
      "/private/tmp/[^\\s\"'`<>()\\[\\],;]+|/var/folders/[^\\s\"'`<>()\\[\\],;]+|"
      "[A-Za-z]:[\\\\/]+Users[\\\\/]+[^\\\\/\\s\"'`<>]+)"));
}

QRegularExpression permissionBypassPattern()
{
  return QRegularExpression(QStringLiteral("(?i)--dangerously-skip-permissions|\\bbypassPermissions\\b"));
}

void replacePathPrefix(QString *text, const QString &rawRoot, const QString &placeholder)
{
  const QString root = QDir::cleanPath(rawRoot).trimmed();
  if (root.size() < 2) return;
  QStringList variants{root};
  const QString forward = root;
  const QString back = QString(forward).replace(QLatin1Char('/'), QLatin1Char('\\'));
  if (!variants.contains(back)) variants.append(back);
  for (const QString &variant : variants) {
    if (variant.size() < 2) continue;
    QRegularExpression re(QStringLiteral("(?<![A-Za-z0-9_])")
                          + QRegularExpression::escape(variant)
                          + QStringLiteral("(?![A-Za-z0-9_.-])"));
    QString out;
    out.reserve(text->size());
    int last = 0;
    auto it = re.globalMatch(*text);
    while (it.hasNext()) {
      const QRegularExpressionMatch match = it.next();
      if (match.capturedStart() < last) continue;
      out += text->mid(last, match.capturedStart() - last);
      out += placeholder;
      last = match.capturedEnd();
    }
    out += text->mid(last);
    *text = out;
  }
}

QString sanitizeNoWorkspace(const QString &input, const QString &workspaceRoot)
{
  QString text = input;
  const QString cleanRoot = workspaceRoot.trimmed().isEmpty()
      ? QString() : QDir::cleanPath(workspaceRoot);
  if (!cleanRoot.isEmpty()) replacePathPrefix(&text, cleanRoot, QStringLiteral("${workspace}"));
  const QString home = QDir::homePath();
  if (!home.isEmpty() && home != QStringLiteral("/")) {
    replacePathPrefix(&text, home, QStringLiteral("${HOME}"));
  }
  // Home/temp prefixes that did not match this machine's exact home.
  text = redactMatches(text, QRegularExpression(QStringLiteral(
      "(?<![A-Za-z0-9_])(?:/(?:home|Users)/[^/\\\\\\s\"'`<>]+|[A-Za-z]:[\\\\/]+Users[\\\\/]+[^\\\\/\\s\"'`<>]+)")),
      [](const QRegularExpressionMatch &) { return QStringLiteral("${HOME}"); });
  text = redactMatches(text, QRegularExpression(QStringLiteral(
      "(?<![A-Za-z0-9_])(?:(?:/private)?/tmp|/var/folders)(?:/[^\\s\"'`<>()\\[\\],;]+)+")),
      [](const QRegularExpressionMatch &) { return QStringLiteral("${TMPDIR}"); });
  text = redactMatches(text, QRegularExpression(QStringLiteral(
      "[A-Za-z]:[\\\\/]+Users[\\\\/]+[^\\\\/\\s\"'`<>]+[\\\\/]+AppData[\\\\/]+Local[\\\\/]+Temp[^\\s\"'`<>]*")),
      [](const QRegularExpressionMatch &) { return QStringLiteral("${TMPDIR}"); });

  // Secrets: specific token formats first, then key=value assignments.
  const QVector<QRegularExpression> &patterns = secretPatterns();
  for (int i = 0; i < patterns.size(); ++i) {
    const QRegularExpression &re = patterns.at(i);
    if (i == 7) { // Bearer
      text = redactMatches(text, re, [](const QRegularExpressionMatch &) {
        return QStringLiteral("Bearer ${SECRET}");
      });
    } else if (i == patterns.size() - 1) {
      text = redactMatches(text, re, [](const QRegularExpressionMatch &match) {
        const QString captured = match.captured(0);
        const int sep = captured.indexOf(QRegularExpression(QStringLiteral("[:=]")));
        if (sep <= 0) return QStringLiteral("${SECRET}");
        return captured.left(sep + 1) + QStringLiteral(" ${SECRET}");
      });
    } else {
      text = redactMatches(text, re, [](const QRegularExpressionMatch &) {
        return QStringLiteral("${SECRET}");
      });
    }
  }
  return text;
}

// --------------------------------------------------------------- JSON I/O
QJsonObject readJsonObject(const QString &path)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return {};
  return QJsonDocument::fromJson(file.readAll()).object();
}

bool writeJsonObject(const QString &path, const QJsonObject &object, QString *error = nullptr)
{
  QDir().mkpath(QFileInfo(path).absolutePath());
  QSaveFile out(path);
  if (!out.open(QIODevice::WriteOnly)) {
    if (error) *error = QStringLiteral("Could not write %1").arg(path);
    return false;
  }
  const QByteArray bytes = QJsonDocument(object).toJson(QJsonDocument::Indented);
  if (out.write(bytes) != bytes.size() || !out.commit()) {
    if (error) *error = QStringLiteral("Could not save %1").arg(path);
    return false;
  }
  return true;
}

QString historyPath() { return paths::userDataDir() + QStringLiteral("/skill-history.json"); }
QString usagePath() { return paths::userDataDir() + QStringLiteral("/skill-usage.json"); }
QString offersPath() { return paths::userDataDir() + QStringLiteral("/skill-offers.json"); }

QString scopeWorkspace(const QString &scope, const QString &workspaceRoot)
{
  return scope == QStringLiteral("project") && !workspaceRoot.trimmed().isEmpty()
      ? QDir::cleanPath(workspaceRoot) : QString();
}

QString historyKey(const QString &name, const QString &scope, const QString &workspaceRoot)
{
  const QString payload = scope + QLatin1Char('|') + scopeWorkspace(scope, workspaceRoot)
      + QLatin1Char('|') + skillSlug(name);
  return QString::fromLatin1(QCryptographicHash::hash(payload.toUtf8(), QCryptographicHash::Sha1).toHex());
}

QString usageKey(const QString &name, const QString &workspaceRoot)
{
  const QString root = workspaceRoot.trimmed().isEmpty()
      ? QStringLiteral("global") : QDir::cleanPath(workspaceRoot);
  return skillSlug(name).toLower() + QLatin1Char('|') + root;
}

QString skillRootFor(const QString &scope, const QString &workspaceRoot)
{
  if (scope == QStringLiteral("project")) {
    if (workspaceRoot.trimmed().isEmpty()) return {};
    return QDir(QDir::cleanPath(workspaceRoot)).filePath(QStringLiteral(".lazycoder/skills"));
  }
  if (scope == QStringLiteral("global"))
    return QDir(paths::userDataDir()).filePath(QStringLiteral("skills"));
  return {};
}

QString resolveSkillFolder(const QString &root, const QString &name)
{
  if (root.isEmpty() || name.trimmed().isEmpty()) return {};
  const QString exact = QDir(root).filePath(name);
  if (QFileInfo(exact).isDir()) return exact;
  const QString slug = skillSlug(name);
  if (QFileInfo(QDir(root).filePath(slug)).isDir()) return QDir(root).filePath(slug);
  return exact;
}

bool writeSkillBodyFile(const QString &folder, const QString &body, QString *error = nullptr)
{
  if (!QDir().mkpath(folder)) {
    if (error) *error = QStringLiteral("Could not create skill folder: %1").arg(folder);
    return false;
  }
  const QString path = QDir(folder).filePath(QStringLiteral("SKILL.md"));
  QSaveFile out(path);
  if (!out.open(QIODevice::WriteOnly)) {
    if (error) *error = QStringLiteral("Could not write %1").arg(path);
    return false;
  }
  const QByteArray bytes = body.toUtf8();
  if (out.write(bytes) != bytes.size() || !out.commit()) {
    if (error) *error = QStringLiteral("Could not save %1").arg(path);
    return false;
  }
  return true;
}

// ------------------------------------------------------------- deterministic draft
SkillDraft deterministicDraft(const Workflow &workflow, const QString &workspaceRoot,
                              const QString &nameHint, int occurrenceCount = 1)
{
  SkillDraft draft;
  QString title = workflow.title.trimmed();
  if (title.isEmpty()) title = collapsed(workflow.prompt, 72);
  QStringList toolLabels;
  for (const WorkflowStep &step : workflow.steps) {
    const QString tool = step.tool.toLower();
    if (!toolLabels.contains(tool)) toolLabels.append(tool);
  }
  if (title.isEmpty()) title = toolLabels.join(QStringLiteral(" → "));
  if (title.isEmpty()) title = QStringLiteral("Captured workflow");

  QString name = nameHint.trimmed().isEmpty() ? skillSlug(title) : skillSlug(nameHint);
  if (name.isEmpty() || name == QStringLiteral("skill")) {
    name = skillSlug(toolLabels.join(QLatin1Char('-')));
  }
  if (name.isEmpty()) name = QStringLiteral("captured-workflow");
  draft.name = name;
  draft.title = title;
  draft.sourceSignature = workflow.signature;

  QStringList steps;
  QStringList checks;
  QStringList parameters;
  QString allText;
  bool sawEdit = false;
  bool sawCommand = false;
  bool sawVerificationCommand = false;
  static const QRegularExpression verifyRe(
      QStringLiteral("(?i)\\b(?:test|tests|pytest|ctest|check|lint|build|compile|verify|typecheck|go test|cargo test|npm test|pnpm test|yarn test|gradle test|mvn test)\\b"));

  for (const WorkflowStep &step : workflow.steps) {
    steps.append(step.summary.isEmpty() ? stepSummary(step.tool, step.command, step.target, {})
                                        : step.summary);
    const QString low = step.tool.toLower();
    if (low.contains(QStringLiteral("edit")) || low.contains(QStringLiteral("write"))
        || low.contains(QStringLiteral("create")) || low.contains(QStringLiteral("patch"))) {
      sawEdit = true;
    }
    if (low == QStringLiteral("run_command") || low == QStringLiteral("shell")
        || low == QStringLiteral("bash") || low == QStringLiteral("terminal")) {
      sawCommand = true;
      if (verifyRe.match(step.command).hasMatch()) sawVerificationCommand = true;
    }
    allText += step.command + QLatin1Char('\n') + step.target + QLatin1Char('\n')
        + step.summary + QLatin1Char('\n');
    for (const QString &placeholder : placeholdersIn(allText)) {
      if (!parameters.contains(placeholder)) parameters.append(placeholder);
    }
  }
  if (parameters.isEmpty() && !workflow.steps.isEmpty()) {
    // A path step implies the project root even if no absolute path was captured.
    for (const WorkflowStep &step : workflow.steps) {
      if (!step.target.isEmpty() || !step.tool.toLower().contains(QStringLiteral("run"))) {
        parameters.append(QStringLiteral("workspace"));
        break;
      }
    }
  }

  checks << QStringLiteral("Confirm every step completes without errors.");
  if (sawEdit)
    checks << QStringLiteral("Review the changed files with `git diff` (or the diff viewer) before finishing.");
  if (sawVerificationCommand)
    checks << QStringLiteral("Verify the command output reports success.");
  else if (sawEdit || sawCommand)
    checks << QStringLiteral("Run the project's tests or verification command after the changes.");
  if (!sawEdit && !sawCommand)
    checks << QStringLiteral("Summarize what was inspected and any follow-up actions.");
  checks.removeDuplicates();

  QString description;
  const QString prompt = collapsed(workflow.prompt, 160);
  if (!prompt.isEmpty()) {
    description = QStringLiteral("Repeat the workflow for: %1 (%2 steps captured%3).")
                      .arg(prompt)
                      .arg(workflow.steps.size())
                      .arg(occurrenceCount > 1
                               ? QStringLiteral(", seen in %1 sessions").arg(occurrenceCount)
                               : QString());
  } else {
    description = QStringLiteral("Run the captured %1-step workflow (%2%3).")
                      .arg(workflow.steps.size())
                      .arg(toolLabels.join(QStringLiteral(", ")))
                      .arg(occurrenceCount > 1
                               ? QStringLiteral(", seen in %1 sessions").arg(occurrenceCount)
                               : QString());
  }
  description = sanitizeSkillBody(description, workspaceRoot);
  title = sanitizeSkillBody(title, workspaceRoot);

  QStringList parameterLines;
  for (const QString &param : parameters) {
    if (param == QStringLiteral("workspace")) {
      parameterLines.append(QStringLiteral("`${workspace}`: Project root where the workflow runs."));
    } else if (param == QStringLiteral("HOME")) {
      parameterLines.append(QStringLiteral("`${HOME}`: The user's home directory."));
    } else if (param == QStringLiteral("TMPDIR")) {
      parameterLines.append(QStringLiteral("`${TMPDIR}`: A temporary directory for scratch files."));
    } else if (param == QStringLiteral("SECRET")) {
      parameterLines.append(QStringLiteral("`${SECRET}`: Read from the user's environment or secret prompt; never hard-code it."));
    } else {
      parameterLines.append(QStringLiteral("`${%1}`: Value captured from the workflow; ask the user if it is unclear.").arg(param));
    }
  }
  if (parameterLines.isEmpty())
    parameterLines.append(QStringLiteral("`${workspace}`: Project root where the workflow runs."));

  draft.steps = steps;
  draft.checks = checks;
  draft.parameters = parameterLines;
  draft.description = description;
  draft.body = sanitizeSkillBody(
      composeSkillBody(draft.name, title, description, steps, checks, parameterLines),
      workspaceRoot);
  return draft;
}

SkillDraft draftFromParsed(const SkillDraft &parsed, const Workflow &workflow,
                           const QString &workspaceRoot, int occurrenceCount)
{
  SkillDraft draft = parsed;
  const ParsedFrontmatter fm = parseFrontmatter(draft.body);
  if (!fm.name.isEmpty()) draft.name = fm.name;
  if (!fm.description.isEmpty()) draft.description = fm.description;
  if (draft.title.isEmpty()) draft.title = workflow.title.trimmed().isEmpty()
      ? collapsed(workflow.prompt, 72) : workflow.title.trimmed();
  if (draft.steps.isEmpty()) draft.steps = linesOfSection(draft.body, QStringLiteral("Steps"));
  if (draft.checks.isEmpty()) draft.checks = linesOfSection(draft.body, QStringLiteral("Checks"));
  if (draft.parameters.isEmpty()) draft.parameters = linesOfSection(draft.body, QStringLiteral("Parameters"));
  if (draft.parameters.isEmpty()) {
    draft.parameters << QStringLiteral("`${workspace}`: Project root where the workflow runs.");
  }
  draft.sourceSignature = workflow.signature;
  draft.body = sanitizeSkillBody(draft.body, workspaceRoot);
  Q_UNUSED(occurrenceCount);
  return draft;
}

// --------------------------------------------------------------- workflow build
Workflow makeWorkflow(const QString &sessionId, const QString &sessionTitle, const QString &prompt,
                      qint64 at, const QVector<WorkflowStep> &steps)
{
  Workflow workflow;
  workflow.sessionId = sessionId;
  workflow.sessionTitle = sessionTitle;
  workflow.prompt = prompt;
  workflow.at = at;
  workflow.steps = steps;
  QStringList tokens;
  for (const WorkflowStep &step : steps) {
    if (!step.normalized.isEmpty()) tokens.append(step.normalized);
  }
  workflow.signature = tokens.join(QLatin1Char('>'));
  QString title = collapsed(prompt, 72);
  if (title.startsWith(QStringLiteral("[Skill loaded:"))) {
    const int sep = prompt.indexOf(QStringLiteral("\n---\n"));
    if (sep > 0) title = collapsed(prompt.mid(sep + 5), 72);
  }
  workflow.title = title;
  return workflow;
}

QString sanitizePrompt(const QString &prompt)
{
  QString text = prompt.trimmed();
  if (text.startsWith(QStringLiteral("[Skill loaded:"))) {
    const int sep = text.indexOf(QStringLiteral("\n---\n"));
    if (sep > 0) text = text.mid(sep + 5).trimmed();
  }
  return text;
}

} // namespace

// =================================================================== workflows
QString normalizedCommand(const QString &command)
{
  QString text = command.trimmed();
  if (text.isEmpty()) return QStringLiteral("command");
  // First simple command before &&, ;, or |.
  const int cut = text.indexOf(QRegularExpression(QStringLiteral("&&|;|\\|")));
  if (cut > 0) {
    // Manual index of the first separator match.
    static const QRegularExpression sep(QStringLiteral("&&|;|\\|"));
    const QRegularExpressionMatch match = sep.match(text);
    if (match.hasMatch()) text = text.left(match.capturedStart());
  }
  text = collapsed(text, 240);
  QStringList tokens = text.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
  while (!tokens.isEmpty() && tokens.first().contains(QLatin1Char('='))
         && !tokens.first().startsWith(QLatin1Char('-'))) {
    tokens.removeFirst();
  }
  if (tokens.isEmpty()) return QStringLiteral("command");
  QString first = tokens.takeFirst();
  const int slash = qMax(first.lastIndexOf(QLatin1Char('/')), first.lastIndexOf(QLatin1Char('\\')));
  if (slash >= 0) first = first.mid(slash + 1);
  first = first.toLower();
  QString second;
  if (!tokens.isEmpty() && !tokens.first().startsWith(QLatin1Char('-'))) {
    second = tokens.first().toLower();
    static const QRegularExpression safeSecond(QStringLiteral("^[A-Za-z0-9_.:-]+$"));
    if (!safeSecond.match(second).hasMatch()) second.clear();
  }
  return second.isEmpty() ? first : first + QLatin1Char(' ') + second;
}

QVector<Workflow> workflowsFromSession(const Session &session, const QString &workspaceRoot)
{
  QVector<Workflow> workflows;
  const QString root = workspaceRoot.trimmed().isEmpty() ? session.workspace : workspaceRoot;
  QString prompt;
  qint64 startedAt = 0;
  QVector<WorkflowStep> steps;

  auto flush = [&]() {
    if (steps.size() >= 2) {
      workflows.append(makeWorkflow(session.id, session.title, prompt, startedAt, steps));
    }
    steps.clear();
    prompt.clear();
    startedAt = 0;
  };

  for (const Message &message : session.messages) {
    if (message.isUser()) {
      const QString text = message.content.trimmed();
      // A skill-injected user request starts a new turn: finish any previous
      // workflow and use the request after the injected header.
      if (text.startsWith(QStringLiteral("[Skill loaded:"))) {
        if (!steps.isEmpty()) flush();
        const QString clean = sanitizePrompt(text);
        if (!clean.isEmpty()) {
          prompt = clean;
          startedAt = message.createdAt;
        }
        continue;
      }
      // System notes (compaction) do not begin a new workflow.
      if (text.startsWith(QStringLiteral("[Conversation compacted"))) {
        if (steps.isEmpty() && prompt.isEmpty()) {
          prompt = sanitizePrompt(text);
          startedAt = message.createdAt;
        }
        continue;
      }
      if (!steps.isEmpty()) flush();
      if (!text.isEmpty()) {
        prompt = sanitizePrompt(text);
        startedAt = message.createdAt;
      }
      continue;
    }
    if (!message.isAssistant()) continue;
    bool addedAny = false;
    for (const ToolCall &call : message.toolCalls) {
      const bool done = call.status == QStringLiteral("done")
          || (call.status.isEmpty() && !call.output.trimmed().isEmpty());
      if (!done || !isWorkflowTool(call.name)) continue;
      WorkflowStep step;
      step.tool = call.name;
      const QString rawValue = toolInputValue(call.input);
      const QString rawPath = toolPathValue(call.input);
      const QString rawCommand = call.input.value(QStringLiteral("command")).toString();
      step.command = rawCommand.trimmed().isEmpty()
          ? QString() : sanitizeSkillBody(rawCommand.trimmed(), root);
      if (!rawPath.trimmed().isEmpty()) {
        step.target = normalizedSkillPath(rawPath, root);
      } else if (!rawValue.trimmed().isEmpty()) {
        step.target = sanitizeSkillBody(collapsed(rawValue, 160), root);
      }
      QString summary = stepSummary(call.name, step.command, step.target, sanitizeSkillBody(rawValue, root));
      step.summary = sanitizeSkillBody(summary, root);
      step.normalized = normalizedStepToken(call.name, step.command.isEmpty() ? rawCommand : step.command);
      if (step.normalized.isEmpty()) step.normalized = call.name.toLower();
      steps.append(step);
      addedAny = true;
    }
    if (addedAny && startedAt == 0) startedAt = message.createdAt;
  }
  flush();
  return workflows;
}

Workflow workflowFromSession(const Session &session, const QString &workspaceRoot)
{
  Workflow best;
  const QVector<Workflow> workflows = workflowsFromSession(session, workspaceRoot);
  for (const Workflow &workflow : workflows) {
    if (best.steps.isEmpty() || workflow.steps.size() > best.steps.size()
        || (workflow.steps.size() == best.steps.size() && workflow.at > best.at)) {
      best = workflow;
    }
  }
  return best;
}

double workflowSimilarity(const Workflow &a, const Workflow &b)
{
  const QStringList aTokens = a.signature.split(QLatin1Char('>'), Qt::SkipEmptyParts);
  const QStringList bTokens = b.signature.split(QLatin1Char('>'), Qt::SkipEmptyParts);
  if (aTokens.isEmpty() || bTokens.isEmpty()) return 0.0;
  const int n = aTokens.size();
  const int m = bTokens.size();
  QVector<int> prev(m + 1, 0), cur(m + 1, 0);
  for (int i = 1; i <= n; ++i) {
    for (int j = 1; j <= m; ++j) {
      if (aTokens.at(i - 1) == bTokens.at(j - 1)) cur[j] = prev[j - 1] + 1;
      else cur[j] = qMax(prev[j], cur[j - 1]);
    }
    std::swap(prev, cur);
    std::fill(cur.begin(), cur.end(), 0);
  }
  const int lcs = prev[m];
  return double(lcs) / double(qMax(n, m));
}

QVector<RoutineCandidate> detectRoutines(const QVector<Session> &sessions,
                                         const QString &workspaceRoot, int minSessions,
                                         double minSimilarity)
{
  struct Cluster {
    Workflow representative;
    QVector<Workflow> workflows;
    QStringList sessionIds;
    QSet<QString> seenSessions;
  };
  QVector<Cluster> clusters;
  for (const Session &session : sessions) {
    const QVector<Workflow> workflows = workflowsFromSession(session, workspaceRoot);
    for (const Workflow &workflow : workflows) {
      if (workflow.steps.size() < 2) continue;
      int bestIndex = -1;
      double bestScore = 0.0;
      for (int i = 0; i < clusters.size(); ++i) {
        const double score = workflowSimilarity(clusters.at(i).representative, workflow);
        if (score >= minSimilarity && score > bestScore) {
          bestScore = score;
          bestIndex = i;
        }
      }
      if (bestIndex < 0) {
        Cluster cluster;
        cluster.representative = workflow;
        cluster.workflows.append(workflow);
        cluster.sessionIds.append(session.id);
        cluster.seenSessions.insert(session.id);
        clusters.append(cluster);
      } else {
        Cluster &cluster = clusters[bestIndex];
        cluster.workflows.append(workflow);
        if (!cluster.seenSessions.contains(session.id)) {
          cluster.seenSessions.insert(session.id);
          cluster.sessionIds.append(session.id);
        }
        if (workflow.steps.size() > cluster.representative.steps.size())
          cluster.representative = workflow;
      }
    }
  }

  QVector<RoutineCandidate> candidates;
  for (const Cluster &cluster : clusters) {
    if (cluster.sessionIds.size() < minSessions) continue;
    RoutineCandidate candidate;
    candidate.signature = cluster.representative.signature;
    candidate.title = cluster.representative.title.isEmpty()
        ? QStringLiteral("Repeated workflow") : cluster.representative.title;
    candidate.description = QStringLiteral("%1-step workflow seen in %2 sessions")
                                .arg(cluster.representative.steps.size())
                                .arg(cluster.sessionIds.size());
    candidate.sessionIds = cluster.sessionIds;
    candidate.workflows = cluster.workflows;
    candidate.stepCount = cluster.representative.steps.size();
    QStringList tools;
    for (const WorkflowStep &step : cluster.representative.steps) {
      if (!tools.contains(step.tool)) tools.append(step.tool);
    }
    candidate.tools = tools;
    candidates.append(candidate);
  }
  std::sort(candidates.begin(), candidates.end(), [](const RoutineCandidate &a,
                                                     const RoutineCandidate &b) {
    if (a.sessionIds.size() != b.sessionIds.size())
      return a.sessionIds.size() > b.sessionIds.size();
    if (a.stepCount != b.stepCount) return a.stepCount > b.stepCount;
    return a.signature < b.signature;
  });
  return candidates;
}

bool isMakeSkillRequest(const QString &text)
{
  static const QRegularExpression re(QStringLiteral(
      "^\\s*(?:please\\s+|can you\\s+|could you\\s+)?(?:make|create|save|turn)\\s+(?:a\\s+|this\\s+)?"
      "(?:reusable\\s+)?skill\\s+(?:from|for|out of)\\s+(?:this\\s+)?(?:chat|conversation|session|task)\\b"),
      QRegularExpression::CaseInsensitiveOption);
  return re.match(text.trimmed()).hasMatch();
}

// ===================================================================== drafts
QString skillSlug(const QString &name)
{
  QString slug = name.trimmed().toLower();
  slug.replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("-"));
  while (slug.contains(QStringLiteral("--"))) slug.replace(QStringLiteral("--"), QStringLiteral("-"));
  while (slug.startsWith(QLatin1Char('-'))) slug.remove(0, 1);
  while (slug.endsWith(QLatin1Char('-'))) slug.chop(1);
  if (slug.size() > 64) {
    slug = slug.left(64);
    while (slug.endsWith(QLatin1Char('-'))) slug.chop(1);
  }
  if (slug.isEmpty()) slug = QStringLiteral("skill");
  return slug;
}

QString sanitizeSkillBody(const QString &body, const QString &workspaceRoot)
{
  return sanitizeNoWorkspace(body, workspaceRoot);
}

SkillLint lintSkillBody(const QString &body, const QString &workspaceRoot)
{
  SkillLint lint;
  if (body.trimmed().isEmpty()) {
    lint.errors << QStringLiteral("The skill draft is empty.");
    return lint;
  }
  if (body.size() > kMaxSkillBytes) {
    lint.errors << QStringLiteral("The skill draft is too large (limit %1 characters).")
                       .arg(kMaxSkillBytes);
  }
  const ParsedFrontmatter fm = parseFrontmatter(body);
  if (!fm.present) {
    lint.errors << QStringLiteral("SKILL.md must start with YAML frontmatter (--- name/description ---).");
  } else {
    if (fm.name.isEmpty()) {
      lint.errors << QStringLiteral("Frontmatter is missing a name.");
    } else if (!QRegularExpression(QStringLiteral("^[a-z0-9][a-z0-9-]{0,63}$")).match(fm.name).hasMatch()
               || fm.name.endsWith(QLatin1Char('-'))) {
      lint.errors << QStringLiteral("Skill name must be lowercase letters, digits and hyphens (max 64).");
    }
    if (fm.description.isEmpty()) {
      lint.errors << QStringLiteral("Frontmatter is missing a description.");
    } else if (fm.description.size() > 1024) {
      lint.warnings << QStringLiteral("Description is longer than 1024 characters; keep it concise.");
    }
  }

  const QStringList lines = body.split(QLatin1Char('\n'));
  for (const QRegularExpression &re : secretPatterns()) {
    auto it = re.globalMatch(body);
    while (it.hasNext()) {
      const QRegularExpressionMatch match = it.next();
      const int line = body.left(match.capturedStart()).count(QLatin1Char('\n')) + 1;
      lint.errors << QStringLiteral("Possible secret or credential on line %1 — remove it before saving.")
                         .arg(line);
      break;
    }
  }
  {
    const QRegularExpression pathRe = oneOffPathPattern();
    auto it = pathRe.globalMatch(body);
    while (it.hasNext()) {
      const QRegularExpressionMatch match = it.next();
      const int line = body.left(match.capturedStart()).count(QLatin1Char('\n')) + 1;
      lint.errors << QStringLiteral("One-off absolute path on line %1 — use ${workspace}, ${HOME} or ${TMPDIR}.")
                         .arg(line);
      break;
    }
  }
  const QString cleanRoot = workspaceRoot.trimmed().isEmpty()
      ? QString() : QDir::cleanPath(workspaceRoot);
  if (!cleanRoot.isEmpty() && cleanRoot.size() > 2 && body.contains(cleanRoot)) {
    int line = 1;
    for (int i = 0; i < lines.size(); ++i) {
      if (lines.at(i).contains(cleanRoot)) { line = i + 1; break; }
    }
    lint.errors << QStringLiteral("One-off project path on line %1 — use ${workspace} instead.").arg(line);
  }
  {
    auto it = permissionBypassPattern().globalMatch(body);
    if (it.hasNext()) {
      const int line = body.left(it.next().capturedStart()).count(QLatin1Char('\n')) + 1;
      lint.errors << QStringLiteral("Permission bypass flag on line %1 — skills must use normal permission prompts.")
                         .arg(line);
    }
  }
  if (!body.contains(QStringLiteral("## Steps")))
    lint.warnings << QStringLiteral("Add a ## Steps section describing the workflow.");
  if (!body.contains(QStringLiteral("## Checks")))
    lint.warnings << QStringLiteral("Add a ## Checks section describing how to verify success.");
  if (!body.contains(QStringLiteral("## Parameters")))
    lint.warnings << QStringLiteral("Add a ## Parameters section describing reusable inputs.");
  return lint;
}

QString buildSkillDraftPrompt(const Workflow &workflow, const QString &workspaceRoot)
{
  QString prompt;
  prompt += QStringLiteral(
      "Draft a reusable Agent Skill (SKILL.md) in skill-creator format from a completed workflow.\n"
      "Return ONLY the complete SKILL.md file, no code fence, no commentary.\n"
      "Format requirements:\n"
      "- Start with YAML frontmatter containing name (lowercase letters, digits, hyphens; max 64) "
      "and description (one sentence about when to use it).\n"
      "- Body must have imperative Markdown sections: ## Steps (numbered), ## Checks, ## Parameters.\n"
      "- Replace machine-specific absolute paths with ${workspace}, ${HOME}, or ${TMPDIR}.\n"
      "- Never include secrets, credentials, tokens, passwords, API keys, or one-off paths.\n"
      "- Never include permission-bypass flags; commands and scripts use normal permission prompts.\n"
      "- Keep it concise and executable.\n\n");
  prompt += QStringLiteral("Workflow title: %1\n").arg(workflow.title);
  prompt += QStringLiteral("User request: %1\n").arg(collapsed(workflow.prompt, 500));
  if (!workspaceRoot.trimmed().isEmpty())
    prompt += QStringLiteral("Workspace root (replace with ${workspace}): %1\n").arg(workspaceRoot);
  prompt += QStringLiteral("Steps:\n");
  int index = 1;
  for (const WorkflowStep &step : workflow.steps) {
    prompt += QStringLiteral("%1. %2 [tool: %3]").arg(index++).arg(step.summary, step.tool);
    if (!step.command.isEmpty()) prompt += QStringLiteral(" [command: %1]").arg(step.command);
    if (!step.target.isEmpty()) prompt += QStringLiteral(" [target: %1]").arg(step.target);
    prompt += QLatin1Char('\n');
  }
  return prompt;
}

bool parseSkillDraftResponse(const QString &rawResponse, SkillDraft *draft, QString *error)
{
  if (!draft) return false;
  QString response = stripCodeFences(rawResponse);
  if (response.isEmpty()) {
    if (error) *error = QStringLiteral("The model returned an empty draft.");
    return false;
  }
  SkillDraft parsed;
  if (response.startsWith(QLatin1Char('{'))) {
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(response.toUtf8(), &parseError);
    if (parseError.error == QJsonParseError::NoError && doc.isObject()) {
      const QJsonObject obj = doc.object();
      const ParsedFrontmatter fm = parseFrontmatter(obj.value(QStringLiteral("body")).toString());
      parsed.name = obj.value(QStringLiteral("name")).toString(fm.name).trimmed();
      parsed.description = obj.value(QStringLiteral("description")).toString(fm.description).trimmed();
      parsed.title = obj.value(QStringLiteral("title")).toString().trimmed();
      auto readList = [&obj](const char *key) {
        QStringList out;
        const QJsonValue value = obj.value(QLatin1String(key));
        if (value.isArray()) {
          for (const QJsonValue &entry : value.toArray()) {
            const QString text = entry.toString().trimmed();
            if (!text.isEmpty()) out.append(text);
          }
        } else if (value.isString()) {
          for (const QString &line : value.toString().split(QLatin1Char('\n'))) {
            const QString text = line.trimmed();
            if (!text.isEmpty()) out.append(text);
          }
        }
        return out;
      };
      parsed.steps = readList("steps");
      parsed.checks = readList("checks");
      parsed.parameters = readList("parameters");
      parsed.body = obj.value(QStringLiteral("body")).toString().trimmed();
      if (parsed.body.isEmpty()) {
        if (parsed.name.isEmpty() || parsed.description.isEmpty()) {
          if (error) *error = QStringLiteral("The model draft is missing a name or description.");
          return false;
        }
        if (parsed.title.isEmpty()) parsed.title = parsed.name;
        if (parsed.parameters.isEmpty())
          parsed.parameters << QStringLiteral("`${workspace}`: Project root where the workflow runs.");
        parsed.body = composeSkillBody(skillSlug(parsed.name), parsed.title, parsed.description,
                                       parsed.steps, parsed.checks, parsed.parameters);
      }
      parsed.fromModel = true;
      *draft = parsed;
      return true;
    }
  }
  const ParsedFrontmatter fm = parseFrontmatter(response);
  if (!fm.present || fm.name.isEmpty() || fm.description.isEmpty()) {
    if (error) *error = QStringLiteral("The model draft is missing YAML frontmatter (name and description).");
    return false;
  }
  parsed.body = response.trimmed();
  parsed.name = fm.name;
  parsed.description = fm.description;
  parsed.steps = linesOfSection(parsed.body, QStringLiteral("Steps"));
  parsed.checks = linesOfSection(parsed.body, QStringLiteral("Checks"));
  parsed.parameters = linesOfSection(parsed.body, QStringLiteral("Parameters"));
  parsed.fromModel = true;
  *draft = parsed;
  return true;
}

SkillDraft draftSkillFromWorkflow(const Workflow &workflow, const QString &workspaceRoot,
                                  const SkillModelFn &model, const QString &nameHint)
{
  SkillDraft fallback = deterministicDraft(workflow, workspaceRoot, nameHint, 1);
  if (!model) return fallback;
  const QString prompt = buildSkillDraftPrompt(workflow, workspaceRoot);
  QString response;
  QString error;
  bool ok = false;
  try {
    ok = model(prompt, &response, &error);
  } catch (...) {
    ok = false;
    error = QStringLiteral("The model callback threw an exception.");
  }
  if (!ok) {
    fallback.modelError = error.trimmed().isEmpty()
        ? QStringLiteral("The model did not return a draft.") : error.trimmed();
    return fallback;
  }
  SkillDraft parsed;
  QString parseError;
  if (!parseSkillDraftResponse(response, &parsed, &parseError)) {
    fallback.modelError = parseError;
    return fallback;
  }
  SkillDraft draft = draftFromParsed(parsed, workflow, workspaceRoot, 1);
  draft.fromModel = true;
  const SkillLint lint = lintSkillBody(draft.body, workspaceRoot);
  if (!lint.ok()) {
    fallback.modelError = QStringLiteral("The model draft did not pass safety checks: %1")
                              .arg(lint.errors.join(QStringLiteral("; ")));
    return fallback;
  }
  return draft;
}

SkillDraft draftSkillFromRoutine(const RoutineCandidate &candidate, const QString &workspaceRoot,
                                 const SkillModelFn &model, const QString &nameHint)
{
  Workflow representative = candidate.workflows.isEmpty() ? Workflow() : candidate.workflows.first();
  for (const Workflow &workflow : candidate.workflows) {
    if (workflow.steps.size() > representative.steps.size()) representative = workflow;
  }
  const int sessions = candidate.sessionIds.size();
  SkillDraft fallback = deterministicDraft(representative, workspaceRoot, nameHint, sessions);
  SkillDraft draft;
  if (model) {
    draft = draftSkillFromWorkflow(representative, workspaceRoot, model, nameHint);
    if (draft.fromModel) {
      // Keep the multi-session provenance visible in the description.
      if (sessions > 1) {
        draft.description = QStringLiteral("%1 (seen in %2 sessions)").arg(draft.description).arg(sessions);
        const ParsedFrontmatter fm = parseFrontmatter(draft.body);
        if (!fm.description.isEmpty()) {
          QString body = draft.body;
          body.replace(QStringLiteral("description: ") + yamlScalar(fm.description),
                       QStringLiteral("description: ") + yamlScalar(draft.description));
          draft.body = sanitizeSkillBody(body, workspaceRoot);
        }
      }
    } else {
      draft = fallback;
      draft.modelError = fallback.modelError;
    }
  } else {
    draft = fallback;
  }
  draft.sourceSignature = candidate.signature;
  draft.sessionIds = candidate.sessionIds;
  return draft;
}

// ============================================================ async model client
SkillDraftClient::SkillDraftClient(QObject *parent) : QObject(parent) {}

SkillDraftClient::~SkillDraftClient() { abort(); }

void SkillDraftClient::abort()
{
  settled_ = true;
  if (timer_) {
    timer_->stop();
    timer_->deleteLater();
    timer_ = nullptr;
  }
  if (client_) {
    client_->disconnect(this);
    client_->abort();
    client_->deleteLater();
    client_ = nullptr;
  }
  done_ = nullptr;
}

void SkillDraftClient::request(const SkillModelEndpoint &endpoint, const Workflow &workflow,
                               const QString &workspaceRoot, const QString &nameHint,
                               const std::function<void(const SkillDraft &)> &done)
{
  abort();
  workflow_ = workflow;
  workspaceRoot_ = workspaceRoot;
  nameHint_ = nameHint;
  done_ = done;
  settled_ = false;

  auto fallback = [this](const QString &error) {
    if (settled_) return;
    settled_ = true;
    if (timer_) {
      timer_->stop();
      timer_->deleteLater();
      timer_ = nullptr;
    }
    if (client_) {
      client_->disconnect(this);
      client_->abort();
      client_->deleteLater();
      client_ = nullptr;
    }
    SkillDraft draft = deterministicDraft(workflow_, workspaceRoot_, nameHint_, 1);
    draft.modelError = error;
    auto callback = done_;
    done_ = nullptr;
    if (callback) callback(draft);
  };

  if (endpoint.baseUrl.trimmed().isEmpty() || endpoint.model.trimmed().isEmpty()) {
    fallback(QStringLiteral("No model endpoint configured for drafting."));
    return;
  }

  auto *client = new ChatClient(this);
  client_ = client;
  client->configure(endpoint.baseUrl.trimmed(), endpoint.apiKey.trimmed(),
                    endpoint.model.trimmed(), 0.2, 2048);
  if (!endpoint.providerHint.trimmed().isEmpty())
    client->setProviderHint(endpoint.providerHint.trimmed());
  int timeoutMs = qEnvironmentVariableIntValue("LAZYCODER_SKILL_DRAFT_TIMEOUT_MS");
  if (timeoutMs <= 0) timeoutMs = 30000;
  client->setStallTimeout(timeoutMs);
  auto *timer = new QTimer(this);
  timer_ = timer;
  timer->setSingleShot(true);
  timer->setInterval(timeoutMs);

  auto response = std::make_shared<QString>();
  QObject::connect(client, &ChatClient::textDelta, this,
                   [response](const QString &, const QString &delta) {
                     if (response->size() < 512 * 1024) *response += delta;
                   });
  QObject::connect(client, &ChatClient::finished, this,
                   [this, response](const QString &, const QString &) {
                     if (settled_) return;
                     SkillDraft parsed;
                     QString parseError;
                     if (!parseSkillDraftResponse(*response, &parsed, &parseError)) {
                       // Inline fallback without re-entering abort via callbacks.
                       const QString error = parseError;
                       settled_ = true;
                       if (timer_) { timer_->stop(); timer_->deleteLater(); timer_ = nullptr; }
                       if (client_) {
                         client_->disconnect(this);
                         client_->deleteLater();
                         client_ = nullptr;
                       }
                       SkillDraft draft = deterministicDraft(workflow_, workspaceRoot_, nameHint_, 1);
                       draft.modelError = error;
                       auto callback = done_;
                       done_ = nullptr;
                       if (callback) callback(draft);
                       return;
                     }
                     SkillDraft draft = draftFromParsed(parsed, workflow_, workspaceRoot_, 1);
                     draft.fromModel = true;
                     const SkillLint lint = lintSkillBody(draft.body, workspaceRoot_);
                     if (!lint.ok()) {
                       settled_ = true;
                       if (timer_) { timer_->stop(); timer_->deleteLater(); timer_ = nullptr; }
                       if (client_) {
                         client_->disconnect(this);
                         client_->deleteLater();
                         client_ = nullptr;
                       }
                       SkillDraft fallbackDraft = deterministicDraft(workflow_, workspaceRoot_, nameHint_, 1);
                       fallbackDraft.modelError = QStringLiteral("The model draft did not pass safety checks.");
                       auto callback = done_;
                       done_ = nullptr;
                       if (callback) callback(fallbackDraft);
                       return;
                     }
                     settled_ = true;
                     if (timer_) { timer_->stop(); timer_->deleteLater(); timer_ = nullptr; }
                     if (client_) {
                       client_->disconnect(this);
                       client_->deleteLater();
                       client_ = nullptr;
                     }
                     auto callback = done_;
                     done_ = nullptr;
                     if (callback) callback(draft);
                   });
  QObject::connect(client, &ChatClient::failed, this,
                   [fallback](const QString &, const QString &message, bool) {
                     fallback(message.trimmed().isEmpty()
                                  ? QStringLiteral("Skill drafting request failed.")
                                  : message.trimmed());
                   });
  QObject::connect(client, &ChatClient::contextOverflow, this,
                   [fallback](const QString &, const QString &message) {
                     fallback(message.trimmed().isEmpty()
                                  ? QStringLiteral("Skill drafting context overflow.")
                                  : message.trimmed());
                   });
  QObject::connect(timer, &QTimer::timeout, this, [this, client, fallback]() {
    if (client) client->abort();
    fallback(QStringLiteral("Skill drafting request timed out."));
  });
  timer->start();
  const QString prompt = buildSkillDraftPrompt(workflow_, workspaceRoot_);
  client->start(QStringLiteral("skill-draft-") + uuid(),
                QVector<ChatTurnMessage>{ChatTurnMessage{QStringLiteral("user"), prompt, {}, {}, {}, {}}},
                {});
}

// ========================================================== install / versions
SkillInstallResult installSkillDraft(const QString &body, const QString &scope,
                                     const QString &workspaceRoot,
                                     const QStringList &disabledSkills, bool approved,
                                     const QString &note)
{
  SkillInstallResult result;
  result.scope = scope;
  if (!approved) {
    result.error = QStringLiteral("Installing or changing a skill requires explicit approval.");
    return result;
  }
  if (scope != QStringLiteral("global") && scope != QStringLiteral("project")) {
    result.error = QStringLiteral("Unknown skill scope: %1").arg(scope);
    return result;
  }
  if (scope == QStringLiteral("project") && workspaceRoot.trimmed().isEmpty()) {
    result.error = QStringLiteral("Open a project before saving a project skill.");
    return result;
  }
  const SkillLint lint = lintSkillBody(body, workspaceRoot);
  if (!lint.ok()) {
    result.error = lint.errors.join(QStringLiteral(" "));
    return result;
  }
  const ParsedFrontmatter fm = parseFrontmatter(body);
  if (fm.name.isEmpty()) {
    result.error = QStringLiteral("Frontmatter is missing a name.");
    return result;
  }
  result.name = fm.name;
  const QString root = skillRootFor(scope, workspaceRoot);
  if (root.isEmpty()) {
    result.error = QStringLiteral("No skill folder available for this scope.");
    return result;
  }
  const QString folder = QDir(root).filePath(fm.name);
  result.folder = folder;
  result.path = QDir(folder).filePath(QStringLiteral("SKILL.md"));

  // Bump the version history (seeding the existing file when upgrading a
  // skill that predates history).
  QJsonObject historyRoot = readJsonObject(historyPath());
  historyRoot[QStringLiteral("version")] = 1;
  QJsonObject skills = historyRoot.value(QStringLiteral("skills")).toObject();
  const QString key = historyKey(fm.name, scope, workspaceRoot);
  QJsonObject entry = skills.value(key).toObject();
  QJsonArray versions = entry.value(QStringLiteral("versions")).toArray();
  const QString oldBody = [&]() {
    QFile file(result.path);
    if (!file.open(QIODevice::ReadOnly)) return QString();
    return QString::fromUtf8(file.readAll());
  }();

  auto versionBody = [](const QJsonObject &v) { return v.value(QStringLiteral("body")).toString(); };
  int active = entry.value(QStringLiteral("active")).toInt(-1);
  if (versions.isEmpty()) {
    if (!oldBody.isEmpty() && oldBody != body) {
      versions.append(QJsonObject{{QStringLiteral("version"), 1},
                                  {QStringLiteral("body"), oldBody},
                                  {QStringLiteral("note"), QStringLiteral("Existing version")},
                                  {QStringLiteral("at"), QJsonValue(double(nowMs()))}});
    }
    active = versions.isEmpty() ? 0 : 1;
    if (versions.isEmpty()
        || versionBody(versions.last().toObject()) != body) {
      versions.append(QJsonObject{{QStringLiteral("version"), versions.size() + 1},
                                  {QStringLiteral("body"), body},
                                  {QStringLiteral("note"), note.trimmed().isEmpty()
                                       ? QStringLiteral("Installed") : note.trimmed()},
                                  {QStringLiteral("at"), QJsonValue(double(nowMs()))}});
      active = versions.size() - 1;
    }
  } else {
    if (active < 0 || active >= versions.size()) active = versions.size() - 1;
    const QString activeBody = versionBody(versions.at(active).toObject());
    if (activeBody != body) {
      versions.append(QJsonObject{{QStringLiteral("version"), versions.size() + 1},
                                  {QStringLiteral("body"), body},
                                  {QStringLiteral("note"), note.trimmed().isEmpty()
                                       ? QStringLiteral("Updated") : note.trimmed()},
                                  {QStringLiteral("at"), QJsonValue(double(nowMs()))}});
      active = versions.size() - 1;
    }
  }
  entry[QStringLiteral("name")] = fm.name;
  entry[QStringLiteral("scope")] = scope;
  entry[QStringLiteral("workspace")] = scopeWorkspace(scope, workspaceRoot);
  entry[QStringLiteral("active")] = active;
  entry[QStringLiteral("versions")] = versions;
  skills[key] = entry;
  historyRoot[QStringLiteral("skills")] = skills;

  QString error;
  if (!writeSkillBodyFile(folder, body, &error)) {
    result.error = error;
    return result;
  }
  // A new approved version restores a retired skill.
  QFile::remove(QDir(folder).filePath(QStringLiteral(".retired")));
  if (!writeJsonObject(historyPath(), historyRoot, &error)) {
    result.error = error;
    return result;
  }
  const QJsonObject activeVersion = versions.at(active).toObject();
  result.version = activeVersion.value(QStringLiteral("version")).toInt(active + 1);
  result.opencodePath = syncOpencodeSkillsDir(discoverSkills(workspaceRoot, disabledSkills));
  result.ok = true;
  return result;
}

QVector<SkillVersion> skillVersions(const QString &name, const QString &scope,
                                    const QString &workspaceRoot)
{
  const QJsonObject historyRoot = readJsonObject(historyPath());
  const QJsonObject skills = historyRoot.value(QStringLiteral("skills")).toObject();
  const QString key = historyKey(name, scope, workspaceRoot);
  const QJsonObject entry = skills.value(key).toObject();
  const QJsonArray versions = entry.value(QStringLiteral("versions")).toArray();
  const int active = entry.value(QStringLiteral("active")).toInt(-1);
  QVector<SkillVersion> out;
  for (int i = 0; i < versions.size(); ++i) {
    const QJsonObject obj = versions.at(i).toObject();
    SkillVersion version;
    version.version = obj.value(QStringLiteral("version")).toInt(i + 1);
    version.body = obj.value(QStringLiteral("body")).toString();
    version.note = obj.value(QStringLiteral("note")).toString();
    version.at = qint64(obj.value(QStringLiteral("at")).toDouble());
    version.active = i == active;
    out.append(version);
  }
  return out;
}

bool undoSkillVersion(const QString &name, const QString &scope, const QString &workspaceRoot,
                      const QStringList &disabledSkills, QString *error)
{
  QJsonObject historyRoot = readJsonObject(historyPath());
  QJsonObject skills = historyRoot.value(QStringLiteral("skills")).toObject();
  const QString key = historyKey(name, scope, workspaceRoot);
  if (!skills.contains(key)) {
    if (error) *error = QStringLiteral("No version history for this skill.");
    return false;
  }
  QJsonObject entry = skills.value(key).toObject();
  QJsonArray versions = entry.value(QStringLiteral("versions")).toArray();
  int active = entry.value(QStringLiteral("active")).toInt(-1);
  if (versions.size() < 2 || active <= 0) {
    if (error) *error = QStringLiteral("No previous version to undo to.");
    return false;
  }
  const int previous = active - 1;
  QJsonObject version = versions.at(previous).toObject();
  const QString body = version.value(QStringLiteral("body")).toString();
  const QString root = skillRootFor(scope, workspaceRoot);
  if (root.isEmpty()) {
    if (error) *error = QStringLiteral("Unknown skill scope.");
    return false;
  }
  const QString folder = resolveSkillFolder(root, name);
  if (!writeSkillBodyFile(folder, body, error)) return false;
  entry[QStringLiteral("active")] = previous;
  skills[key] = entry;
  historyRoot[QStringLiteral("skills")] = skills;
  if (!writeJsonObject(historyPath(), historyRoot, error)) return false;
  syncOpencodeSkillsDir(discoverSkills(workspaceRoot, disabledSkills));
  return true;
}

bool retireSkill(const QString &name, const QString &scope, const QString &workspaceRoot,
                 bool retire, const QStringList &disabledSkills, QString *error)
{
  const QString root = skillRootFor(scope, workspaceRoot);
  if (root.isEmpty()) {
    if (error) *error = QStringLiteral("Unknown skill scope.");
    return false;
  }
  const QString folder = resolveSkillFolder(root, name);
  if (!QFileInfo(folder).isDir()) {
    if (error) *error = QStringLiteral("Skill folder not found: %1").arg(folder);
    return false;
  }
  const QString marker = QDir(folder).filePath(QStringLiteral(".retired"));
  if (retire) {
    QFile file(marker);
    if (!file.open(QIODevice::WriteOnly)) {
      if (error) *error = QStringLiteral("Could not retire skill: %1").arg(folder);
      return false;
    }
    file.write(QByteArray::number(nowMs()));
    file.close();
  } else if (!QFile::remove(marker)) {
    if (error) *error = QStringLiteral("Could not restore skill: %1").arg(folder);
    return false;
  }
  syncOpencodeSkillsDir(discoverSkills(workspaceRoot, disabledSkills));
  return true;
}

// ============================================================ usage / offers
void recordSkillUse(const QString &name, const QString &workspaceRoot)
{
  if (name.trimmed().isEmpty()) return;
  QJsonObject root = readJsonObject(usagePath());
  root[QStringLiteral("version")] = 1;
  QJsonObject usage = root.value(QStringLiteral("usage")).toObject();
  const QString key = usageKey(name, workspaceRoot);
  QJsonObject entry = usage.value(key).toObject();
  entry[QStringLiteral("name")] = name.trimmed();
  entry[QStringLiteral("scope")] = workspaceRoot.trimmed().isEmpty()
      ? QStringLiteral("global") : QDir::cleanPath(workspaceRoot);
  entry[QStringLiteral("uses")] = entry.value(QStringLiteral("uses")).toInt(0) + 1;
  entry[QStringLiteral("lastUsedAt")] = QJsonValue(double(nowMs()));
  usage[key] = entry;
  root[QStringLiteral("usage")] = usage;
  writeJsonObject(usagePath(), root);
}

void recordSkillFailure(const QString &name, const QString &workspaceRoot)
{
  if (name.trimmed().isEmpty()) return;
  QJsonObject root = readJsonObject(usagePath());
  root[QStringLiteral("version")] = 1;
  QJsonObject usage = root.value(QStringLiteral("usage")).toObject();
  const QString key = usageKey(name, workspaceRoot);
  QJsonObject entry = usage.value(key).toObject();
  entry[QStringLiteral("name")] = name.trimmed();
  entry[QStringLiteral("scope")] = workspaceRoot.trimmed().isEmpty()
      ? QStringLiteral("global") : QDir::cleanPath(workspaceRoot);
  entry[QStringLiteral("failures")] = entry.value(QStringLiteral("failures")).toInt(0) + 1;
  entry[QStringLiteral("lastFailedAt")] = QJsonValue(double(nowMs()));
  usage[key] = entry;
  root[QStringLiteral("usage")] = usage;
  writeJsonObject(usagePath(), root);
}

SkillUsage skillUsage(const QString &name, const QString &workspaceRoot)
{
  const QJsonObject root = readJsonObject(usagePath());
  const QJsonObject usage = root.value(QStringLiteral("usage")).toObject();
  QJsonObject entry = usage.value(usageKey(name, workspaceRoot)).toObject();
  if (entry.isEmpty() && !workspaceRoot.trimmed().isEmpty())
    entry = usage.value(usageKey(name, QString())).toObject();
  SkillUsage out;
  out.name = entry.value(QStringLiteral("name")).toString(name);
  out.uses = entry.value(QStringLiteral("uses")).toInt(0);
  out.failures = entry.value(QStringLiteral("failures")).toInt(0);
  out.lastUsedAt = qint64(entry.value(QStringLiteral("lastUsedAt")).toDouble());
  out.lastFailedAt = qint64(entry.value(QStringLiteral("lastFailedAt")).toDouble());
  return out;
}

bool skillNeedsAttention(const SkillUsage &usage)
{
  if (usage.failures >= 2) return true;
  if (usage.uses >= 3 && usage.failures * 2 >= usage.uses) return true;
  return false;
}

QString skillAttentionOffer(const SkillUsage &usage)
{
  if (!skillNeedsAttention(usage)) return {};
  return QStringLiteral("Skill \"%1\" failed %2 of %3 uses — update or retire it.")
      .arg(usage.name)
      .arg(usage.failures)
      .arg(qMax(usage.uses, usage.failures));
}

bool routineHandled(const QString &signature)
{
  if (signature.trimmed().isEmpty()) return false;
  const QJsonObject root = readJsonObject(offersPath());
  const QJsonArray handled = root.value(QStringLiteral("handled")).toArray();
  for (const QJsonValue &value : handled) {
    if (value.toString() == signature) return true;
  }
  return false;
}

void markRoutineHandled(const QString &signature)
{
  if (signature.trimmed().isEmpty()) return;
  QJsonObject root = readJsonObject(offersPath());
  root[QStringLiteral("version")] = 1;
  QJsonArray handled = root.value(QStringLiteral("handled")).toArray();
  bool present = false;
  for (const QJsonValue &value : handled) {
    if (value.toString() == signature) { present = true; break; }
  }
  if (!present) handled.append(signature);
  while (handled.size() > 500) handled.removeFirst();
  root[QStringLiteral("handled")] = handled;
  writeJsonObject(offersPath(), root);
}

} // namespace lazycoder
