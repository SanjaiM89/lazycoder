#include "ide/terminal/PtyProcess.h"
#include "ide/core/ChildEnv.h"
#include <QDebug>
#include <QElapsedTimer>
#include <QThread>
#include <QTimer>
#include <QProcessEnvironment>
#include <cerrno>
#include <fcntl.h>
#ifdef Q_OS_WIN
// No POSIX PTY here (ConPTY backend is roadmap): every method below is a
// graceful stub so the Windows build compiles and runs. Callers treat
// start()==false as "terminal unavailable" (TerminalWidget prints a note,
// model terminal tools report an error).
#elif defined(Q_OS_MACOS)
#include <util.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#else
#include <pty.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

PtyProcess::PtyProcess(QObject *parent) : QObject(parent) {
    m_poll = new QTimer(this);
    m_poll->setInterval(400);
    connect(m_poll, &QTimer::timeout, this, &PtyProcess::pollExit);
}

PtyProcess::~PtyProcess() {
    // Disconnect first: stop()/drainOutput() below must not emit output()
    // into receivers that may already be mid-destruction (the sender dies
    // as part of its owner's teardown; Qt only auto-severs on the
    // receiver's own destruction, which may not have run yet).
    disconnect(this, nullptr, nullptr, nullptr);
    stop();
}

bool PtyProcess::start(const QString &program, const QStringList &args, const QString &workdir,
                       int rows, int cols, bool scrubSecrets) {
#ifdef Q_OS_WIN
    Q_UNUSED(rows);
    Q_UNUSED(cols);
    Q_UNUSED(scrubSecrets);
    if (isRunning()) return true;
    if (!m_process) {
        m_process = new QProcess(this);
        connect(m_process, &QProcess::readyReadStandardOutput, this, [this] {
            const QByteArray data = m_process->readAllStandardOutput();
            if (!data.isEmpty()) emit output(data);
        });
        connect(m_process, &QProcess::readyReadStandardError, this, [this] {
            const QByteArray data = m_process->readAllStandardError();
            if (!data.isEmpty()) emit output(data);
        });
        connect(m_process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
                [this](int code, QProcess::ExitStatus) { emit finished(code); });
    }
    m_process->setWorkingDirectory(workdir);
    m_process->setProcessChannelMode(QProcess::SeparateChannels);
    m_process->start(program, args, QIODevice::ReadWrite);
    if (!m_process->waitForStarted(5000)) return false;
    m_pid = static_cast<int>(m_process->processId());
    return true;
#else
    if (isRunning()) return true;
    winsize ws{};
    ws.ws_row = static_cast<unsigned short>(rows);
    ws.ws_col = static_cast<unsigned short>(cols);
    QList<QByteArray> secretKeys;
    if (scrubSecrets) {
        const QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        for (const QString &key : env.keys()) {
            const QString upper = key.toUpper();
            if (upper.contains(QStringLiteral("KEY")) || upper.contains(QStringLiteral("TOKEN"))
                || upper.contains(QStringLiteral("SECRET")) || upper.contains(QStringLiteral("PASSWORD")))
                secretKeys.append(key.toLocal8Bit());
        }
    }
    // AppImage runs: AppRun prepends the image's private lib dir to
    // LD_LIBRARY_PATH. The shell and everything started from it are system
    // binaries and must resolve their own libraries (a bundled libcrypto
    // shadowing a newer system one breaks e.g. Node inside the terminal).
    const QProcessEnvironment childEnv = ChildEnv::sanitized();
    const bool hadLdPath = childEnv.contains(QStringLiteral("LD_LIBRARY_PATH"));
    const QByteArray ldPath = hadLdPath ? childEnv.value(QStringLiteral("LD_LIBRARY_PATH")).toLocal8Bit()
                                        : QByteArray();
    const bool hadPreload = childEnv.contains(QStringLiteral("LD_PRELOAD"));
    const QByteArray preload = hadPreload ? childEnv.value(QStringLiteral("LD_PRELOAD")).toLocal8Bit()
                                          : QByteArray();
    m_pid = forkpty(&m_master, nullptr, nullptr, &ws);
    if (m_pid < 0) {
        m_master = -1;
        m_pid = -1;
        return false;
    }
    if (m_master >= 0) {
        // Never block the UI/event-loop thread in a PTY read: readiness is
        // edge-triggered on some platforms, and a blocking read after an
        // instant-exit child can stall teardown. All readers below treat
        // EAGAIN as "drained for now".
        const int flags = fcntl(m_master, F_GETFL, 0);
        if (flags >= 0) (void)fcntl(m_master, F_SETFL, flags | O_NONBLOCK);
    }
    if (m_pid == 0) {
        // Child: new session, environment, exec shell.
        setsid();
        for (const QByteArray &key : secretKeys) unsetenv(key.constData());
        if (hadLdPath) setenv("LD_LIBRARY_PATH", ldPath.constData(), 1);
        else unsetenv("LD_LIBRARY_PATH");
        if (hadPreload) setenv("LD_PRELOAD", preload.constData(), 1);
        else unsetenv("LD_PRELOAD");
        if (!workdir.isEmpty()) (void)chdir(workdir.toUtf8().constData());
        setenv("TERM", "xterm-256color", 1);
        QByteArray prog = program.toUtf8();
        QList<QByteArray> argBytes{prog};
        for (const QString &a : args) argBytes.append(a.toUtf8());
        QList<char *> argv;
        for (auto &b : argBytes) argv.append(b.data());
        argv.append(nullptr);
        execvp(prog.constData(), argv.data());
        _exit(127);
    }
    m_notifier = new QSocketNotifier(m_master, QSocketNotifier::Read, this);
    connect(m_notifier, &QSocketNotifier::activated, this, &PtyProcess::onReadyRead);
    m_poll->start();
    return true;
#endif
}

