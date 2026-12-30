#pragma once
#include <QString>
#include <QWidget>

#include <memory>

// VS Code-style Source Control Graph / Timeline: branch header with refresh,
// fetch, pull, push and list/tree toggles; colored swimlane commit graph;
// ref badges; expandable changed-files tree (folder-compressed) or flat list;
// commit and file context actions.
class TimelinePanel : public QWidget {
    Q_OBJECT
public:
    explicit TimelinePanel(QWidget *parent = nullptr);
    ~TimelinePanel() override;

    void setRoot(const QString &path);
    void refresh();
    bool isTreeMode() const;

    // One raw `git log --graph` line -> HTML: leading graph run (*, |, /, \)
    // colored, the rest escaped commit text. Pure/static for tests.
    static QString graphLineHtml(const QString &line, bool mono);

signals:
    void commitDiffRequested(const QString &commit, const QString &parent, const QString &relPath);
    void repositoryChanged();

protected:
    // The tab content reloads whenever the page becomes visible.
    void showEvent(QShowEvent *event) override;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
