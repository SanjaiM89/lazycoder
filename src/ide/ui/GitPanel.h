#pragma once
#include <QAbstractButton>
#include <QStringList>
#include <QWidget>

// VSCodium-style Source Control: branch + pull/push, commit box, Changes and
// Staged Changes lists with per-file stage/unstage/discard and click-to-diff.
// Wraps CLI git via QProcess (same approach as VS Code's built-in git
// extension, minus libgit2 for now). Emits changed() after every mutation so
// the explorer decorations stay in sync.
class GitPanel : public QWidget {
    Q_OBJECT
public:
    explicit GitPanel(QWidget *parent = nullptr);
    void setRoot(const QString &path);
    void refresh();

protected:
    void showEvent(QShowEvent *event) override;

signals:
    void changed();

private slots:
    void stageAll();
    void initRepository();
    void commit();
    void pull();
    void push();
    void sync();
    void onFileClicked(class QListWidgetItem *item);

private:
    struct RowInfo {
        QString path; // absolute
        bool staged = false;
    };
    bool runGitOk(const QStringList &args, QString *output);
    // Run git with a spinner and live output so slow operations are visible.
    bool runGitVisible(const QStringList &args, const QString &busyLabel);
    void setBusy(bool on, const QString &what = QString());
    void appendBusyLine(const QString &line);
    QList<QAbstractButton *> busyButtons() const;
    QString runGit(const QStringList &args);
    bool isRepo();
    void rebuildLists(const QString &porcelain);
    void setStatus(const QString &text);
    // Theme-aware stylesheet for this panel, cached per active theme.
    QString scmStyleSheet() const;
    QListWidgetItem *addFileRow(class QListWidget *list, const QString &badge,
                                const QColor &color, const QString &relPath,
                                const QString &absPath, bool staged);
    void openDiff(const QString &absPath, bool staged);

    QString m_root;
    class QWidget *m_header = nullptr;
    class QWidget *m_commitBox = nullptr;
    class QWidget *m_emptyState = nullptr;
    class QLabel *m_emptyTitle = nullptr;
    class QLabel *m_emptyText = nullptr;
    class QPushButton *m_initButton = nullptr;
    class QLabel *m_branchLabel = nullptr;
    class QLabel *m_statusLabel = nullptr;
    mutable QString m_sheetCache;
    mutable QString m_sheetForTheme;
    class QPlainTextEdit *m_message = nullptr;
    class QCheckBox *m_amend = nullptr;
    class QPushButton *m_commitButton = nullptr;
    class QLabel *m_branchCount = nullptr;
    class QToolButton *m_syncButton = nullptr;
    class QToolButton *m_pullButton = nullptr;
    class QToolButton *m_pushButton = nullptr;
    class QToolButton *m_refreshButton = nullptr;
    class QLabel *m_busyLabel = nullptr;
    class ToolSweep *m_spinner = nullptr;
    bool m_busy = false;
    bool m_hasStaged = false;
    QStringList m_busyLines;
    class QToolButton *m_stageAllButton = nullptr;
    class QLabel *m_changesHeaderCount = nullptr;
    class QWidget *m_stagedHead = nullptr;
    class QLabel *m_stagedHeaderCount = nullptr;
    class QWidget *m_changesHead = nullptr;
    class QListWidget *m_changes = nullptr;
    class QLabel *m_stagedHeader = nullptr;
    class QListWidget *m_staged = nullptr;
    class QWidget *m_actions = nullptr;
};
