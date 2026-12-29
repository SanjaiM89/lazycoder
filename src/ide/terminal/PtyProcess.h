#pragma once
#include <QByteArray>
#include <QObject>
#include <QSocketNotifier>
#include <QProcess>
#include <QStringList>

// PTY child-process wrapper (forkpty). No QTermWidget dependency:
// works with the Qt6 build where only Qt5 qtermwidget is packaged.
class PtyProcess : public QObject {
    Q_OBJECT
public:
    explicit PtyProcess(QObject *parent = nullptr);
    ~PtyProcess() override;

    bool start(const QString &program, const QStringList &args = {},
               const QString &workdir = {}, int rows = 24, int cols = 80,
               bool scrubSecrets = false);
    void write(const QByteArray &data);
    void resize(int rows, int cols);
    void stop();
    bool isRunning() const;

signals:
    void output(const QByteArray &data);
    void finished(int exitCode);

private slots:
    void onReadyRead();
    void pollExit();

private:
    void drainOutput();
    int m_master = -1;
    int m_pid = -1;
    QSocketNotifier *m_notifier = nullptr;
    class QTimer *m_poll = nullptr;
    QProcess *m_process = nullptr;
};
