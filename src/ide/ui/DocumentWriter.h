#pragma once
#include <QObject>
#include <QString>
#include <QFutureWatcher>
#include <memory>

class QTextDocument;

// Serialising a large document on the GUI thread blocked the editor for tens of
// seconds (measured 38s for a 100MB file): every block is converted back to
// UTF-8 and written. The encoding runs on a worker thread from a detached copy
// of the document, so typing and scrolling stay responsive while a save is in
// flight.
//
// The document is cloned before handing it to the worker, because Qt forbids
// reading a QTextDocument from another thread once the GUI may modify it.
class DocumentWriter final : public QObject {
    Q_OBJECT
public:
    explicit DocumentWriter(QObject *parent = nullptr);
    ~DocumentWriter() override;

    // Starts a background save of `doc` to `path`. Returns immediately. The
    // `finished` signal reports success or the failure reason.
    void saveAsync(const QString &path, const QTextDocument *doc);
    bool busy() const;
    // Wait for the in-flight save (used by tests and shutdown).
    bool waitForFinished(int msecs = -1);

    // Invoked on the worker thread by SaveTask; re-posts to the GUI thread.
    // Public only because SaveTask lives in this translation unit's anonymous
    // namespace; not part of the editor-facing API.
    void reportFromWorker(const QString &path, bool ok, const QString &error);


signals:
    void finished(const QString &path, bool ok, const QString &error);

private:
    struct State;
    std::unique_ptr<State> m_state;
};
