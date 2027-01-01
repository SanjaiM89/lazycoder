#pragma once

#include <QWidget>

struct ExtensionCatalogEntry;
class QLabel;
class QProgressBar;
class QPushButton;
class QShowEvent;
class QTimer;
class QToolButton;

// Bottom-right, non-blocking extension suggestion card. It auto-dismisses,
// turns into a download/install progress card when Install is clicked, and
// closes itself after a successful install.
class ExtensionSuggestionToast final : public QWidget {
    Q_OBJECT
public:
    explicit ExtensionSuggestionToast(QWidget *parent = nullptr);

    void showSuggestion(const ExtensionCatalogEntry &entry);
    void showProgress(const QString &id, int percent, const QString &stage);
    void showSuccess(const QString &id);
    void showError(const QString &id, const QString &error);
    void dismiss();

    QString currentId() const { return m_id; }
    bool isInstalling() const { return m_installing; }
    void setAutoDismissMs(int ms);
    int autoDismissMs() const { return m_autoDismissMs; }
    void reposition();

signals:
    void installRequested(const QString &id);
    void dismissed(const QString &id);
    void autoDismissed(const QString &id);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    void dismissAuto();
    void stopTimers();
    void setProgressVisible(bool visible);
    void updateInstallButtons(bool installing);

    QString m_id;
    QString m_name;
    bool m_installing = false;
    int m_autoDismissMs = 12000;
    QLabel *m_icon = nullptr;
    QLabel *m_title = nullptr;
    QLabel *m_body = nullptr;
    QLabel *m_status = nullptr;
    QProgressBar *m_progress = nullptr;
    QPushButton *m_install = nullptr;
    QPushButton *m_dismiss = nullptr;
    QToolButton *m_close = nullptr;
    QTimer *m_autoDismiss = nullptr;
    QTimer *m_successTimer = nullptr;
};
