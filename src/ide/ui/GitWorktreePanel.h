#pragma once

#include <QWidget>
#include "ide/ui/GitWorktreeManager.h"

class GitWorktreeModel;
class QListView;
class QLabel;

class GitWorktreePanel : public QWidget {
    Q_OBJECT
public:
    explicit GitWorktreePanel(QWidget *parent = nullptr);
    void setRepositoryPath(const QString &path);
    GitWorktreeManager *manager() const { return m_manager; }

signals:
    void openWorktreeRequested(const QString &path, bool newWindow);
    void sourceControlRequested(const QString &path);

protected:
    void showEvent(QShowEvent *event) override;

private slots:
    void addWorktree();
    void openSelected();
    void showContextMenu(const QPoint &position);
    void onWorktreesChanged(const QList<GitWorktree> &worktrees);
    void onOperationFinished(const QString &label, bool ok, const QString &details);

private:
    GitWorktree selectedWorktree() const;
    void updateButtons();
    void runMove(const GitWorktree &worktree);
    void runLock(const GitWorktree &worktree);
    void showComparison(const QString &title, const QString &patch);

    GitWorktreeManager *m_manager = nullptr;
    GitWorktreeModel *m_model = nullptr;
    QListView *m_list = nullptr;
    QLabel *m_repositoryLabel = nullptr;
    QLabel *m_pathLabel = nullptr;
    QLabel *m_statusLabel = nullptr;
    class QPushButton *m_openButton = nullptr;
    class QPushButton *m_addButton = nullptr;
};
