#pragma once

#include <QObject>

class QProcess;
class QTimer;

// Runs configured external formatters asynchronously and never blocks the UI.
class FormatterManager final : public QObject {
    Q_OBJECT
public:
    explicit FormatterManager(QObject *parent = nullptr);
    ~FormatterManager() override;
    bool isRunning() const { return m_process != nullptr; }
    void formatText(const QString &filePath, const QString &languageId,
                    const QString &source, int timeoutMs = 15000);
    void cancel();

signals:
    void formatted(const QString &filePath, const QString &formattedText);
    void failed(const QString &filePath, const QString &message);

private:
    void finishWithError(const QString &message);
    QProcess *m_process = nullptr;
    QTimer *m_timeout = nullptr;
    QString m_filePath;
    QString m_source;
};
