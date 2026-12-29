#pragma once
#include <QWidget>

// Timeline: commit graph (`git log --graph`) rendered with colored graph
// glyphs in a monospace view, VSCodium git-graph style.
class TimelinePanel : public QWidget {
    Q_OBJECT
public:
    explicit TimelinePanel(QWidget *parent = nullptr);
    void setRoot(const QString &path) { m_root = path; }
    void refresh();
    // One raw `git log --graph` line -> HTML: leading graph run (*, |, /, \)
    // colored, the rest escaped commit text. Pure/static for tests.
    static QString graphLineHtml(const QString &line, bool mono);

protected:
    // The tab content was always empty until Refresh was pressed: reload
    // whenever the page becomes visible.
    void showEvent(QShowEvent *event) override;

private:
    QString m_root;
    class QTextBrowser *m_browser = nullptr;
};
