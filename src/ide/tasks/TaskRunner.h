#pragma once
#include <QObject>
#include <QProcess>
#include <QString>

// tasks.json subset: label + command + args. Runs via QProcess,
// streams output, emits problems-style lines for problem matchers.
struct TaskDef {
    QString label;
    QString command;
    QStringList args;
};

class TaskRunner : public QObject {
    Q_OBJECT
public:
    explicit TaskRunner(QObject *parent = nullptr);
    void setTasks(const QList<TaskDef> &tasks) { m_tasks = tasks; }
    QList<TaskDef> tasks() const { return m_tasks; }
    void run(const QString &label);
    void stop();
    bool isRunning() const;

signals:
    void output(const QString &text);
    void finished(bool ok);

private slots:
    void onReadyRead();
    void onFinished(int code, QProcess::ExitStatus s);

private:
    QList<TaskDef> m_tasks;
    QProcess *m_proc = nullptr;
};
