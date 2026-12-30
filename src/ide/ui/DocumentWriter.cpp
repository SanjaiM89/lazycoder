#include "ide/ui/DocumentWriter.h"

#include <QAtomicInt>
#include <QElapsedTimer>
#include <QFile>
#include <QMutex>
#include <QSaveFile>
#include <QMutexLocker>
#include <QRunnable>
#include <QThreadPool>
#include <QTextBlock>
#include <QTextDocument>
#include <QWaitCondition>

namespace {

// Encode and write off the GUI thread. The document text is snapshotted by the
// caller on the GUI thread (touching a QTextDocument from a worker is not
// safe), so this only ever reads its own immutable copy.
class SaveTask final : public QRunnable {
public:
    SaveTask(DocumentWriter *owner, QString path, QString text)
        : m_owner(owner), m_path(std::move(path)), m_text(std::move(text)) {
        setAutoDelete(true);
    }

    void run() override {
        QString error;
        bool ok = false;
        {
            QSaveFile file(m_path);
            if (!file.open(QIODevice::WriteOnly)) {
                error = file.errorString();
            } else {
                ok = true;
                // Encode in slices so peak memory stays bounded rather than
                // allocating one UTF-8 copy of the whole document at once.
                const qsizetype step = 4096;
                for (qsizetype i = 0; i < m_text.size(); i += step) {
                    const qsizetype n = qMin(step, m_text.size() - i);
                    const QByteArray chunk = m_text.mid(i, n).toUtf8();
                    if (file.write(chunk) != chunk.size()) {
                        ok = false;
                        error = file.errorString();
                        break;
                    }
                }
                if (ok && !file.commit()) { ok = false; error = file.errorString(); }
            }
        }
        m_text.clear();
        m_text.squeeze();
        m_owner->reportFromWorker(m_path, ok, error);
    }

private:
    DocumentWriter *m_owner;
    QString m_path;
    QString m_text;
};

} // namespace

struct DocumentWriter::State {
    QThreadPool pool;
    QAtomicInt running{0};
    QMutex mutex;
    QWaitCondition done;
    bool ok = false;
    QString error;
};

DocumentWriter::DocumentWriter(QObject *parent) : QObject(parent), m_state(new State) {}

DocumentWriter::~DocumentWriter() {
    m_state->pool.waitForDone();
}

bool DocumentWriter::busy() const {
    return m_state->running.loadAcquire() != 0;
}

void DocumentWriter::saveAsync(const QString &path, const QTextDocument *doc) {
    if (!doc || m_state->running.loadAcquire()) return;
    // Snapshot on the GUI thread, where touching the document is safe.
    QString text;
    text.reserve(doc->characterCount());
    QTextBlock block = doc->begin();
    while (block.isValid()) {
        text += block.text();
        if (block.next().isValid()) text += QLatin1Char('\n');
        block = block.next();
    }
    m_state->running.storeRelease(1);
    m_state->pool.start(new SaveTask(this, path, std::move(text)));
}

// Called on the worker; marshal the result back to the GUI thread.
void DocumentWriter::reportFromWorker(const QString &path, bool ok, const QString &error) {
    QMetaObject::invokeMethod(this, [this, path, ok, error] {
        {
            QMutexLocker locker(&m_state->mutex);
            m_state->ok = ok;
            m_state->error = error;
        }
        m_state->done.wakeAll();
        m_state->running.storeRelease(0);
        emit finished(path, ok, error);
    }, Qt::QueuedConnection);
}

bool DocumentWriter::waitForFinished(int msecs) {
    QElapsedTimer timer;
    timer.start();
    QMutexLocker locker(&m_state->mutex);
    while (m_state->running.loadAcquire() != 0) {
        const qint64 remaining = msecs < 0 ? -1 : msecs - timer.elapsed();
        if (remaining == 0) return false;
        // wait() with a negative timeout blocks indefinitely.
        if (!m_state->done.wait(&m_state->mutex,
                                 remaining < 0 ? QDeadlineTimer(QDeadlineTimer::Forever)
                                                : QDeadlineTimer(remaining)))
            return false;
    }
    return m_state->ok;
}
