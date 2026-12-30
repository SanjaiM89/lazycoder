#include "ide/ui/GitWorktreeManager.h"
#include "ide/core/ChildEnv.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QSharedPointer>
#include <algorithm>

namespace {
QString normalizedPath(const QString &path) {
    const QString canonical = QFileInfo(path).canonicalFilePath();
    QString result = QDir::cleanPath(canonical.isEmpty() ? QFileInfo(path).absoluteFilePath() : canonical);
#ifdef Q_OS_WIN
    result = result.toCaseFolded();
#endif
    return result;
}

}

GitWorktreeManager::GitWorktreeManager(QObject *parent) : QObject(parent) {}

GitWorktreeManager::~GitWorktreeManager() {
    cancelRefreshProcesses();
    for (QProcess *process : findChildren<QProcess *>()) {
        process->disconnect(this);
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(300);
        }
    }
}

void GitWorktreeManager::setRepositoryPath(const QString &path) {
    m_requestedPath = path;
    refresh();
}

void GitWorktreeManager::cancelRefreshProcesses() {
    for (QProcess *process : {m_discoveryProcess, m_listProcess, m_statusProcess}) {
        if (!process) continue;
        process->disconnect(this);
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(500);
        }
        process->deleteLater();
    }
    m_discoveryProcess = nullptr;
    m_listProcess = nullptr;
    m_statusProcess = nullptr;
    m_statusQueue.clear();
    m_statusIndex = 0;
}

void GitWorktreeManager::refresh() {
    const quint64 generation = ++m_generation;
    cancelRefreshProcesses();
    if (m_requestedPath.isEmpty() || !QDir(m_requestedPath).exists()) {
        m_repositoryRoot.clear();
        m_worktrees.clear();
        emit repositoryChanged({}, false);
        emit worktreesChanged({});
        return;
    }

    auto *process = new QProcess(this);
    process->setProcessEnvironment(ChildEnv::sanitized());
    m_discoveryProcess = process;
    process->setProgram(QStringLiteral("git"));
    process->setArguments({QStringLiteral("-C"), m_requestedPath,
                            QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")});
    process->start();
    connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this, process, generation](int exitCode, QProcess::ExitStatus) {
        if (generation != m_generation || process != m_discoveryProcess) return;
        const QString root = QString::fromLocal8Bit(process->readAllStandardOutput()).trimmed();
        const QString error = QString::fromLocal8Bit(process->readAllStandardError()).trimmed();
        m_discoveryProcess = nullptr;
        process->deleteLater();
        if (exitCode != 0 || root.isEmpty()) {
            m_repositoryRoot.clear();
            m_worktrees.clear();
            emit repositoryChanged({}, false);
            emit worktreesChanged({});
            if (!error.isEmpty()) emit operationFinished(QStringLiteral("Refresh worktrees"), false, error);
            return;
        }
        m_repositoryRoot = QDir::cleanPath(root);
        emit repositoryChanged(m_repositoryRoot, true);
        loadWorktrees(generation);
    });
    connect(process, &QProcess::errorOccurred, this, [this, process, generation](QProcess::ProcessError error) {
        if (generation != m_generation || process != m_discoveryProcess
            || error != QProcess::FailedToStart) return;
        m_discoveryProcess = nullptr;
        process->deleteLater();
        m_repositoryRoot.clear();
        emit repositoryChanged({}, false);
        emit worktreesChanged({});
        emit operationFinished(QStringLiteral("Refresh worktrees"), false,
                               QStringLiteral("Git could not be started. Install Git and ensure it is on PATH."));
    });
}

void GitWorktreeManager::loadWorktrees(quint64 generation) {
    auto *process = new QProcess(this);
    process->setProcessEnvironment(ChildEnv::sanitized());
    m_listProcess = process;
    process->setWorkingDirectory(m_repositoryRoot);
    process->start(QStringLiteral("git"), {QStringLiteral("worktree"), QStringLiteral("list"),
                                            QStringLiteral("--porcelain"), QStringLiteral("-z")});
    connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this, process, generation](int exitCode, QProcess::ExitStatus) {
        if (generation != m_generation || process != m_listProcess) return;
        const QByteArray output = process->readAllStandardOutput();
        const QString error = QString::fromLocal8Bit(process->readAllStandardError()).trimmed();
        m_listProcess = nullptr;
        process->deleteLater();
        if (exitCode != 0) {
            emit worktreesChanged({});
            emit operationFinished(QStringLiteral("Refresh worktrees"), false,
                                   error.isEmpty() ? QStringLiteral("Git could not list worktrees.") : error);
            return;
        }
        m_worktrees = parsePorcelain(output);
        const QString current = normalizedPath(m_repositoryRoot);
        for (int i = 0; i < m_worktrees.size(); ++i) {
            GitWorktree &worktree = m_worktrees[i];
            worktree.isMain = (i == 0);
            worktree.exists = QDir(worktree.path).exists();
            worktree.isCurrent = normalizedPath(worktree.path) == current;
        }
        m_statusQueue.clear();
        for (int i = 0; i < m_worktrees.size(); ++i)
            if (m_worktrees.at(i).exists) m_statusQueue.append(QString::number(i));
        m_statusIndex = 0;
        runNextStatus(generation);
    });
    connect(process, &QProcess::errorOccurred, this, [this, process, generation](QProcess::ProcessError error) {
        if (generation != m_generation || process != m_listProcess
            || error != QProcess::FailedToStart) return;
        m_listProcess = nullptr;
        process->deleteLater();
        emit worktreesChanged({});
        emit operationFinished(QStringLiteral("Refresh worktrees"), false,
                               QStringLiteral("Git could not be started. Install Git and ensure it is on PATH."));
    });
}

