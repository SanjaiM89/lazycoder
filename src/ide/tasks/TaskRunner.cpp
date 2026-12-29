#include "ide/tasks/TaskRunner.h"
#include "ide/core/ChildEnv.h"

TaskRunner::TaskRunner(QObject *parent) : QObject(parent) {
    m_proc = new QProcess(this);
    m_proc->setProcessEnvironment(ChildEnv::sanitized());
    connect(m_proc, &QProcess::readyReadStandardOutput, this, &TaskRunner::onReadyRead);
    connect(m_proc, &QProcess::readyReadStandardError, this, &TaskRunner::onReadyRead);
    connect(m_proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &TaskRunner::onFinished);
}

void TaskRunner::run(const QString &label) {
    if (isRunning()) return;
    for (const auto &t : m_tasks) {
        if (t.label == label) {
            m_proc->start(t.command, t.args);
            return;
        }
    }
}

void TaskRunner::stop() {
    if (isRunning()) {
        m_proc->kill();
        m_proc->waitForFinished(2000);
    }
}

bool TaskRunner::isRunning() const {
    return m_proc && m_proc->state() != QProcess::NotRunning;
}

void TaskRunner::onReadyRead() {
    emit output(QString::fromUtf8(m_proc->readAllStandardOutput()));
    emit output(QString::fromUtf8(m_proc->readAllStandardError()));
}

void TaskRunner::onFinished(int code, QProcess::ExitStatus) { emit finished(code == 0); }
