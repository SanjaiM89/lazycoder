#pragma once
#include <QColor>
#include <QMap>
#include <QObject>
#include <QSet>
#include <QString>

// Git working-tree status for explorer decorations + the Source Control
// panel (VS Code gitDecorations parity). Wraps CLI git; libgit2 stays out.
// Absolute paths map to 2-letter porcelain codes (" M", "M ", "A ", "??",
// "!!", "UU", ...). Non-repos refresh to an empty map.
class GitStatus : public QObject {
    Q_OBJECT
public:
    explicit GitStatus(QObject *parent = nullptr);
    // Re-reads `git status --porcelain -uall --ignored` under root. False
    // when root is not a work tree (map cleared).
    bool refresh(const QString &root);
    bool isRepo() const { return m_isRepo; }
    QString root() const { return m_root; }
    // Absolute file path -> porcelain XY code.
    QMap<QString, QString> files() const { return m_files; }
    // Absolute directory paths with changed files beneath (for folder rows).
    QSet<QString> dirtyDirs() const { return m_dirtyDirs; }
    // Single badge letter for a code, by worktree-first priority.
    static QChar badgeFor(const QString &code);
    // Badge color (mono theme aware); ignored entries have no badge.
    static QColor badgeColor(const QString &code, bool mono);

private:
    QString runGit(const QStringList &args) const;
    QString m_root;
    bool m_isRepo = false;
    QMap<QString, QString> m_files;
    QSet<QString> m_dirtyDirs;
};
