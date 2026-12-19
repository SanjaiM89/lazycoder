#include "agent/hooks.h"

#include "core/logger.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>

#ifdef Q_OS_UNIX
#include <csignal>
#include <unistd.h>
#endif

namespace lazycoder {

namespace {

QVector<HookSpec> parseHooksObject(const QJsonObject &root)
{
  QVector<HookSpec> out;
  const QJsonObject hooks = root.value(QStringLiteral("hooks")).toObject();
  for (auto it = hooks.constBegin(); it != hooks.constEnd(); ++it) {
    const QString event = it.key();
    for (const QJsonValue &groupValue : it.value().toArray()) {
      const QJsonObject group = groupValue.toObject();
      const QString matcher = group.value(QStringLiteral("matcher")).toString();
      for (const QJsonValue &hookValue : group.value(QStringLiteral("hooks")).toArray()) {
        const QJsonObject hook = hookValue.toObject();
        if (hook.value(QStringLiteral("type")).toString() != QStringLiteral("command")) continue;
        const QString command = hook.value(QStringLiteral("command")).toString();
        if (command.isEmpty()) continue;
        HookSpec spec;
        spec.event = event;
        spec.matcher = matcher;
        spec.command = command;
        const int timeout = hook.value(QStringLiteral("timeout")).toInt(10);
        spec.timeoutSec = qBound(1, timeout, 30);
        out.append(spec);
      }
    }
  }
  return out;
}

QJsonObject readJsonFile(const QString &path)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return {};
  return QJsonDocument::fromJson(file.readAll()).object();
}

HookDecision decodeHookOutput(const QByteArray &stdoutText)
{
  HookDecision decision;
  const QJsonObject json = QJsonDocument::fromJson(stdoutText).object();
  if (json.isEmpty()) return decision;
  const QJsonObject specific = json.value(QStringLiteral("hookSpecificOutput")).toObject();
  QString verdict = json.value(QStringLiteral("decision")).toString();
  if (verdict.isEmpty()) verdict = specific.value(QStringLiteral("permissionDecision")).toString();
  if (verdict == QStringLiteral("block") || verdict == QStringLiteral("deny")) {
    decision.block = true;
  } else if (verdict == QStringLiteral("ask")) {
    decision.ask = true;
  }
  decision.reason = json.value(QStringLiteral("reason")).toString();
  if (decision.reason.isEmpty()) decision.reason = specific.value(QStringLiteral("reason")).toString();
  decision.additionalContext = specific.value(QStringLiteral("additionalContext")).toString();
  if (decision.additionalContext.isEmpty()) {
    decision.additionalContext = json.value(QStringLiteral("additionalContext")).toString();
  }
  return decision;
}

} // namespace

QVector<HookSpec> loadHooks(const QString &workspaceRoot)
{
  QVector<HookSpec> out;
  const QDir root(workspaceRoot);
  out += parseHooksObject(
      readJsonFile(root.filePath(QStringLiteral(".lazycoder/hooks.json"))));
  out += parseHooksObject(
      readJsonFile(root.filePath(QStringLiteral(".claude/settings.json"))));
  return out;
}

HookDecision runHooks(const QVector<HookSpec> &hooks, const QString &event,
                      const QString &matcherName, const QJsonObject &payload)
{
  HookDecision folded;
  const QByteArray stdinText = QJsonDocument(payload).toJson(QJsonDocument::Compact);
  for (const HookSpec &spec : hooks) {
    if (spec.event != event) continue;
    if (!spec.matcher.isEmpty()) {
      const QRegularExpression matcher(spec.matcher);
      if (matcher.isValid() && !matcher.match(matcherName).hasMatch()) continue;
    }
    QProcess process;
#ifdef Q_OS_UNIX
    process.setChildProcessModifier([] { ::setsid(); });
#endif
    process.setProgram(QStringLiteral("/bin/sh"));
    process.setArguments({QStringLiteral("-c"), spec.command});
    process.start();
    if (!process.waitForStarted(5000)) {
      logWarn(QStringLiteral("hook %1 failed to start: %2").arg(event, spec.command.left(80)));
      continue;
    }
    process.write(stdinText);
    process.closeWriteChannel();
    // Drain with caps: waitForFinished+readAll lets a spewing hook grow
    // QProcess's internal buffer without bound until the timeout kill.
    QByteArray capturedOut;
    QByteArray capturedErr;
    bool timedOut = false;
    QElapsedTimer elapsed;
    elapsed.start();
    while (process.state() == QProcess::Running) {
      if (elapsed.elapsed() > spec.timeoutSec * 1000) {
        timedOut = true;
#ifdef Q_OS_UNIX
        const qint64 pid = process.processId();
        if (pid > 1) ::kill(-static_cast<pid_t>(pid), SIGKILL);
        else process.kill();
#else
        process.kill();
#endif
        break;
      }
      if (process.waitForReadyRead(100)) {
        capturedOut += process.readAllStandardOutput();
        capturedErr += process.readAllStandardError();
        if (capturedOut.size() > 1024 * 1024) capturedOut = capturedOut.right(512 * 1024);
        if (capturedErr.size() > 1024 * 1024) capturedErr = capturedErr.right(512 * 1024);
      }
    }
    if (timedOut) {
      process.waitForFinished(1000);
      logWarn(QStringLiteral("hook %1 timed out: %2").arg(event, spec.command.left(80)));
      continue;
    }
    process.waitForFinished(1000);
    capturedOut += process.readAllStandardOutput();
    capturedErr += process.readAllStandardError();
    const QByteArray stderrText = capturedErr;
    if (process.exitStatus() == QProcess::NormalExit && process.exitCode() == 2) {
      if (!folded.block) {
        folded.block = true;
        folded.reason = QString::fromUtf8(stderrText).trimmed();
      }
      continue;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
      logWarn(QStringLiteral("hook %1 exited %2 (non-blocking): %3")
                  .arg(event)
                  .arg(process.exitCode())
                  .arg(QString::fromUtf8(stderrText).trimmed().left(200)));
      continue;
    }
    const HookDecision decision = decodeHookOutput(capturedOut);
    if (decision.block && !folded.block) folded.block = true;
    if (decision.block && folded.reason.isEmpty()) folded.reason = decision.reason;
    if (decision.ask) folded.ask = true;
    if (!decision.additionalContext.isEmpty()) {
      if (!folded.additionalContext.isEmpty()) folded.additionalContext += QLatin1Char('\n');
      folded.additionalContext += decision.additionalContext;
    }
    logInfo(QStringLiteral("hook %1 ran: %2").arg(event, spec.command.left(80)));
  }
  if (folded.block) folded.ask = false;
  return folded;
}

} // namespace lazycoder
