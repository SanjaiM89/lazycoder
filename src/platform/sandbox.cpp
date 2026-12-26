#include "platform/sandbox.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#include <algorithm>

namespace lazycoder {

namespace {

QString canonicalPath(const QString &target)
{
  const QString resolved = QDir::cleanPath(QFileInfo(target).absoluteFilePath());
  const QString real = QFileInfo(resolved).canonicalFilePath();
  return real.isEmpty() ? resolved : real;
}

bool isDir(const QString &path)
{
  return QFileInfo(path).isDir();
}

QStringList dedupe(const QStringList &values)
{
  QStringList out;
  for (const QString &value : values) {
    if (!out.contains(value)) out.append(value);
  }
  return out;
}

} // namespace

QString Sandbox::bwrapPath()
{
  const QString explicitPath = qEnvironmentVariable("BWRAP_PATH");
  if (!explicitPath.isEmpty() && QFileInfo(explicitPath).exists()) return explicitPath;
  return QStandardPaths::findExecutable(QStringLiteral("bwrap"));
}

bool Sandbox::available()
{
  static const bool found = !bwrapPath().isEmpty();
  return found;
}

SandboxPlan Sandbox::plan(const QString &root, const QStringList &otherRoots,
                          const QStringList &writableRoots)
{
  SandboxPlan result;
  result.root = canonicalPath(root);
  const QString &current = result.root;

  QStringList candidates;
  for (const QString &entry : otherRoots) {
    const QString canonical = canonicalPath(entry);
    if (canonical != current && isDir(canonical) && !candidates.contains(canonical)) {
      candidates.append(canonical);
    }
  }
  std::sort(candidates.begin(), candidates.end(),
            [](const QString &a, const QString &b) { return a.size() < b.size(); });

  for (const QString &candidate : candidates) {
    if (current.startsWith(candidate + QLatin1Char('/'))) continue;
    if (candidate.startsWith(current + QLatin1Char('/'))) continue;
    bool covered = false;
    for (const QString &kept : result.hide) {
      if (candidate == kept || candidate.startsWith(kept + QLatin1Char('/'))) {
        covered = true;
        break;
      }
    }
    if (covered) continue;
    result.hide.append(candidate);
  }

  QStringList writable{current};
  for (const QString &entry : writableRoots) {
    const QString canonical = canonicalPath(entry);
    if (!writable.contains(canonical) && isDir(canonical)) writable.append(canonical);
  }
  result.writable = writable;
  return result;
}

QStringList Sandbox::bwrapArgs(const SandboxPlan &plan, bool privateTmp)
{
  QStringList args{QStringLiteral("--ro-bind"), QStringLiteral("/"), QStringLiteral("/"),
                   QStringLiteral("--dev"), QStringLiteral("/dev"),
                   QStringLiteral("--unshare-pid"), QStringLiteral("--proc"), QStringLiteral("/proc"),
                   QStringLiteral("--die-with-parent")};
  if (privateTmp) {
    args << QStringLiteral("--tmpfs") << QStringLiteral("/tmp");
  }
  for (const QString &dir : plan.writable) {
    args << QStringLiteral("--bind") << dir << dir;
  }
  for (const QString &dir : plan.hide) {
    args << QStringLiteral("--tmpfs") << dir;
  }
  args << QStringLiteral("--chdir") << plan.root << QStringLiteral("--");
  return args;
}

QStringList Sandbox::wrapArguments(const QString &command, const SandboxOptions &options)
{
  const SandboxPlan sandboxPlan = plan(options.workspaceRoot, options.maskPaths, options.writableRoots);
  QStringList args = bwrapArgs(sandboxPlan, options.privateTmp);
  if (!options.allowNetwork) {
    args.insert(args.size() - 1, QStringLiteral("--unshare-net"));
  }
  args << QStringLiteral("/bin/bash") << QStringLiteral("-lc") << command;
  return args;
}

bool Sandbox::wrap(QString &program, QStringList &args, const SandboxOptions &options,
                   QProcessEnvironment *envExtra)
{
  const QString bwrap = bwrapPath();
  if (bwrap.isEmpty()) return false;
  const SandboxPlan sandboxPlan = plan(options.workspaceRoot, options.maskPaths, options.writableRoots);
  QStringList wrapped = bwrapArgs(sandboxPlan, options.privateTmp);
  if (!options.allowNetwork) {
    wrapped.insert(wrapped.size() - 1, QStringLiteral("--unshare-net"));
  }
  wrapped << program << args;
  program = bwrap;
  args = wrapped;
  if (envExtra && options.privateTmp) {
    envExtra->insert(QStringLiteral("TMPDIR"), QStringLiteral("/tmp"));
    envExtra->insert(QStringLiteral("TMP"), QStringLiteral("/tmp"));
    envExtra->insert(QStringLiteral("TEMP"), QStringLiteral("/tmp"));
  }
  return true;
}

QStringList Sandbox::engineWritableRoots(const QString &engine)
{
  const QString home = QDir::homePath();
  if (engine == QStringLiteral("antigravity")) {
    return {home + QStringLiteral("/.gemini"), home + QStringLiteral("/.cache")};
  }
  if (engine == QStringLiteral("claude")) {
    return {home + QStringLiteral("/.claude"), home + QStringLiteral("/.cache")};
  }
  return {home + QStringLiteral("/.local/share/opencode"), home + QStringLiteral("/.cache/opencode"),
          home + QStringLiteral("/.config/opencode"), home + QStringLiteral("/.local/state/opencode")};
}

} // namespace lazycoder
