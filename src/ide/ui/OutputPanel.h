#pragma once
#include <QMap>
#include <QWidget>

// Output channels (one per tool/LSP/agent). Append-only per channel.
class OutputPanel : public QWidget {
    Q_OBJECT
public:
    explicit OutputPanel(QWidget *parent = nullptr);
    void showChannel(const QString &name);
    void append(const QString &channel, const QString &text);

private:
    class QComboBox *m_picker = nullptr;
    class QPlainTextEdit *m_view = nullptr;
    QMap<QString, QString> m_data;
};
