#pragma once

#include <QObject>
#include <QByteArray>
#include <QList>
#include <QStringList>

struct GitWorktree {
    QString path;
    QString branch;
    QString commit;
    QString lockReason;
    QString prunableReason;
    QString statusError;
    bool isMain = false;
    bool isDetached = false;
    bool isLocked = false;
    bool isPrunable = false;
    bool exists = true;
    bool isCurrent = false;
    int modifiedCount = 0;
    int stagedCount = 0;
    int untrackedCount = 0;
};

// Git CLI integration for worktrees. Git's porcelain output is authoritative;
// this object only caches a display snapshot while the panel is visible.
class GitWorktreeManager : public QObject {
    Q_OBJECT
public:
    explicit GitWorktreeManager(QObject *parent = nullptr);
    ~GitWorktreeManager() override;

    QString repositoryRoot() const { return m_repositoryRoot; }
    void setRepositoryPath(const QString &path);
    void refresh();

    static QList<GitWorktree> parsePorcelain(const QByteArray &output);

    void createWorktree(const QString &path, const QString &branch,
                        bool createBranch, const QString &startPoint,
                        bool detached);
    void removeWorktree(const GitWorktree &worktree);
    void moveWorktree(const GitWorktree &worktree, const QString &newPath);
    void lockWorktree(const GitWorktree &worktree, const QString &reason);
    void unlockWorktree(const GitWorktree &worktree);
    void pruneWorktrees();
    void repairWorktrees();
    void compareWorktree(const GitWorktree &worktree);

signals:
    void repositoryChanged(const QString &root, bool isRepository);
    void worktreesChanged(const QList<GitWorktree> &worktrees);
    void operationStarted(const QString &label);
    void operationFinished(const QString &label, bool ok, const QString &details);
    void comparisonReady(const QString &title, const QString &patch);

private:
    void loadWorktrees(quint64 generation);
    void runNextStatus(quint64 generation);
    void runOperation(const QString &label, const QStringList &arguments);
    void cancelRefreshProcesses();

    QString m_requestedPath;
    QString m_repositoryRoot;
    quint64 m_generation = 0;
    QList<GitWorktree> m_worktrees;
    QStringList m_statusQueue;
    int m_statusIndex = 0;
    class QProcess *m_discoveryProcess = nullptr;
    class QProcess *m_listProcess = nullptr;
    class QProcess *m_statusProcess = nullptr;
};

Q_DECLARE_METATYPE(GitWorktree)
Q_DECLARE_METATYPE(QList<GitWorktree>)
