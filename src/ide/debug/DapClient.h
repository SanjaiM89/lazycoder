#pragma once
#include <QObject>
#include <QProcess>
#include <QString>

// Debug Adapter Protocol client stub (subset): initialize/launch,
// setBreakpoints, continued/stopped events. Full variables/scopes UI deferred.
class DapClient : public QObject {
    Q_OBJECT
public:
    explicit DapClient(QObject *parent = nullptr);
    ~DapClient() override;
    bool start(const QString &adapter, const QStringList &args = {});
    void stop();
    bool isRunning() const;
    void launch(const class QJsonObject &config);
    void setBreakpoints(const QString &path, const QList<int> &lines);

signals:
    void stopped(const QString &reason);
    void output(const QString &text);
    void terminated();

private slots:
    void onReadyRead();

private:
    void send(const class QJsonObject &msg);
    QProcess *m_proc = nullptr;
    QByteArray m_buf;
    int m_seq = 1;
};
