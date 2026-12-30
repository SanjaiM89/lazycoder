#pragma once
#include <QString>
#include <QWidget>

#include <memory>

// VS Code-style Source Control view: branch/provider header with sync,
// pull, push, fetch, refresh and view actions; commit message box with
// commit/amend/sign-off/all/undo/abort menu; collapsible Merge, Staged,
// Changes and Untracked groups; list and tree (folder-compressed) views;
// per-resource and per-folder stage/unstage/discard/open actions.
// Wraps CLI git via QProcess (same approach as VS Code's built-in git
// extension) and emits changed() after every mutation so explorer
// decorations stay in sync.
class GitPanel : public QWidget {
    Q_OBJECT
public:
    explicit GitPanel(QWidget *parent = nullptr);
    ~GitPanel() override;

    void setRoot(const QString &path);
    void refresh();

    int changeCount() const;
    bool isTreeMode() const;
    QString viewMode() const;

signals:
    void changed();
    void diffRequested(const QString &absPath, bool staged, bool untracked);
    void openFileRequested(const QString &absPath);
    void revealInExplorerRequested(const QString &absPath);
    void countChanged(int count);

protected:
    void showEvent(QShowEvent *event) override;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
