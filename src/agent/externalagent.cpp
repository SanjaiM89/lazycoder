#include "agent/externalagent.h"

#include <QDateTime>
#include <QPointer>

#include "agent/skillrequirements.h"
#include "core/tokens.h"

#include "core/logger.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QTimer>

#ifdef Q_OS_UNIX
#include <csignal>
#include <unistd.h>
#endif

namespace lazycoder {

namespace {

void killProcessGroup(QProcess *process, bool hard)
{
  if (!process || process->state() == QProcess::NotRunning) return;
#ifdef Q_OS_UNIX
  const qint64 pid = process->processId();
  if (pid > 1) {
    ::kill(-static_cast<pid_t>(pid), hard ? SIGKILL : SIGTERM);
    return;
  }
#endif
  if (hard) process->kill();
  else process->terminate();
}

QString firstText(const QJsonObject &object, const QStringList &keys)
{
  for (const QString &key : keys) {
    const QJsonValue value = object.value(key);
    if (value.isString() && !value.toString().trimmed().isEmpty()) return value.toString().trimmed();
  }
  return {};
}

// opencode.js openCodeErrorMessage: the CLI nests the provider message.
QString openCodeErrorMessage(const QJsonObject &event)
{
  const QJsonObject part = event.value(QStringLiteral("part")).toObject();
  const QJsonValue error = event.value(QStringLiteral("error"));
  if (error.isString() && !error.toString().trimmed().isEmpty()) return error.toString().trimmed().left(500);
  const QJsonObject errorObject = error.toObject();
  const QJsonValue dataValue = errorObject.value(QStringLiteral("data"));
  const QJsonObject data = dataValue.toObject();
  QStringList candidates;
  if (dataValue.isString()) candidates << dataValue.toString();
  candidates << data.value(QStringLiteral("message")).toString()
             << data.value(QStringLiteral("responseBody")).toString()
             << errorObject.value(QStringLiteral("message")).toString()
             << event.value(QStringLiteral("message")).toString()
             << part.value(QStringLiteral("message")).toString()
             << part.value(QStringLiteral("state")).toObject().value(QStringLiteral("error")).toString();
  for (const QString &candidate : candidates) {
    if (!candidate.trimmed().isEmpty()) return candidate.trimmed().left(500);
  }
  const QString name = firstText(errorObject, {QStringLiteral("name"), QStringLiteral("type")});
  if (!name.isEmpty()) {
    const int status = data.value(QStringLiteral("statusCode")).toInt(
        errorObject.value(QStringLiteral("statusCode")).toInt());
    return status > 0 ? QStringLiteral("%1 (HTTP %2)").arg(name).arg(status) : name;
  }
  return QStringLiteral("OpenCode reported an error without details");
}

// tokens.js normalizeUsage shape: cache/reasoning/cost only when present,
// total = total_tokens || input + output (cache tokens never inflate it).
QJsonObject usageFromCounts(qint64 input, qint64 output, qint64 reasoning, qint64 cacheRead,
                            qint64 cacheWrite, double cost, bool hasCost)
{
  QJsonObject raw{{QStringLiteral("input_tokens"), double(qMax<qint64>(0, input))},
                  {QStringLiteral("output_tokens"), double(qMax<qint64>(0, output))}};
  if (reasoning > 0) raw[QStringLiteral("reasoning_tokens")] = double(reasoning);
  if (cacheRead > 0) raw[QStringLiteral("cache_read_input_tokens")] = double(cacheRead);
  if (cacheWrite > 0) raw[QStringLiteral("cache_creation_input_tokens")] = double(cacheWrite);
  // Keep a reported zero: it means "free", while an absent cost means
  // "unknown" and must display as "—" rather than "$0.00".
  if (hasCost) raw[QStringLiteral("cost_usd")] = cost;
  return lazycoder::normalizeUsage(raw);
}

} // namespace

// opencode-normalize.js stripOpenCodeEnvelope: remove the XML wrapper and
// <system-reminder> tags from read/list tool output.
QString stripOpenCodeEnvelope(const QString &raw)
{
  QString text = raw;
  text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  static const QRegularExpression reminder(
      QStringLiteral("\\n?<system-reminder>[\\s\\S]*?</system-reminder>\\n?"),
      QRegularExpression::CaseInsensitiveOption);
  text.replace(reminder, QStringLiteral("\n"));
  text = text.trimmed();
  static const QRegularExpression envelope(
      QStringLiteral("^\\s*(?:<path>([\\s\\S]*?)</path>\\s*)?(?:<type>(?:file|directory)</type>\\s*)?"
                     "<(content|entries)>([\\s\\S]*?)(?:</\\2>([\\s\\S]*))?$"),
      QRegularExpression::CaseInsensitiveOption);
  const QRegularExpressionMatch match = envelope.match(text);
  if (match.hasMatch()) {
    static const QRegularExpression edgeNewlines(QStringLiteral("^\\n+|\\n+$"));
    const QString inner = match.captured(3).replace(edgeNewlines, QString());
    const QString trailing = match.captured(4).trimmed();
    return trailing.isEmpty() ? inner : inner + QLatin1Char('\n') + trailing;
  }
  return text;
}

QString toolOutputText(const QString &name, const QJsonValue &raw)
{
  QString text;
  if (raw.isString()) {
    text = raw.toString();
  } else if (raw.isObject()) {
    const QJsonObject obj = raw.toObject();
    if (obj.value(QStringLiteral("text")).isString()) text = obj.value(QStringLiteral("text")).toString();
    else if (obj.value(QStringLiteral("output")).isString()) text = obj.value(QStringLiteral("output")).toString();
    else if (obj.value(QStringLiteral("stdout")).isString() || obj.value(QStringLiteral("stderr")).isString()) {
      text = obj.value(QStringLiteral("stdout")).toString();
      const QString err = obj.value(QStringLiteral("stderr")).toString();
      if (!err.isEmpty()) text += (text.isEmpty() ? QString() : QStringLiteral("\n")) + err;
    } else {
      text = QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    }
  } else if (raw.isArray()) {
    text = QString::fromUtf8(QJsonDocument(raw.toArray()).toJson(QJsonDocument::Compact));
  } else if (!raw.isUndefined() && !raw.isNull()) {
    text = raw.toVariant().toString();
  }
  Q_UNUSED(name);
  return stripOpenCodeEnvelope(text).left(8000);
}

// opencode-normalize.js extractToolDiff (incl. ACP content diff entries).
QJsonObject extractToolDiffFor(const QString &name, const QJsonObject &input,
                               const QJsonObject &metadata, const QJsonValue &contentItems)
{
  if (contentItems.isArray()) {
    for (const QJsonValue &value : contentItems.toArray()) {
      const QJsonObject entry = value.toObject();
      if (entry.value(QStringLiteral("type")).toString() != QStringLiteral("diff")) continue;
      QString diffPath = entry.value(QStringLiteral("path")).toString();
      if (diffPath.isEmpty()) diffPath = input.value(QStringLiteral("filePath")).toString();
      if (diffPath.isEmpty()) diffPath = input.value(QStringLiteral("path")).toString();
      if (diffPath.isEmpty()) diffPath = input.value(QStringLiteral("file")).toString();
      if (diffPath.isEmpty()) diffPath = QStringLiteral("file");
      const QString before = entry.contains(QStringLiteral("oldText"))
          ? entry.value(QStringLiteral("oldText")).toString()
          : entry.value(QStringLiteral("oldString")).toString();
      const QString after = entry.contains(QStringLiteral("newText"))
          ? entry.value(QStringLiteral("newText")).toString()
          : entry.contains(QStringLiteral("newString"))
              ? entry.value(QStringLiteral("newString")).toString()
              : entry.value(QStringLiteral("content")).toString();
      if (before.isEmpty() && after.isEmpty()) continue;
      return QJsonObject{{QStringLiteral("path"), diffPath},
                         {QStringLiteral("created"), before.isEmpty()},
                         {QStringLiteral("before"), before.left(16000)},
                         {QStringLiteral("after"), after.left(16000)}};
    }
  }
  const QString lower = name.trimmed().toLower();
  QString path = input.value(QStringLiteral("filePath")).toString();
  if (path.isEmpty()) path = input.value(QStringLiteral("file_path")).toString();
  if (path.isEmpty()) path = input.value(QStringLiteral("path")).toString();
  if (path.isEmpty()) path = input.value(QStringLiteral("file")).toString();
  if (path.isEmpty()) path = metadata.value(QStringLiteral("path")).toString();
  if (path.isEmpty()) path = metadata.value(QStringLiteral("filePath")).toString();
  if (path.isEmpty()) path = metadata.value(QStringLiteral("file_path")).toString();
  const QJsonValue oldValue = input.contains(QStringLiteral("oldString"))
      ? input.value(QStringLiteral("oldString"))
      : input.contains(QStringLiteral("old_string")) ? input.value(QStringLiteral("old_string"))
                                                    : input.value(QStringLiteral("oldText"));
  const QJsonValue newValue = input.contains(QStringLiteral("newString"))
      ? input.value(QStringLiteral("newString"))
      : input.contains(QStringLiteral("new_string")) ? input.value(QStringLiteral("new_string"))
      : input.contains(QStringLiteral("content"))
            ? input.value(QStringLiteral("content"))
            : input.value(QStringLiteral("newText"));
  static const QSet<QString> editTools{QStringLiteral("edit"), QStringLiteral("edit_file"),
                                       QStringLiteral("write"), QStringLiteral("write_file"),
                                       QStringLiteral("write_to_file"),
                                       QStringLiteral("replace_file_content"),
                                       QStringLiteral("multi_replace_file_content"),
                                       QStringLiteral("multiedit"), QStringLiteral("patch"),
                                       QStringLiteral("apply_patch")};
  if (oldValue.isUndefined() && newValue.isUndefined()) return {};
  if (!editTools.contains(lower) && oldValue.isUndefined()) return {};
  const QString before = oldValue.toVariant().toString();
  const QString after = newValue.toVariant().toString();
  if (before.isEmpty() && after.isEmpty()) return {};
  QJsonObject diff;
  diff[QStringLiteral("path")] = path.isEmpty() ? QStringLiteral("file") : path;
  diff[QStringLiteral("created")] = oldValue.isUndefined() || before.isEmpty();
  diff[QStringLiteral("before")] = before.left(16000);
  diff[QStringLiteral("after")] = after.left(16000);
  return diff;
}

bool extractToolExitCodeFor(const QJsonObject &metadata, const QJsonValue &rawOutput, int *code)
{
  const QJsonObject rawObject = rawOutput.toObject();
  const QJsonObject rawMetadata = rawObject.value(QStringLiteral("metadata")).toObject();
  const QJsonValue candidates[] = {
      metadata.value(QStringLiteral("exit")),
      metadata.value(QStringLiteral("exitCode")),
      metadata.value(QStringLiteral("exit_code")),
      rawObject.value(QStringLiteral("exitCode")),
      rawObject.value(QStringLiteral("exit")),
      rawObject.value(QStringLiteral("exit_code")),
      rawMetadata.value(QStringLiteral("exit")),
      rawMetadata.value(QStringLiteral("exitCode")),
      rawMetadata.value(QStringLiteral("exit_code")),
  };
  for (const QJsonValue &value : candidates) {
    if (value.isDouble()) {
      *code = value.toInt();
      return true;
    }
  }
  return false;
}



namespace {

int trailingTagPrefixLength(const QString &text, const QString &tag)
{
  const QString lower = text.toLower();
  const int maxCheck = qMin(int(text.size()), int(tag.size()) - 1);
  for (int len = maxCheck; len >= 1; --len) {
    if (tag.startsWith(lower.mid(text.size() - len))) return len;
  }
  return 0;
}

} // namespace

QVector<QPair<bool, QString>> ThinkTagSplitter::push(const QString &chunk)
{
  static const QPair<QString, QString> tags[] = {
      {QStringLiteral("<think>"), QStringLiteral("</think>")},
      {QStringLiteral("<thought>"), QStringLiteral("</thought>")},
  };
  QVector<QPair<bool, QString>> out;
  const auto emitChunk = [&out](bool thinking, const QString &text) {
    if (text.isEmpty()) return;
    if (!out.isEmpty() && out.last().first == thinking) out.last().second += text;
    else out.append({thinking, text});
  };
  QString buf = pending + chunk;
  pending.clear();
  while (!buf.isEmpty()) {
    const QString lower = buf.toLower();
    if (!activeClose.isEmpty()) {
      const int closeIdx = int(lower.indexOf(activeClose));
      if (closeIdx >= 0) {
        emitChunk(true, buf.left(closeIdx));
        buf = buf.mid(closeIdx + activeClose.size());
        static const QRegularExpression leadNewlines(QStringLiteral("^\\n{1,2}"));
        buf.replace(leadNewlines, QString());
        activeClose.clear();
        continue;
      }
      const int hold = trailingTagPrefixLength(buf, activeClose);
      if (hold > 0) {
        emitChunk(true, buf.left(buf.size() - hold));
        pending = buf.mid(buf.size() - hold);
        break;
      }
      emitChunk(true, buf);
      break;
    }
    int bestIdx = -1;
    QString matchedOpen;
    QString matchedClose;
    for (const auto &tag : tags) {
      const int idx = int(lower.indexOf(tag.first));
      if (idx >= 0 && (bestIdx < 0 || idx < bestIdx)) {
        bestIdx = idx;
        matchedOpen = tag.first;
        matchedClose = tag.second;
      }
    }
    if (bestIdx >= 0) {
      emitChunk(false, buf.left(bestIdx));
      buf = buf.mid(bestIdx + matchedOpen.size());
      activeClose = matchedClose;
      continue;
    }
    int maxHold = 0;
    for (const auto &tag : tags) maxHold = qMax(maxHold, trailingTagPrefixLength(buf, tag.first));
    if (maxHold > 0) {
      emitChunk(false, buf.left(buf.size() - maxHold));
      pending = buf.mid(buf.size() - maxHold);
      break;
    }
    emitChunk(false, buf);
    break;
  }
  return out;
}

QVector<QPair<bool, QString>> ThinkTagSplitter::flush()
{
  QVector<QPair<bool, QString>> out;
  if (!pending.isEmpty()) {
    out.append({!activeClose.isEmpty(), pending});
    pending.clear();
  }
  activeClose.clear();
  return out;
}

void ExternalAgent::emitTextThroughSplitter(const QString &delta)
{
  for (const auto &piece : think_.push(delta)) {
    if (piece.first) emit reasoningDelta(piece.second);
    else emit textDelta(piece.second);
  }
}

void ExternalAgent::flushThinkSplitter()
{
  for (const auto &piece : think_.flush()) {
    if (piece.first) emit reasoningDelta(piece.second);
    else emit textDelta(piece.second);
  }
}

ExternalAgent::ExternalAgent(QObject *parent) : QObject(parent) {}

ExternalAgent::~ExternalAgent()
{
  if (process_) {
    process_->disconnect(this);
    killProcessGroup(process_, true);
    process_->waitForFinished(1000);
  }
}

ExternalAgent::Kind ExternalAgent::kindFromEngine(const QString &engine)
{
  if (engine == QStringLiteral("claude")) return Claude;
  if (engine == QStringLiteral("antigravity")) return Antigravity;
  return OpenCode;
}

QString ExternalAgent::engineId(Kind kind)
{
  switch (kind) {
  case Claude: return QStringLiteral("claude");
  case Antigravity: return QStringLiteral("antigravity");
  case OpenCode: break;
  }
  return QStringLiteral("opencode");
}

QString ExternalAgent::label(Kind kind)
{
  switch (kind) {
  case Claude: return QStringLiteral("Claude Code");
  case Antigravity: return QStringLiteral("Antigravity");
  case OpenCode: break;
  }
  return QStringLiteral("OpenCode");
}

QString ExternalAgent::resolveExecutable(Kind kind, const QString &explicitPath)
{
  QStringList candidates{explicitPath};
  const QString home = QDir::homePath();
  if (kind == Claude) {
    candidates << qEnvironmentVariable("CLAUDE_CODE_PATH")
               << home + QStringLiteral("/.local/bin/claude")
               << QStringLiteral("/usr/local/bin/claude") << QStringLiteral("/usr/bin/claude");
  } else if (kind == OpenCode) {
    candidates << qEnvironmentVariable("OPENCODE_BIN") << home + QStringLiteral("/.opencode/bin/opencode")
               << home + QStringLiteral("/.local/bin/opencode");
  } else {
    candidates << qEnvironmentVariable("AGY_BIN") << home + QStringLiteral("/.gemini/bin/agy")
               << home + QStringLiteral("/.local/bin/agy");
  }
  for (const QString &candidate : candidates) {
    if (candidate.isEmpty()) continue;
    const QFileInfo info(candidate);
    if (info.isFile() && info.isExecutable()) return info.absoluteFilePath();
  }
  return QStandardPaths::findExecutable(kind == Claude ? QStringLiteral("claude")
                                      : kind == OpenCode ? QStringLiteral("opencode")
                                                         : QStringLiteral("agy"));
}

void ExternalAgent::prepareOpenCodeEnvironment(QProcessEnvironment &env)
{
  for (const QString &key : {QStringLiteral("OPENCODE"), QStringLiteral("OPENCODE_SESSION_ID"),
                             QStringLiteral("OPENCODE_TERMINAL"), QStringLiteral("OPENCODE_DISABLE_FFF"),
                             QStringLiteral("AI_AGENT")}) {
    env.remove(key);
  }
  const QString home = QDir::homePath();
  env.insert(QStringLiteral("XDG_DATA_HOME"), home + QStringLiteral("/.local/share"));
  env.insert(QStringLiteral("XDG_CACHE_HOME"), home + QStringLiteral("/.cache"));
  env.insert(QStringLiteral("XDG_CONFIG_HOME"), home + QStringLiteral("/.config"));
  env.insert(QStringLiteral("XDG_STATE_HOME"), home + QStringLiteral("/.local/state"));
  // A failed sandbox bind for a non-existent dir leaves the parent read-only,
  // which prevents OpenCode from creating its own state on first run.
  for (const QString &dir : {home + QStringLiteral("/.local/share/opencode"),
                             home + QStringLiteral("/.cache/opencode"),
                             home + QStringLiteral("/.config/opencode"),
                             home + QStringLiteral("/.local/state/opencode")}) {
    QDir().mkpath(dir);
  }
}

namespace {

// Claude's --effort accepts low|medium|high|max; provider catalogs also use
// minimal/xhigh, which clamp onto the nearest accepted level. Unknown
// values are dropped rather than failing the turn.
QString claudeEffort(const QString &effort)
{
  if (effort == QStringLiteral("minimal")) return QStringLiteral("low");
  if (effort == QStringLiteral("xhigh")) return QStringLiteral("max");
  if (effort == QStringLiteral("low") || effort == QStringLiteral("medium")
      || effort == QStringLiteral("high") || effort == QStringLiteral("max")) {
    return effort;
  }
  return {};
}

// agy --effort accepts low|medium|high|xhigh|max.
QString antigravityEffort(const QString &effort)
{
  if (effort == QStringLiteral("minimal")) return QStringLiteral("low");
  if (effort == QStringLiteral("low") || effort == QStringLiteral("medium")
      || effort == QStringLiteral("high") || effort == QStringLiteral("xhigh")
      || effort == QStringLiteral("max")) {
    return effort;
  }
  return {};
}

} // namespace

QStringList ExternalAgent::argumentsFor(const Config &config)
{
  switch (config.kind) {
  case Claude: {
    QStringList args{QStringLiteral("-p"), QStringLiteral("--output-format"), QStringLiteral("stream-json"),
                     QStringLiteral("--verbose"), QStringLiteral("--include-partial-messages"),
                     QStringLiteral("--max-turns"), QStringLiteral("60"),
                     QStringLiteral("--permission-mode"),
                     config.autoApprove ? QStringLiteral("bypassPermissions") : QStringLiteral("default")};
    if (!config.model.isEmpty()) args << QStringLiteral("--model") << config.model;
    if (const QString effort = claudeEffort(config.effort); !effort.isEmpty()) {
      args << QStringLiteral("--effort") << effort;
    }
    if (!config.sessionId.isEmpty()) args << QStringLiteral("--resume") << config.sessionId;
    if (!config.disallowedTools.isEmpty()) {
      args << QStringLiteral("--disallowedTools") << config.disallowedTools.join(QLatin1Char(','));
    }
    if (config.subagents) {
      // Electron CLAUDE_SUBAGENTS (main.js), passed as the SDK agents option.
      static const QByteArray agentsJson = QByteArrayLiteral(
          "{\"explore\":{\"description\":\"Read-only codebase explorer. Use it to find files, trace symbols and understand structure before editing.\",\"prompt\":\"Explore the repository and report concise findings with file paths. Do not modify any file.\",\"tools\":[\"Read\",\"Glob\",\"Grep\"]},"
          "\"reviewer\":{\"description\":\"Reviews a change for correctness, regressions, security and style. Use it after editing.\",\"prompt\":\"Review the current working tree changes. Report concrete problems with file references and suggested fixes.\",\"tools\":[\"Read\",\"Glob\",\"Grep\"]}}");
      args << QStringLiteral("--agents") << QString::fromLatin1(agentsJson);
    }
    args << QStringLiteral("--append-system-prompt")
         << QStringLiteral(
                "You are running inside LazyCode, a desktop coding workspace. Keep responses concise and use the workspace tools. "
                "If the task carries a goal round, keep working on that objective in this same session, verify the result, and "
                "end the final message with the single line GOAL_COMPLETE only when the whole objective is achieved. "
                "If work remains, leave the goal open and say what is left instead of claiming completion.");
    args << config.prompt;
    return args;
  }
  case OpenCode: {
    QStringList args{QStringLiteral("run"), QStringLiteral("--thinking"), QStringLiteral("--format"),
                     QStringLiteral("json")};
    if (!config.model.isEmpty()) args << QStringLiteral("--model") << config.model;
    args << QStringLiteral("--archived");
    if (!config.sessionId.isEmpty()) args << QStringLiteral("--session") << config.sessionId;
    if (config.autoApprove) args << QStringLiteral("--auto");
    for (const QString &file : config.attachFiles)
      args << QStringLiteral("--file") << file;
    args << config.prompt;
    return args;
  }
  case Antigravity: {
    QStringList args{QStringLiteral("--print"), config.prompt, QStringLiteral("--output-format"),
                     QStringLiteral("stream-json")};
    if (!config.model.isEmpty()) args << QStringLiteral("--model") << config.model;
    if (const QString effort = antigravityEffort(config.effort); !effort.isEmpty()) {
      args << QStringLiteral("--effort") << effort;
    }
    if (!config.sessionId.isEmpty()) args << QStringLiteral("--conversation") << config.sessionId;
    if (config.autoApprove) args << QStringLiteral("--dangerously-skip-permissions");
    return args;
  }
  }
  return {};
}

void ExternalAgent::start(const Config &config, const QHash<QString, QString> &environment)
{
  if (process_) abort();
  if (process_) {
    // Reuse must not orphan the previous QProcess child until owner death.
    process_->disconnect(this);
    process_->deleteLater();
    process_ = nullptr;
  }
  kind_ = config.kind;
  const quint64 gen = ++runGen_;
  buffer_.clear();
  stderrText_.clear();
  aborted_ = false;
  done_ = false;
  skipLine_ = false;
  firstLineLogged_ = false;
  textState_.clear();
  partTypes_.clear();
  toolOutLen_.clear();
  toolNames_.clear();
  seenTools_.clear();
  usage_ = QJsonObject();

  process_ = new QProcess(this);
#ifdef Q_OS_UNIX
  process_->setChildProcessModifier([] { ::setsid(); });
#endif
  process_->setWorkingDirectory(config.workspace.isEmpty() ? QDir::currentPath() : config.workspace);
  // The prompt travels in argv, so stdin must be /dev/null rather than
  // Qt's open pipe: opencode slurps piped stdin to EOF before it starts
  // (verified: first event delayed until EOF, forever with an open pipe),
  // which hung CLI turns silently with no output at all.
  process_->setStandardInputFile(QProcess::nullDevice());
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  if (kind_ == OpenCode) prepareOpenCodeEnvironment(env);
  for (auto it = environment.constBegin(); it != environment.constEnd(); ++it) env.insert(it.key(), it.value());
  applySkillRuntimeEnvironment(&env);
  process_->setProcessEnvironment(env);

  connect(process_, &QProcess::readyReadStandardOutput, this, [this] {
    buffer_ += process_->readAllStandardOutput();
    if (skipLine_) {
      const qsizetype newline = buffer_.indexOf('\n');
      if (newline < 0) { buffer_.clear(); return; }
      buffer_ = buffer_.mid(newline + 1);
      skipLine_ = false;
    }
    if (buffer_.size() > 8 * 1024 * 1024) {
      buffer_.clear();
      skipLine_ = true;
      return;
    }
    qsizetype offset = 0;
    qsizetype index = 0;
    while ((index = buffer_.indexOf('\n', offset)) >= 0) {
      const QString line = QString::fromUtf8(buffer_.constData() + offset, index - offset).trimmed();
      offset = index + 1;
      if (!line.isEmpty()) handleLine(line);
    }
    if (offset > 0) buffer_.remove(0, offset);
  });
  connect(process_, &QProcess::readyReadStandardError, this, [this] {
    if (stderrText_.size() < 4000) stderrText_ += QString::fromUtf8(process_->readAllStandardError());
  });
  connect(process_, &QProcess::errorOccurred, this, [this, gen](QProcess::ProcessError error) {
    if (done_ || runGen_ != gen) return;
    const QString message = process_ ? process_->errorString() : QStringLiteral("The engine process failed");
    if (process_ && process_->state() != QProcess::NotRunning
        && error != QProcess::FailedToStart) {
      // Let the stdout pipe drain before failing the turn.
      QTimer::singleShot(250, this, [this, gen, message] {
        if (done_ || runGen_ != gen) return;
        done_ = true;
        emit failed(message, aborted_);
      });
      return;
    }
    if (error == QProcess::FailedToStart) {
      // Flush leftover stdout first so a start failure still surfaces output.
      const QString rest = QString::fromUtf8(buffer_).trimmed();
      if (!rest.isEmpty()) handleLine(rest);
      buffer_.clear();
      // No finished() follows a failed start: free the dead process here.
      if (process_) {
        process_->deleteLater();
        process_ = nullptr;
      }
    }
    flushThinkSplitter();
    done_ = true;
    emit failed(message, aborted_);
  });
  connect(process_, &QProcess::finished, this, [this, gen](int exitCode, QProcess::ExitStatus status) {
    if (done_ || runGen_ != gen) return;
    // Let the stdout pipe flush before the turn ends.
    QTimer::singleShot(200, this, [this, gen, exitCode, status] {
      if (done_ || runGen_ != gen) return;
      if (!skipLine_) {
        const QString rest = QString::fromUtf8(buffer_).trimmed();
        if (!rest.isEmpty()) handleLine(rest);
      }
      buffer_.clear();
      flushThinkSplitter();
      if (process_) {
        process_->deleteLater();
        process_ = nullptr;
      }
      done_ = true;
      if (aborted_) {
        emit failed(QStringLiteral("Generation stopped"), true);
        return;
      }
      if (status == QProcess::CrashExit) {
        emit failed(QStringLiteral("%1 crashed").arg(label(kind_)), false);
        return;
      }
      if (exitCode != 0) {
        QString message = QStringLiteral("%1 exited with code %2").arg(label(kind_)).arg(exitCode);
        if (!stderrText_.trimmed().isEmpty()) message += QStringLiteral(": ") + stderrText_.trimmed().left(300);
        emit failed(message, false);
        return;
      }
      emit finished();
    });
  });

  QString program = config.executable;
  QStringList args = argumentsFor(config);
  if (config.sandboxEnabled) {
    QProcessEnvironment sandboxEnv;
    if (Sandbox::wrap(program, args, config.sandbox, &sandboxEnv)) {
      QProcessEnvironment envNow = process_->processEnvironment();
      for (const QString &key : sandboxEnv.keys()) envNow.insert(key, sandboxEnv.value(key));
      process_->setProcessEnvironment(envNow);
    }
  }
  logInfo(QStringLiteral("engine %1: %2 %3").arg(label(kind_), program, args.join(QLatin1Char(' ')).left(600)));
  process_->start(program, args);
}

void ExternalAgent::abort()
{
  if (!process_) return;
  aborted_ = true;
  killProcessGroup(process_, false);
  QPointer<QProcess> process = process_;
  QTimer::singleShot(800, this, [process] {
    killProcessGroup(process.data(), true);
  });
}

void ExternalAgent::flush()
{
  const QString rest = QString::fromUtf8(buffer_).trimmed();
  if (!rest.isEmpty()) {
    buffer_.clear();
    handleLine(rest);
  }
}

void ExternalAgent::finish(int)
{
  if (done_) return;
  done_ = true;
  emit finished();
}

void ExternalAgent::handleLine(const QString &line)
{
  QJsonParseError error;
  const QJsonDocument document = QJsonDocument::fromJson(line.toUtf8(), &error);
  if (error.error != QJsonParseError::NoError || !document.isObject()) return;
  const QJsonObject object = document.object();
  if (!firstLineLogged_) {
    // Distinguishes "engine never produced output" (spawn/sandbox hang)
    // from "output arrived but normalized to nothing visible" in the log.
    firstLineLogged_ = true;
    logInfo(QStringLiteral("engine %1 first event: %2")
                .arg(label(kind_), object.value(QStringLiteral("type")).toString()));
  }
  switch (kind_) {
  case Claude: parseClaude(object); break;
  case OpenCode: parseOpenCode(object); break;
  case Antigravity: parseAntigravity(object); break;
  }
}

void ExternalAgent::addUsage(qint64 input, qint64 output, qint64 reasoning, qint64 cacheRead,
                             qint64 cacheWrite, double cost, bool hasCost)
{
  const QJsonObject addition =
      usageFromCounts(input, output, reasoning, cacheRead, cacheWrite, cost, hasCost);
  if (addition.isEmpty()) return;
  usage_ = mergeUsage(usage_, addition);
  emit usage(usage_);
  // The prompt of this one request (not the running sum): the last event of
  // a turn is the current context size.
  const qint64 prompt = qMax<qint64>(0, input) + qMax<qint64>(0, cacheRead)
      + qMax<qint64>(0, cacheWrite);
  if (prompt > 0) emit contextUsage(prompt);
}

// claude-agent.js normalizeSdkMessage.
void ExternalAgent::parseClaude(const QJsonObject &object)
{
  const QString type = object.value(QStringLiteral("type")).toString();
  if (type == QStringLiteral("system") && object.value(QStringLiteral("subtype")).toString() == QStringLiteral("init")) {
    const QString id = object.value(QStringLiteral("session_id")).toString();
    if (!id.isEmpty()) emit sessionId(id);
    return;
  }
  if (type == QStringLiteral("stream_event")) {
    const QJsonObject event = object.value(QStringLiteral("event")).toObject();
    if (event.value(QStringLiteral("type")).toString() != QStringLiteral("content_block_delta")) return;
    const QJsonObject delta = event.value(QStringLiteral("delta")).toObject();
    const QString deltaType = delta.value(QStringLiteral("type")).toString();
    if (deltaType == QStringLiteral("text_delta")) {
      const QString text = delta.value(QStringLiteral("text")).toString();
      if (!text.isEmpty()) emit textDelta(text);
    } else if (deltaType == QStringLiteral("thinking_delta")) {
      const QString thinking = delta.value(QStringLiteral("thinking")).toString();
      if (!thinking.isEmpty()) emit reasoningDelta(thinking);
    }
    return;
  }
  if (type == QStringLiteral("assistant")) {
    const QJsonArray content = object.value(QStringLiteral("message")).toObject()
                                   .value(QStringLiteral("content")).toArray();
    for (const QJsonValue &value : content) {
      const QJsonObject block = value.toObject();
      if (block.value(QStringLiteral("type")).toString() != QStringLiteral("tool_use")) continue;
      const QString id = block.value(QStringLiteral("id")).toString();
      if (id.isEmpty() || seenTools_.contains(id)) continue;
      seenTools_.insert(id);
      const QString name = block.value(QStringLiteral("name")).toString();
      toolNames_.insert(id, name);
      emit toolStarted(id, name, block.value(QStringLiteral("input")).toObject());
    }
    return;
  }
  if (type == QStringLiteral("user")) {
    const QJsonArray content = object.value(QStringLiteral("message")).toObject()
                                   .value(QStringLiteral("content")).toArray();
    for (const QJsonValue &value : content) {
      const QJsonObject block = value.toObject();
      if (block.value(QStringLiteral("type")).toString() != QStringLiteral("tool_result")) continue;
      const QString id = block.value(QStringLiteral("tool_use_id")).toString();
      const QJsonValue raw = block.value(QStringLiteral("content"));
      QString output;
      if (raw.isString()) output = raw.toString();
      else if (raw.isArray()) {
        QStringList pieces;
        for (const QJsonValue &piece : raw.toArray()) {
          const QJsonObject part = piece.toObject();
          pieces << (part.value(QStringLiteral("type")).toString() == QStringLiteral("text")
                         ? part.value(QStringLiteral("text")).toString()
                         : QString::fromUtf8(QJsonDocument(part).toJson(QJsonDocument::Compact)));
        }
        output = pieces.join(QLatin1Char('\n'));
      } else if (!raw.isUndefined()) {
        output = QString::fromUtf8(QJsonDocument(raw.toObject()).toJson(QJsonDocument::Compact));
      }
      QJsonObject extra;
      extra[QStringLiteral("name")] = toolNames_.value(id);
      emit toolFinished(id, output.left(8000), block.value(QStringLiteral("is_error")).toBool(), extra);
    }
    return;
  }
  if (type == QStringLiteral("result")) {
    const QJsonObject raw = object.value(QStringLiteral("usage")).toObject();
    addUsage(raw.value(QStringLiteral("input_tokens")).toVariant().toLongLong(),
             raw.value(QStringLiteral("output_tokens")).toVariant().toLongLong(), 0,
             raw.value(QStringLiteral("cache_read_input_tokens")).toVariant().toLongLong(),
             raw.value(QStringLiteral("cache_creation_input_tokens")).toVariant().toLongLong(),
             object.value(QStringLiteral("total_cost_usd")).toDouble(),
             object.value(QStringLiteral("total_cost_usd")).isDouble());
    const QString id = object.value(QStringLiteral("session_id")).toString();
    if (!id.isEmpty()) emit sessionId(id);
    const bool isError = object.value(QStringLiteral("is_error")).toBool()
        || object.value(QStringLiteral("subtype")).toString().startsWith(QStringLiteral("error"));
    const QString text = object.value(QStringLiteral("result")).toString();
    if (isError) emit failed(text.isEmpty() ? QStringLiteral("Claude Code reported an error") : text.left(500), false);
  }
}

// opencode-agent.js parseOpenCodeEvent.
void ExternalAgent::parseOpenCode(const QJsonObject &event)
{
  const QString type = event.value(QStringLiteral("type")).toString();
  const QJsonObject props = event.value(QStringLiteral("properties")).toObject();
  QJsonObject part = event.value(QStringLiteral("part")).toObject();
  if (type == QStringLiteral("message.part.updated") && props.contains(QStringLiteral("part"))) {
    part = props.value(QStringLiteral("part")).toObject();
  }
  const QString session = event.value(QStringLiteral("sessionID")).toString(
      props.value(QStringLiteral("sessionID")).toString(part.value(QStringLiteral("sessionID")).toString()));
  if (!session.isEmpty()) emit sessionId(session);

  if (part.value(QStringLiteral("ignored")).toBool() || part.value(QStringLiteral("synthetic")).toBool()) return;

  if (type == QStringLiteral("message.part.delta") && props.value(QStringLiteral("delta")).isString()) {
    const QString field = props.value(QStringLiteral("field")).toString();
    if (field == QStringLiteral("text") || field.isEmpty()) {
      const QString id = props.value(QStringLiteral("partID")).toString(QStringLiteral("text"));
      const QString delta = props.value(QStringLiteral("delta")).toString();
      if (partTypes_.value(id) == QStringLiteral("reasoning")) emit reasoningDelta(delta);
      else emitTextThroughSplitter(delta);
    }
    return;
  }

  if (type == QStringLiteral("session.status")
      && props.value(QStringLiteral("status")).toObject().value(QStringLiteral("type")).toString() == QStringLiteral("retry")) {
    const QJsonObject status = props.value(QStringLiteral("status")).toObject();
    const int attempt = qMax(1, int(status.value(QStringLiteral("attempt")).toDouble(1)));
    QString message = status.value(QStringLiteral("message")).toString(QStringLiteral("Retrying provider request…"));
    if (message.isEmpty()) message = QStringLiteral("Retrying provider request…");
    const double next = status.value(QStringLiteral("next")).toDouble(0);
    const qint64 delayMs = next > 0 ? qMax<qint64>(0, qint64(next) - QDateTime::currentMSecsSinceEpoch()) : 0;
    emit retrying(attempt, message.left(400), delayMs);
    return;
  }
  if (type == QStringLiteral("retry") || type == QStringLiteral("session.retry.scheduled")) {
    const QJsonObject data = props.isEmpty() ? event : props;
    const int attempt = qMax(1, int(data.value(QStringLiteral("attempt")).toDouble(1)));
    QString message = data.value(QStringLiteral("message")).toString();
    if (message.isEmpty() && data.contains(QStringLiteral("error"))) {
      message = openCodeErrorMessage(QJsonObject{{QStringLiteral("error"), data.value(QStringLiteral("error"))}});
    }
    if (message.isEmpty()) message = QStringLiteral("Retrying provider request…");
    emit retrying(attempt, message.left(400), qint64(data.value(QStringLiteral("delayMs")).toDouble()));
    return;
  }
  if (type == QStringLiteral("message.updated") && props.value(QStringLiteral("info")).toObject().contains(QStringLiteral("error"))) {
    emit failed(openCodeErrorMessage(QJsonObject{{QStringLiteral("error"),
                                                  props.value(QStringLiteral("info")).toObject().value(QStringLiteral("error"))}}),
                false);
    return;
  }

  const QString partType = part.value(QStringLiteral("type")).toString();
  if (type == QStringLiteral("text") || partType == QStringLiteral("text")
      || type == QStringLiteral("reasoning") || partType == QStringLiteral("reasoning")) {
    const bool reasoning = type == QStringLiteral("reasoning") || partType == QStringLiteral("reasoning");
    const QString rawId = part.value(QStringLiteral("id")).toString(QStringLiteral("text"));
    const QString key = reasoning ? QStringLiteral("reasoning:") + rawId : rawId;
    partTypes_.insert(rawId, reasoning ? QStringLiteral("reasoning") : QStringLiteral("text"));
    const QJsonValue textValue = part.value(QStringLiteral("text"));
    const QString deltaValue = part.value(QStringLiteral("delta")).toString(event.value(QStringLiteral("delta")).toString());
    if (textValue.isString()) {
      const QString next = textValue.toString();
      const QString previous = textState_.value(key);
      if (next == previous) return;
      QString delta = (!previous.isEmpty() && next.startsWith(previous)) ? next.mid(previous.size()) : next;
      textState_.insert(key, next);
      if (delta.isEmpty()) return;
      if (reasoning) emit reasoningDelta(delta);
      else emitTextThroughSplitter(delta);
    } else if (!deltaValue.isEmpty()) {
      textState_.insert(key, textState_.value(key) + deltaValue);
      if (reasoning) emit reasoningDelta(deltaValue);
      else emitTextThroughSplitter(deltaValue);
    }
    return;
  }

  if (type == QStringLiteral("tool_use") || partType == QStringLiteral("tool")
      || partType == QStringLiteral("tool_use") || type == QStringLiteral("tool_result")) {
    const QString id = part.value(QStringLiteral("callID")).toString(
        part.value(QStringLiteral("id")).toString(QStringLiteral("tool")));
    const QJsonObject state = part.value(QStringLiteral("state")).toObject();
    const QString name = part.value(QStringLiteral("tool")).toString(
        part.value(QStringLiteral("name")).toString(toolNames_.value(id, QStringLiteral("tool"))));
    toolNames_.insert(id, name);
    const QJsonObject input = state.value(QStringLiteral("input")).toObject(
        part.value(QStringLiteral("input")).toObject());
    const QString status = state.value(QStringLiteral("status")).toString();
    const bool known = toolOutLen_.contains(id);

    if (!known) {
      toolOutLen_.insert(id, 0);
      emit toolStarted(id, name, input);
    }
    if (status.isEmpty() || status == QStringLiteral("running") || status == QStringLiteral("pending")) {
      const QJsonValue partialRaw = state.contains(QStringLiteral("output"))
          ? state.value(QStringLiteral("output"))
          : state.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("output"));
      const QString partial = partialRaw.isString() ? partialRaw.toString() : QString();
      const qint64 previous = toolOutLen_.value(id);
      if (partial.size() > previous) {
        toolOutLen_.insert(id, partial.size());
        emit toolUpdated(id, input, partial.mid(int(previous)));
      }
      return;
    }

    QJsonValue outputRaw = state.value(QStringLiteral("output"));
    if (outputRaw.isUndefined()) outputRaw = state.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("output"));
    if (outputRaw.isUndefined()) outputRaw = state.value(QStringLiteral("error"));
    const QString output = toolOutputText(name, outputRaw);
    const bool isError = state.contains(QStringLiteral("error")) || status == QStringLiteral("error");
    QJsonObject extra;
    const QJsonObject diff = extractToolDiffFor(name, input, state.value(QStringLiteral("metadata")).toObject());
    if (!diff.isEmpty()) extra[QStringLiteral("diff")] = diff;
    int exitCode = 0;
    if (extractToolExitCodeFor(state.value(QStringLiteral("metadata")).toObject(), outputRaw, &exitCode)) {
      extra[QStringLiteral("exitCode")] = exitCode;
    }
    toolOutLen_.remove(id);
    emit toolFinished(id, output, isError, extra);
    return;
  }

  if (type == QStringLiteral("step_finish") || partType == QStringLiteral("step-finish")) {
    flushThinkSplitter();
    const QJsonObject tokens = part.value(QStringLiteral("tokens")).toObject();
    const QJsonObject cache = tokens.value(QStringLiteral("cache")).toObject();
    addUsage(tokens.value(QStringLiteral("input")).toVariant().toLongLong(),
             tokens.value(QStringLiteral("output")).toVariant().toLongLong(),
             tokens.value(QStringLiteral("reasoning")).toVariant().toLongLong(),
             cache.value(QStringLiteral("read")).toVariant().toLongLong(),
             cache.value(QStringLiteral("write")).toVariant().toLongLong(),
             part.value(QStringLiteral("cost")).toDouble(),
             part.value(QStringLiteral("cost")).isDouble());
    return;
  }

  if (type == QStringLiteral("error") || type == QStringLiteral("session.error")) {
    emit failed(openCodeErrorMessage(event), false);
    return;
  }

  if (type == QStringLiteral("background_wait")) {
    // OpenCode runs subagents as background jobs: the parent stream only
    // carries this job list, so surface it as a visible status line.
    const QJsonArray jobs = event.value(QStringLiteral("jobs")).toArray(
        props.value(QStringLiteral("jobs")).toArray());
    for (const QJsonValue &value : jobs) {
      const QJsonObject job = value.toObject();
      if (job.value(QStringLiteral("kind")).toString() != QStringLiteral("subagent")) continue;
      QString title = job.value(QStringLiteral("title")).toString();
      if (title.isEmpty()) title = job.value(QStringLiteral("id")).toString();
      if (!title.isEmpty()) emit notice(QStringLiteral("Subagent running: ") + title);
    }
  }
}

