#include "ide/ui/GitStatus.h"
#include "ide/core/ChildEnv.h"
#include <QDir>
#include <QFileInfo>
#include <QProcess>

GitStatus::GitStatus(QObject *parent) : QObject(parent) {}

QString GitStatus::runGit(const QStringList &args) const {
    QProcess p;
    p.setProcessEnvironment(ChildEnv::sanitized());
    p.setWorkingDirectory(m_root);
    p.start(QStringLiteral("git"), args);
    if (!p.waitForFinished(15000)) {
        p.kill();
        return {};
    }
    if (p.exitCode() != 0) return {};
    return QString::fromUtf8(p.readAllStandardOutput());
}

bool GitStatus::refresh(const QString &root) {
    m_root = QDir(root).absolutePath();
    m_files.clear();
    m_dirtyDirs.clear();
    m_isRepo = false;
    if (m_root.isEmpty() || !QDir(m_root).exists()) return false;
    QProcess check;
    check.setProcessEnvironment(ChildEnv::sanitized());
    check.setWorkingDirectory(m_root);
    check.start(QStringLiteral("git"), {QStringLiteral("rev-parse"), QStringLiteral("--is-inside-work-tree")});
    if (!check.waitForFinished(10000) || check.exitCode() != 0
        || QString::fromUtf8(check.readAllStandardOutput()).trimmed() != QStringLiteral("true"))
        return false;
    m_isRepo = true;
    // Porcelain paths are repo-root-relative even when run in a subfolder, so
    // anchor them at the true toplevel (the open folder may be a subtree).
    QProcess top;
    top.setProcessEnvironment(ChildEnv::sanitized());
    top.setWorkingDirectory(m_root);
    top.start(QStringLiteral("git"), {QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")});
    const QString gitRoot = (top.waitForFinished(10000) && top.exitCode() == 0)
        ? QDir::cleanPath(QString::fromUtf8(top.readAllStandardOutput()).trimmed())
        : m_root;
    m_isRepo = true;
    const QString out = runGit({QStringLiteral("-c"), QStringLiteral("core.quotepath=false"),
                                QStringLiteral("status"), QStringLiteral("--porcelain=v1"),
                                QStringLiteral("-uall"), QStringLiteral("--ignored")});
    for (QString line : out.split(QLatin1Char('\n'))) {
        line.remove(QLatin1Char('\r'));
        if (line.size() < 4) continue;
        const QString code = line.left(2);
        QString path = line.mid(3);
        const int arrow = path.indexOf(QStringLiteral(" -> "));
        if (arrow >= 0) path = path.mid(arrow + 4); // renames: the new path
        path = path.trimmed();
        if (path.isEmpty()) continue;
        const QString abs = QDir::cleanPath(gitRoot + QLatin1Char('/') + path);
        m_files.insert(abs, code);
        // Mark ancestor folders so collapsed rows still show changes beneath.
        // Stops at the workspace root (paths above it are not displayed).
        const QString rootSlash = m_root + QLatin1Char('/');
        QString dir = QFileInfo(abs).dir().absolutePath();
        while ((dir == m_root || dir.startsWith(rootSlash)) && dir != m_root) {
            m_dirtyDirs.insert(dir);
            const QString parent = QFileInfo(dir).dir().absolutePath();
            if (parent == dir) break;
            dir = parent;
        }
        if (dir == m_root) m_dirtyDirs.insert(m_root);
    }
    return true;
}

QChar GitStatus::badgeFor(const QString &code) {
    if (code.size() < 2) return QChar();
    const QChar x = code.at(0), y = code.at(1);
    if (x == QLatin1Char('?') && y == QLatin1Char('?')) return QLatin1Char('U');
    if (x == QLatin1Char('!') || y == QLatin1Char('!')) return QChar(); // ignored: dim only
    if (x == QLatin1Char('U') || y == QLatin1Char('U')) return QLatin1Char('C');
    if (y == QLatin1Char('M')) return QLatin1Char('M');
    if (y == QLatin1Char('D')) return QLatin1Char('D');
    if (x == QLatin1Char('A')) return QLatin1Char('A');
    if (x == QLatin1Char('M')) return QLatin1Char('M');
    if (x == QLatin1Char('D')) return QLatin1Char('D');
    if (x == QLatin1Char('R')) return QLatin1Char('R');
    if (x == QLatin1Char('T')) return QLatin1Char('M');
    return QChar();
}

QColor GitStatus::badgeColor(const QString &code, bool mono) {
    const QChar b = badgeFor(code);
    if (b.isNull()) return QColor();
    if (mono) return QColor(0xE8, 0xE8, 0xE8);
    if (b == QLatin1Char('M') || b == QLatin1Char('R')) return QColor(0xD2, 0x99, 0x5C);
    if (b == QLatin1Char('A') || b == QLatin1Char('U')) return QColor(0x7F, 0xB0, 0x69);
    if (b == QLatin1Char('D')) return QColor(0xC4, 0x7D, 0x7D);
    return QColor(0xFF, 0x55, 0x55); // conflicts
}
