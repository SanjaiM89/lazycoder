#pragma once
#include <QString>
#include <QWidget>

#include <memory>

// VS Code-style Source Control Repositories view: collapsible Branches,
// Stashes, Tags and Worktrees artifact groups. Branch and tag names are
// rendered as folder-compressed trees with commit descriptions, timestamps,
// inline checkout/apply actions and full context menus.
class GitArtifactPanel : public QWidget {
    Q_OBJECT
public:
    explicit GitArtifactPanel(QWidget *parent = nullptr);
    ~GitArtifactPanel() override;

    void setRoot(const QString &path);
    void refresh();

signals:
    void repositoryChanged();
    void openWorktreeRequested(const QString &path);

protected:
    void showEvent(QShowEvent *event) override;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