// antigravity-agent.js parseAntigravityEvent.
void ExternalAgent::parseAntigravity(const QJsonObject &payload)
{
  const QString event = payload.value(QStringLiteral("event")).toString();
  if (event == QStringLiteral("init")) {
    const QString id = payload.value(QStringLiteral("conversation_id")).toString();
    if (!id.isEmpty()) emit sessionId(id);
    return;
  }
  if (event == QStringLiteral("step_update")) {
    const QJsonObject step = payload.value(QStringLiteral("step_update")).toObject();
    const QString id = QStringLiteral("agy-") + QString::number(step.value(QStringLiteral("step_index")).toInt());
    const QString stepType = step.value(QStringLiteral("step_type")).toString();
    if (stepType == QStringLiteral("thinking") || stepType == QStringLiteral("reasoning")) {
      const QString delta = step.value(QStringLiteral("text_delta")).toString(
          step.value(QStringLiteral("thinking")).toString());
      if (!delta.isEmpty()) emit reasoningDelta(delta);
      return;
    }
    if (stepType == QStringLiteral("agent_response")) {
      const QString delta = step.value(QStringLiteral("text_delta")).toString();
      if (!delta.isEmpty()) emitTextThroughSplitter(delta);
      return;
    }
    if (stepType != QStringLiteral("tool")) return;
    const QJsonObject info = step.value(QStringLiteral("tool_info")).toObject();
    const QString name = step.value(QStringLiteral("tool_name")).toString(
        info.value(QStringLiteral("name")).toString(QStringLiteral("tool")));
    const QJsonObject params = info.value(QStringLiteral("parameters")).toObject();
    const QString state = step.value(QStringLiteral("state")).toString().toUpper();
    if (state.isEmpty() || state == QStringLiteral("PENDING")
        || state == QStringLiteral("ACTIVE") || state == QStringLiteral("RUNNING")) {
      if (!toolOutLen_.contains(id)) {
        toolOutLen_.insert(id, 0);
        emit toolStarted(id, name, params);
      }
      return;
    }
    // Emit toolStarted for unseen terminal tools so AgentLoop doesn't drop them.
    if (!toolOutLen_.contains(id)) {
      emit toolStarted(id, name, params);
    }
    toolOutLen_.remove(id);
    const QJsonValue raw = info.value(QStringLiteral("output"));
    const QString output = toolOutputText(name, raw);
    QJsonObject extra;
    QJsonObject diff = extractToolDiffFor(name, params, info);
    if (!diff.isEmpty()) extra[QStringLiteral("diff")] = diff;
    int exitCode = 0;
    if (extractToolExitCodeFor(info, raw, &exitCode)) {
      extra[QStringLiteral("exitCode")] = exitCode;
    }
    const bool failedTool = state == QStringLiteral("ERROR") || state == QStringLiteral("FAILED")
        || state == QStringLiteral("CANCELLED") || state == QStringLiteral("CANCELED")
        || step.contains(QStringLiteral("error"));
    emit toolFinished(id, output, failedTool, extra);
    return;
  }
  if (event == QStringLiteral("result")) {
    const QJsonObject result = payload.value(QStringLiteral("result")).toObject();
    const QJsonObject raw = result.value(QStringLiteral("usage")).toObject();
    addUsage(raw.value(QStringLiteral("input_tokens")).toVariant().toLongLong(),
             raw.value(QStringLiteral("output_tokens")).toVariant().toLongLong(),
             raw.value(QStringLiteral("thinking_tokens")).toVariant().toLongLong(),
             raw.value(QStringLiteral("cache_read_tokens")).toVariant().toLongLong(), 0, 0.0, false);
    const QString status = result.value(QStringLiteral("status")).toString();
    if (!status.isEmpty() && status != QStringLiteral("SUCCESS")) {
      const QString message = result.value(QStringLiteral("error")).toString(status);
      emit failed(message.left(500), false);
    }
  }
}

} // namespace lazycoder
