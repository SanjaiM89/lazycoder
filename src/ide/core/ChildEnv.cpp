#include "ide/core/ChildEnv.h"

#include <QCoreApplication>
#include <QStringList>

namespace ChildEnv {

namespace {

// Directories the AppImage runtime owns and only the IDE should search.
QStringList privateRoots() {
    QStringList roots;
    // AppImages mount at /tmp/.mount_*/; our binary lives in <root>/usr/bin.
    const QString exe = QCoreApplication::applicationFilePath();
    const int idx = exe.indexOf(QStringLiteral("/.mount_"));
    if (idx > 0) roots.append(exe.left(idx));
    // AppRun exports APPDIR=<root>/usr for custom layouts too.
    const QString appDir = qEnvironmentVariable("APPDIR");
    if (!appDir.isEmpty()) {
        QString root = appDir;
        if (root.endsWith(QStringLiteral("/usr"))) root.chop(4);
        if (!roots.contains(root)) roots.append(root);
    }
    return roots;
}

bool isPrivate(const QString &entry, const QStringList &roots) {
    for (const QString &root : roots) {
        if (entry == root || entry.startsWith(root + QLatin1Char('/'))) return true;
    }
    return false;
}

// Drop AppImage-private entries from a PATH-like ':' list; unset the variable
// entirely when nothing remains (an empty LD_LIBRARY_PATH is not equivalent
// for every tool, and unset is what a normal terminal would have).
void scrubVar(QProcessEnvironment &env, const QString &name, const QStringList &roots) {
    if (!env.contains(name)) return;
    const QStringList parts =
        env.value(name).split(QLatin1Char(':'), Qt::SkipEmptyParts);
    QStringList kept;
    for (const QString &p : parts) {
        if (!isPrivate(p, roots)) kept.append(p);
    }
    if (kept.isEmpty()) env.remove(name);
    else env.insert(name, kept.join(QLatin1Char(':')));
}

} // namespace

QProcessEnvironment sanitized() {
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    const QStringList roots = privateRoots();
    if (roots.isEmpty()) return env;
    scrubVar(env, QStringLiteral("LD_LIBRARY_PATH"), roots);
    scrubVar(env, QStringLiteral("LD_PRELOAD"), roots);
    return env;
}

} // namespace ChildEnv
