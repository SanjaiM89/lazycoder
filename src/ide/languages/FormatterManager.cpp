#include "ide/languages/FormatterManager.h"
#include "ide/core/ChildEnv.h"
#include "ide/languages/LanguageRegistry.h"

#include <QProcess>
#include <QTimer>

FormatterManager::FormatterManager(QObject *parent) : QObject(parent) {}
FormatterManager::~FormatterManager() { cancel(); }

void FormatterManager::formatText(const QString &filePath, const QString &languageId,
                                  const QString &source, int timeoutMs) {
    if (m_process) {
        emit failed(filePath, QStringLiteral("A formatter is already running for this editor."));
        return;
    }
    const LanguageDefinition *language = LanguageRegistry::instance().language(languageId);
    if (!language || language->formatter.program.isEmpty()) {
        emit failed(filePath, QStringLiteral("No formatter is configured for this language."));
        return;
    }

    m_filePath = filePath;
    m_source = source;
    m_process = new QProcess(this);
    m_process->setProcessEnvironment(ChildEnv::sanitized());
    m_timeout = new QTimer(m_process);
    m_timeout->setSingleShot(true);
    QStringList arguments = language->formatter.arguments;
    for (QString &argument : arguments) argument.replace(QStringLiteral("{file}"), filePath);
    m_process->setProgram(language->formatter.program);
    m_process->setArguments(arguments);
    m_process->setProcessChannelMode(QProcess::SeparateChannels);

    connect(m_process, &QProcess::started, m_process, [this] {
        if (!m_process) return;
        m_process->write(m_source.toUtf8());
        m_process->closeWriteChannel();
    });
    connect(m_timeout, &QTimer::timeout, this, [this] {
        if (!m_process) return;
        m_process->kill();
        finishWithError(QStringLiteral("Formatter timed out."));
    });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || !m_process) return;
        finishWithError(QStringLiteral("Could not start formatter '%1'. Check that it is installed.")
                        .arg(m_process->program()));
    });
    connect(m_process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int exitCode, QProcess::ExitStatus exitStatus) {
        if (!m_process) return; // timeout/error already closed this request
        if (m_timeout) m_timeout->stop();
        const QString file = m_filePath;
        const QString output = QString::fromUtf8(m_process->readAllStandardOutput());
        const QString error = QString::fromUtf8(m_process->readAllStandardError()).trimmed();
        const bool ok = exitStatus == QProcess::NormalExit && exitCode == 0;
        QProcess *process = m_process;
        m_process = nullptr;
        m_timeout = nullptr;
        process->deleteLater();
        m_filePath.clear();
        m_source.clear();
        if (!ok) {
            emit failed(file, error.isEmpty()
                ? QStringLiteral("Formatter exited with code %1.").arg(exitCode) : error);
            return;
        }
        emit formatted(file, output);
    });
    m_timeout->start(qMax(100, timeoutMs));
    m_process->start();
}

void FormatterManager::finishWithError(const QString &message) {
    if (!m_process) return;
    const QString file = m_filePath;
    QProcess *process = m_process;
    m_process = nullptr;
    m_timeout = nullptr;
    process->deleteLater();
    m_filePath.clear();
    m_source.clear();
    emit failed(file, message);
}

void FormatterManager::cancel() {
    if (!m_process) return;
    QProcess *process = m_process;
    m_process = nullptr;
    if (m_timeout) m_timeout->stop();
    m_timeout = nullptr;
    m_filePath.clear();
    m_source.clear();
    process->kill();
    process->deleteLater();
}