QList<GitWorktree> GitWorktreeManager::parsePorcelain(const QByteArray &output) {
    QList<GitWorktree> worktrees;
    GitWorktree current;
    bool hasRecord = false;
    const QList<QByteArray> fields = output.split('\0');
    auto finishRecord = [&] {
        if (!hasRecord || current.path.isEmpty()) return;
        current.branch = current.isDetached ? QStringLiteral("(detached HEAD)") : current.branch;
        worktrees.append(current);
        current = GitWorktree{};
        hasRecord = false;
    };
    for (const QByteArray &raw : fields) {
        if (raw.isEmpty()) {
            finishRecord();
            continue;
        }
        const QString field = QString::fromLocal8Bit(raw);
        const int space = field.indexOf(QLatin1Char(' '));
        const QString key = space < 0 ? field : field.left(space);
        const QString value = space < 0 ? QString() : field.mid(space + 1);
        if (key == QStringLiteral("worktree")) {
            finishRecord();
            current.path = value;
            hasRecord = true;
        } else if (!hasRecord) {
            continue;
        } else if (key == QStringLiteral("HEAD")) {
            current.commit = value;
        } else if (key == QStringLiteral("branch")) {
            const QString heads = QStringLiteral("refs/heads/");
            current.branch = value.startsWith(heads) ? value.mid(heads.size()) : value;
        } else if (key == QStringLiteral("detached")) {
            current.isDetached = true;
        } else if (key == QStringLiteral("locked")) {
            current.isLocked = true;
            current.lockReason = value;
        } else if (key == QStringLiteral("prunable")) {
            current.isPrunable = true;
            current.prunableReason = value;
        }
    }
    finishRecord();
    for (int i = 0; i < worktrees.size(); ++i) worktrees[i].isMain = (i == 0);
    return worktrees;
}

void GitWorktreeManager::runNextStatus(quint64 generation) {
    if (generation != m_generation) return;
    if (m_statusIndex >= m_statusQueue.size()) {
        emit worktreesChanged(m_worktrees);
        return;
    }
    const int index = m_statusQueue.at(m_statusIndex++).toInt();
    if (index < 0 || index >= m_worktrees.size()) {
        runNextStatus(generation);
        return;
    }
    GitWorktree &worktree = m_worktrees[index];
    auto *process = new QProcess(this);
    process->setProcessEnvironment(ChildEnv::sanitized());
    m_statusProcess = process;
    process->setWorkingDirectory(worktree.path);
    process->start(QStringLiteral("git"), {QStringLiteral("status"), QStringLiteral("--porcelain=v1"),
                                            QStringLiteral("-z"), QStringLiteral("--untracked-files=all")});
    connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this, process, generation, index](int exitCode, QProcess::ExitStatus) {
        if (generation != m_generation || process != m_statusProcess) return;
        const QByteArray output = process->readAllStandardOutput();
        const QString error = QString::fromLocal8Bit(process->readAllStandardError()).trimmed();
        m_statusProcess = nullptr;
        process->deleteLater();
        GitWorktree &item = m_worktrees[index];
        if (exitCode != 0) {
            item.statusError = error.isEmpty() ? QStringLiteral("Could not read status") : error;
        } else {
            const QList<QByteArray> entries = output.split('\0');
            for (int i = 0; i < entries.size(); ++i) {
                const QByteArray &entry = entries.at(i);
                if (entry.size() < 3) continue;
                const char x = entry.at(0), y = entry.at(1);
                if (x == '?' && y == '?') {
                    ++item.untrackedCount;
                    continue;
                }
                if (x != ' ' && x != '!') ++item.stagedCount;
                if (y != ' ' && y != '!') ++item.modifiedCount;
                // In -z porcelain, rename/copy records carry a second NUL
                // field containing the old path; it is not another status.
                if (x == 'R' || x == 'C' || y == 'R' || y == 'C') ++i;
            }
        }
        runNextStatus(generation);
    });
    connect(process, &QProcess::errorOccurred, this, [this, process, generation, index](QProcess::ProcessError error) {
        if (generation != m_generation || process != m_statusProcess
            || error != QProcess::FailedToStart) return;
        m_statusProcess = nullptr;
        process->deleteLater();
        m_worktrees[index].statusError = QStringLiteral("Git could not be started.");
        runNextStatus(generation);
    });
}

