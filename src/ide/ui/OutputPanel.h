#pragma once
#include <QMap>
#include <QWidget>

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QToolButton;

// VS Code-style Output panel with channel selector, Clear/Copy/Wrap/Auto-scroll
// controls, incremental streaming appends, and stderr highlighting.
class OutputPanel : public QWidget {
    Q_OBJECT
public:
    explicit OutputPanel(QWidget *parent = nullptr);
    void showChannel(const QString &name);
    void append(const QString &channel, const QString &text);
    void appendError(const QString &channel, const QString &text);
    void clearChannel(const QString &channel);
    void clearAll();
    QString currentChannel() const;
    QString channelText(const QString &channel) const;
    void setRunningStatus(bool running, const QString &label = {});

private:
    void appendInternal(const QString &channel, const QString &text, bool isError);
    void renderCurrentChannel();

    struct Entry {
        QString text;
        bool isError = false;
    };

    QComboBox *m_picker = nullptr;
    QLabel *m_status = nullptr;
    QToolButton *m_wrapBtn = nullptr;
    QToolButton *m_scrollBtn = nullptr;
    QPlainTextEdit *m_view = nullptr;
    QMap<QString, QList<Entry>> m_data;
    QMap<QString, qint64> m_sizes;
    bool m_autoScroll = true;
};