void PtyProcess::write(const QByteArray &data) {
#ifdef Q_OS_WIN
    if (m_process && isRunning() && !data.isEmpty()) m_process->write(data);
#else
    if (m_master >= 0 && !data.isEmpty()) ::write(m_master, data.constData(), data.size()); // NOLINT
#endif
}

void PtyProcess::resize(int rows, int cols) {
#ifdef Q_OS_WIN
    Q_UNUSED(rows);
    Q_UNUSED(cols);
#else
    if (m_master < 0) return;
    winsize ws{};
    ws.ws_row = static_cast<unsigned short>(rows);
    ws.ws_col = static_cast<unsigned short>(cols);
    ioctl(m_master, TIOCSWINSZ, &ws); // NOLINT
#endif
}

void PtyProcess::stop() {
    m_poll->stop();
    if (m_notifier) {
        m_notifier->setEnabled(false);
        m_notifier->deleteLater();
        m_notifier = nullptr;
    }
#ifdef Q_OS_WIN
    if (m_process && m_process->state() != QProcess::NotRunning) {
        m_process->kill();
        m_process->waitForFinished(3000);
    }
    m_pid = -1;
    m_master = -1;
#else
    if (m_pid > 0) {
        kill(m_pid, SIGKILL);
        // Bounded reap: an unbounded waitpid here wedged UI teardown for the
        // full test timeout on macOS CI. SIGKILLed children die promptly; if
        // reaping still fails, warn and move on instead of hanging forever.
        // ECHILD (already reaped elsewhere) counts as done, not as failure.
        int status = 0;
        pid_t reaped = 0;
        QElapsedTimer deadline;
        deadline.start();
        while (deadline.elapsed() < 5000 && reaped <= 0) {
            reaped = waitpid(m_pid, &status, WNOHANG);
            if (reaped < 0 && errno == ECHILD) break;
            if (reaped <= 0) QThread::msleep(10);
        }
        if (reaped != m_pid && !(reaped < 0 && errno == ECHILD))
            qWarning() << "PtyProcess::stop: child did not exit after SIGKILL";
        drainOutput();
        m_pid = -1;
    }
    if (m_master >= 0) {
        ::close(m_master);
        m_master = -1;
    }
#endif
}

bool PtyProcess::isRunning() const {
#ifdef Q_OS_WIN
    return m_process && m_process->state() != QProcess::NotRunning;
#else
    return m_pid > 0;
#endif
}

void PtyProcess::onReadyRead() {
#ifdef Q_OS_WIN
    return;
#else
    // The master is O_NONBLOCK (see start()): read until EAGAIN. Only a
    // real EOF/error (slave gone and buffer empty) disables the notifier;
    // EAGAIN just means "drained for now".
    for (int i = 0; i < 16; ++i) {
        char buf[4096];
        const ssize_t n = ::read(m_master, buf, sizeof(buf));
        if (n > 0) {
            emit output(QByteArray(buf, n));
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
        if (m_notifier) m_notifier->setEnabled(false);
        return;
    }
#endif
}

void PtyProcess::pollExit() {
#ifdef Q_OS_WIN
    return;
#else
    if (m_pid <= 0) return;
    int status = 0;
    const pid_t r = waitpid(m_pid, &status, WNOHANG);
    if (r == m_pid || (r < 0 && errno == ECHILD)) {
        // ECHILD: someone else already reaped the child; still ours to
        // close out (drain first, then report).
        const int code = (r == m_pid && WIFEXITED(status)) ? WEXITSTATUS(status) : 128;
        m_pid = -1;
        m_poll->stop();
        drainOutput(); // instant-exit children can leave bytes the
        emit finished(code); // readiness notifier never delivered
    }
#endif
}

// Read whatever is still buffered without blocking: the readiness
// notifier is edge-triggered on some platforms, and an exit racing it can
// leave a fast child’s output unread (observed with instant-exit commands
// on macOS). Pure read-until-EAGAIN: no FIONREAD, whose post-exit behavior
// varies across kernels.
void PtyProcess::drainOutput() {
#ifndef Q_OS_WIN
    if (m_master < 0) return;
    for (int i = 0; i < 64; ++i) {
        char buf[4096];
        const ssize_t n = ::read(m_master, buf, sizeof(buf));
        if (n > 0) {
            emit output(QByteArray(buf, n));
            continue;
        }
        return; // EAGAIN, EINTR, EIO or EOF: nothing more to take
    }
#endif
}
