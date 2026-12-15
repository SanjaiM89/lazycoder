#include "platform/processtree.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>

#include <csignal>
#ifdef Q_OS_UNIX
#include <unistd.h>
#else
#include <windows.h>
#endif

namespace lazycoder::processtree {
namespace {

bool readFile(const QString &path, QString &out)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return false;
  out = QString::fromUtf8(file.readAll());
  return true;
}

QString readCmdline(int pid)
{
  QFile file(QStringLiteral("/proc/%1/cmdline").arg(pid));
  if (!file.open(QIODevice::ReadOnly)) return QString();
  return QString::fromUtf8(file.readAll()).split(QLatin1Char('\0'), Qt::SkipEmptyParts).join(QLatin1Char(' '));
}

QString readCwd(int pid)
{
  return QFile::symLinkTarget(QStringLiteral("/proc/%1/cwd").arg(pid));
}

bool within(const QString &root, const QString &target)
{
  const QString base = QDir(root).absolutePath();
  const QString value = QDir(target).absolutePath();
  return value == base || value.startsWith(base + QLatin1Char('/'));
}

QVector<int> allPids()
{
  QVector<int> pids;
  const QStringList names = QDir(QStringLiteral("/proc")).entryList(QDir::Dirs);
  for (const QString &name : names) {
    bool ok = false;
    const int pid = name.toInt(&ok);
    if (ok) pids.append(pid);
  }
  return pids;
}

int innermostNsPid(int pid)
{
  QString status;
  if (!readFile(QStringLiteral("/proc/%1/status").arg(pid), status)) return -1;
  const QRegularExpressionMatch match =
      QRegularExpression(QStringLiteral("^NSpid:\\s*(.+)$"), QRegularExpression::MultilineOption).match(status);
  if (!match.hasMatch()) return pid;
  const QStringList ids = match.captured(1).trimmed().split(QRegularExpression(QStringLiteral("\\s+")));
  return ids.isEmpty() ? -1 : ids.last().toInt();
}

int currentParentPid()
{
#ifdef Q_OS_UNIX
  return ::getppid();
#else
  return -1; // no /proc parent tracking off Unix; callers compare against real pids only
#endif
}

void scheduleSigkill(const QVector<int> &pids)
{
#ifdef Q_OS_UNIX
  if (pids.isEmpty()) return;
  QTimer::singleShot(1200, qApp, [pids] {
    for (int pid : pids) ::kill(pid, SIGKILL);
  });
#else
  Q_UNUSED(pids); // TerminateProcess in signalTree is immediate; no escalation needed
#endif
}

QVector<int> signalTree(const QSet<int> &tree)
{
  QVector<int> pids(tree.begin(), tree.end());
  std::sort(pids.begin(), pids.end(), std::greater<int>());
  QVector<int> signalled;
  for (int pid : pids) {
#ifdef Q_OS_UNIX
    if (::kill(pid, SIGTERM) == 0) signalled.append(pid);
#else
    HANDLE handle = OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid));
    if (handle && TerminateProcess(handle, 1)) signalled.append(pid);
    if (handle) CloseHandle(handle);
#endif
  }
  scheduleSigkill(signalled);
  return signalled;
}

const QSet<QString> &ignoredTokens()
{
  static const QSet<QString> tokens{QStringLiteral("2>&1"), QStringLiteral("1>&2"),
                                    QStringLiteral("/dev/null"), QStringLiteral("true"),
                                    QStringLiteral("false"), QStringLiteral("echo"),
                                    QStringLiteral("printf"), QStringLiteral("grep"),
                                    QStringLiteral("head"), QStringLiteral("tail"),
                                    QStringLiteral("sort"), QStringLiteral("kill"),
                                    QStringLiteral("pkill")};
  return tokens;
}

} // namespace

QVector<int> childPids(int pid)
{
  QVector<int> children;
  for (int candidate : allPids()) {
    QString stat;
    if (!readFile(QStringLiteral("/proc/%1/stat").arg(candidate), stat)) continue;
    const int close = stat.lastIndexOf(QLatin1Char(')'));
    if (close < 0) continue;
    const QStringList rest = stat.mid(close + 2).split(QLatin1Char(' '));
    if (rest.size() > 1 && rest[1].toInt() == pid) children.append(candidate);
  }
  return children;
}

QVector<int> processTree(int pid)
{
  QSet<int> seen;
  QVector<int> queue{pid};
  while (!queue.isEmpty()) {
    const int current = queue.takeFirst();
    if (current <= 0 || seen.contains(current)) continue;
    seen.insert(current);
    queue += childPids(current);
  }
  return QVector<int>(seen.begin(), seen.end());
}