void GitWorktreeManager::runOperation(const QString &label, const QStringList &arguments) {
    if (m_repositoryRoot.isEmpty()) {
        emit operationFinished(label, false, QStringLiteral("Open a Git repository first."));
        return;
    }
    emit operationStarted(label);
    auto *process = new QProcess(this);
    process->setProcessEnvironment(ChildEnv::sanitized());
    process->setWorkingDirectory(m_repositoryRoot);
    process->setProcessChannelMode(QProcess::MergedChannels);
    process->start(QStringLiteral("git"), arguments);
    auto handled = QSharedPointer<bool>::create(false);
    const auto complete = [this, process, label, handled](bool ok, const QString &details) {
        if (*handled) return;
        *handled = true;
        process->deleteLater();
        emit operationFinished(label, ok, details.trimmed());
        if (ok) refresh();
    };
    connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [process, complete](int exitCode, QProcess::ExitStatus status) {
        complete(exitCode == 0 && status == QProcess::NormalExit,
                 QString::fromLocal8Bit(process->readAll()));
    });
    connect(process, &QProcess::errorOccurred, this,
            [process, complete](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            complete(false, QStringLiteral("Git could not be started. Install Git and ensure it is on PATH."));
    });
}

void GitWorktreeManager::createWorktree(const QString &path, const QString &branch,
                                        bool createBranch, const QString &startPoint, bool detached) {
    QStringList args{QStringLiteral("worktree"), QStringLiteral("add")};
    if (detached) {
        args << QStringLiteral("--detach") << path << startPoint;
    } else if (createBranch) {
        args << QStringLiteral("-b") << branch << path << startPoint;
    } else {
        args << path << branch;
    }
    runOperation(QStringLiteral("Create worktree"), args);
}

void GitWorktreeManager::removeWorktree(const GitWorktree &worktree) {
    runOperation(QStringLiteral("Remove worktree"),
                 {QStringLiteral("worktree"), QStringLiteral("remove"), worktree.path});
}

void GitWorktreeManager::moveWorktree(const GitWorktree &worktree, const QString &newPath) {
    runOperation(QStringLiteral("Move worktree"),
                 {QStringLiteral("worktree"), QStringLiteral("move"), worktree.path, newPath});
}

void GitWorktreeManager::lockWorktree(const GitWorktree &worktree, const QString &reason) {
    QStringList args{QStringLiteral("worktree"), QStringLiteral("lock"), worktree.path};
    if (!reason.isEmpty()) args << QStringLiteral("--reason") << reason;
    runOperation(QStringLiteral("Lock worktree"), args);
}

void GitWorktreeManager::unlockWorktree(const GitWorktree &worktree) {
    runOperation(QStringLiteral("Unlock worktree"),
                 {QStringLiteral("worktree"), QStringLiteral("unlock"), worktree.path});
}

void GitWorktreeManager::pruneWorktrees() {
    runOperation(QStringLiteral("Prune worktrees"),
                 {QStringLiteral("worktree"), QStringLiteral("prune")});
}

void GitWorktreeManager::repairWorktrees() {
    runOperation(QStringLiteral("Repair worktrees"),
                 {QStringLiteral("worktree"), QStringLiteral("repair")});
}

void GitWorktreeManager::compareWorktree(const GitWorktree &worktree) {
    if (m_repositoryRoot.isEmpty() || worktree.isCurrent) return;
    const auto current = std::find_if(m_worktrees.cbegin(), m_worktrees.cend(),
                                      [](const GitWorktree &item) { return item.isCurrent; });
    if (current == m_worktrees.cend()) return;
    const QString target = worktree.branch.isEmpty() ? worktree.commit : worktree.branch;
    const QString source = current->branch.isEmpty() ? current->commit : current->branch;
    emit operationStarted(QStringLiteral("Compare worktrees"));
    auto *process = new QProcess(this);
    process->setProcessEnvironment(ChildEnv::sanitized());
    process->setWorkingDirectory(m_repositoryRoot);
    process->start(QStringLiteral("git"), {QStringLiteral("diff"), QStringLiteral("--no-ext-diff"),
                                            source, target});
    auto completed = QSharedPointer<bool>::create(false);
    connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this, process, source, target, completed](int exitCode, QProcess::ExitStatus) {
        if (*completed) return;
        *completed = true;
        const QString patch = QString::fromLocal8Bit(process->readAllStandardOutput());
        const QString error = QString::fromLocal8Bit(process->readAllStandardError()).trimmed();
        process->deleteLater();
        emit operationFinished(QStringLiteral("Compare worktrees"), exitCode == 0,
                               exitCode == 0 ? QString() : error);
        if (exitCode == 0) emit comparisonReady(source + QStringLiteral(" ↔ ") + target, patch);
    });
    connect(process, &QProcess::errorOccurred, this, [this, process, completed](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || *completed) return;
        *completed = true;
        process->deleteLater();
        emit operationFinished(QStringLiteral("Compare worktrees"), false,
                               QStringLiteral("Git could not be started. Install Git and ensure it is on PATH."));
    });
}
