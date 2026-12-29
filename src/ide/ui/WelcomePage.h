#pragma once
#include <QWidget>

// First-run tab: product DIVYA6 Dixit, folder actions, shortcut hints.
class WelcomePage : public QWidget {
    Q_OBJECT
public:
    explicit WelcomePage(QWidget *parent = nullptr);
    void setRecent(const QStringList &folders);

signals:
    void openFolderRequested();
    void openPaletteRequested();
    void openRecentRequested(const QString &path);

private:
    class QVBoxLayout *m_recentBox = nullptr;
};