int resolveNamespacePid(int nsPid, int rootPid)
{
  if (nsPid <= 0 || rootPid <= 0) return 0;
  for (int pid : processTree(rootPid)) {
    if (pid == rootPid) continue;
    QString status;
    if (!readFile(QStringLiteral("/proc/%1/status").arg(pid), status)) continue;
    const QRegularExpressionMatch line =
        QRegularExpression(QStringLiteral("^NSpid:\\s*(.+)$"), QRegularExpression::MultilineOption).match(status);
    if (!line.hasMatch()) {
      if (pid == nsPid) return pid;
      continue;
    }
    const QStringList ids = line.captured(1).trimmed().split(QRegularExpression(QStringLiteral("\\s+")));
    if (!ids.isEmpty() && ids.last().toInt() == nsPid) return pid;
  }
  return 0;
}

QStringList commandTokens(const QString &command, const QString &workspaceRoot)
{
  QString stripped = command;
  static const QRegularExpression cdPrefix(
      QStringLiteral("^(?:cd\\s+(?:'[^']*'|\"[^\"]*\"|\\S+)\\s*(?:&&|;)\\s*)+"),
      QRegularExpression::CaseInsensitiveOption);
  stripped.replace(cdPrefix, QString());
  const QString wsBase = workspaceRoot.isEmpty()
      ? QString()
      : QFileInfo(QDir(workspaceRoot).absolutePath()).fileName().toLower();
  static const QRegularExpression trimToken(QStringLiteral("^[('\"\\[]+|[)'\"\\];,]+$"));
  static const QRegularExpression redirectToken(QStringLiteral("^\\d*>[>&]?\\d*$"));
  static const QRegularExpression numberToken(QStringLiteral("^[0-9.:]+$"));
  QStringList tokens;
  for (const QString &raw : stripped.split(QRegularExpression(QStringLiteral("\\s+")))) {
    QString token = raw;
    token.remove(trimToken);
    token = token.split(QLatin1Char('/')).last();
    if (token.isEmpty() || redirectToken.match(token).hasMatch() || token == QStringLiteral("&&")
        || token == QStringLiteral("||")) {
      continue;
    }
    const QString lower = token.toLower();
    if (token.size() < 4 || token.startsWith(QLatin1Char('-')) || numberToken.match(token).hasMatch()
        || ignoredTokens().contains(lower) || (!wsBase.isEmpty() && lower == wsBase)) {
      continue;
    }
    if (!tokens.contains(token)) tokens.append(token);
    if (tokens.size() >= 8) break;
  }
  return tokens;
}

QVector<int> findBackgroundTargets(int pid, const QString &command, const QString &workspaceRoot)
{
  QVector<int> targets;
  if (workspaceRoot.isEmpty()) return targets;
  const int selfPid = QCoreApplication::applicationPid();
  const int parentPid = currentParentPid();
  const QStringList tokens = commandTokens(command, workspaceRoot);
  QStringList lowered;
  for (const QString &token : tokens) lowered.append(token.toLower());
  static const QRegularExpression harnessRe(
      QStringLiteral("(?:^|[\\s/])(?:opencode|antigravity|agy|lazycoder|electron|bwrap)(?:\\s|$)"),
      QRegularExpression::CaseInsensitiveOption);
  for (int hostPid : allPids()) {
    if (hostPid <= 1 || hostPid == selfPid || hostPid == parentPid) continue;
    const QString cwd = readCwd(hostPid);
    if (cwd.isEmpty() || !within(workspaceRoot, cwd)) continue;
    const QString cmdline = readCmdline(hostPid).toLower();
    if (cmdline.isEmpty()) continue;
    const bool direct = pid > 0 && hostPid == pid;
    const bool inNamespace = pid > 0 && innermostNsPid(hostPid) == pid;
    const bool isHarness = harnessRe.match(cmdline).hasMatch();
    int matched = 0;
    if (!isHarness && lowered.size() >= 2) {
      for (const QString &token : lowered) {
        if (cmdline.contains(token)) ++matched;
      }
    }
    if (direct || inNamespace || matched >= 2) targets.append(hostPid);
  }
  return targets;
}

QVector<int> stopProcessTree(int pid)
{
  if (pid <= 1 || pid == QCoreApplication::applicationPid() || pid == currentParentPid()) return {};
  QSet<int> tree;
  for (int id : processTree(pid)) tree.insert(id);
  if (tree.isEmpty()) return {};
  return signalTree(tree);
}

QVector<int> stopBackgroundCommand(int pid, const QString &command, const QString &workspaceRoot)
{
  QSet<int> pids;
  for (int resolved : findBackgroundTargets(pid, command, workspaceRoot)) {
    const QVector<int> tree = processTree(resolved);
    for (int id : tree) pids.insert(id);
  }
  pids.remove(QCoreApplication::applicationPid());
  pids.remove(currentParentPid());
  pids.remove(1);
  if (pids.isEmpty()) return {};
  return signalTree(pids);
}

} // namespace lazycoder::processtreeesstreeesstree
