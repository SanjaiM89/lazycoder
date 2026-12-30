#include "ide/ui/GitPanel.h"
#include "ide/core/ChildEnv.h"
#include "ide/ui/DiffViewer.h"
#include "ide/ui/Icons.h"
#include "ide/ui/GitStatus.h"
#include "ide/ui/Theme.h"
#include "ide/ui/ThemeManager.h"
#include "ide/ui/ToolSweep.h"
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPainter>
#include <QStyleOption>
#include <QAbstractButton>
#include <QProcess>
#include <QPushButton>
#include <QToolButton>
#include <QShowEvent>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QShortcut>

namespace {

class ElidedLabel : public QLabel {
public:
    explicit ElidedLabel(QWidget *parent = nullptr) : QLabel(parent) {}
    Qt::TextElideMode elideMode = Qt::ElideRight;

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        QStyleOption option;
        option.initFrom(this);
        painter.setPen(option.palette.color(QPalette::WindowText));
        painter.setFont(font());
        const QRect area = contentsRect();
        const QString shown = fontMetrics().elidedText(text(), elideMode, area.width());
        painter.drawText(area, int(Qt::AlignVCenter | Qt::AlignLeft), shown);
    }
};

} // namespace

// The Source Control view follows the active theme rather than carrying its own
// palette, so switching theme restyles it with everything else. Built once per
// (theme) and rebuilt on themeChanged.
QString GitPanel::scmStyleSheet() const {
    const QString key = ThemeManager::instance().themeId();
    if (m_sheetForTheme == key && !m_sheetCache.isEmpty()) return m_sheetCache;
    const ThemeManager &t = ThemeManager::instance();
    auto N = [&t](const QString &k) { return t.color(k).name(); };
    QString s;
    s += QStringLiteral("#scmView { background: transparent; }\n");
    s += QStringLiteral("#scmView QLabel { color: %1; background: transparent; font-size: 12px; }\n")
             .arg(N(ThemeKeys::text));
    s += QStringLiteral("#scmView QLabel#branchLabel { font-weight: 600; font-size: 12px; }\n");
    s += QStringLiteral("#scmView QLabel#scmBranchCount, #scmView QLabel#scmPath { color: %1; font-size: 11px; }\n")
             .arg(N(ThemeKeys::secondaryText));
    s += QStringLiteral("#scmView QLabel#scmGroupTitle { color: %1; font-size: 11px; font-weight: 700; }\n")
             .arg(N(ThemeKeys::text));
    s += QStringLiteral("#scmView QLabel#scmChevron { color: %1; font-size: 10px; }\n")
             .arg(N(ThemeKeys::secondaryText));
    s += QStringLiteral("#scmView QLabel#count { color: %1; font-size: 11px; background: %2; border-radius: 8px; padding: 0 6px; }\n")
             .arg(N(ThemeKeys::secondaryText), N(ThemeKeys::buttonBackground));
    s += QStringLiteral("#scmView QLabel#scmBusy { color: %1; font-size: 11px; padding: 2px 10px; }\n")
             .arg(N(ThemeKeys::secondaryText));
    s += QStringLiteral("#scmView QLabel#scmEmptyTitle { color: %1; font-size: 13px; font-weight: 600; }\n")
             .arg(N(ThemeKeys::text));
    s += QStringLiteral("#scmView QLabel#scmEmptyText { color: %1; font-size: 12px; }\n")
             .arg(N(ThemeKeys::secondaryText));
    s += QStringLiteral("#scmView QToolButton { border: 0; background: transparent; color: %1; padding: 2px; border-radius: 5px; }\n")
             .arg(N(ThemeKeys::text));
    s += QStringLiteral("#scmView QToolButton:hover { background: %1; }\n").arg(N(ThemeKeys::sidebarHover));
    s += QStringLiteral("#scmView QToolButton:disabled { color: %1; }\n").arg(N(ThemeKeys::disabledText));
    s += QStringLiteral("#scmView QPushButton { padding: 3px 8px; border: 1px solid %1; background: transparent; color: %2; font-size: 12px; border-radius: 6px; }\n")
             .arg(N(ThemeKeys::border), N(ThemeKeys::text));
    s += QStringLiteral("#scmView QPushButton:hover { background: %1; }\n").arg(N(ThemeKeys::sidebarHover));
    s += QStringLiteral("#scmView QPushButton#scmCommitButton, #scmView QPushButton#scmInitButton { background: %1; color: %2; border: none; border-radius: 6px; padding: 5px 16px; font-weight: 600; font-size: 12px; }\n")
             .arg(N(ThemeKeys::accent), N(ThemeKeys::accentForeground));
    s += QStringLiteral("#scmView QPushButton#scmCommitButton:hover, #scmView QPushButton#scmInitButton:hover { background: %1; }\n")
             .arg(N(ThemeKeys::accentHover));
    s += QStringLiteral("#scmView QPushButton#scmCommitButton:disabled { background: %1; color: %2; }\n")
             .arg(N(ThemeKeys::buttonBackground), N(ThemeKeys::disabledText));
    s += QStringLiteral("#scmView QPushButton#scmRowAction { padding: 0; border: none; background: transparent; border-radius: 4px; }\n");
    s += QStringLiteral("#scmView QPushButton#scmRowAction:hover { background: %1; }\n").arg(N(ThemeKeys::sidebarHover));
    s += QStringLiteral("#scmView QListWidget { background: transparent; border: 0; outline: 0; padding: 0; }\n");
    s += QStringLiteral("#scmView QListWidget::item { border: 0; padding: 0; margin: 0; background: transparent; color: %1; }\n")
             .arg(N(ThemeKeys::treeForeground));
    s += QStringLiteral("#scmView QListWidget::item:hover { background: %1; }\n").arg(N(ThemeKeys::treeHover));
    s += QStringLiteral("#scmView QListWidget::item:selected { background: %1; color: %2; }\n")
             .arg(N(ThemeKeys::treeSelected), N(ThemeKeys::accentForeground));
    s += QStringLiteral("#scmView QPlainTextEdit { background: %1; color: %2; border: 1px solid %3; border-radius: 6px; padding: 6px 8px; font-size: 12px; }\n")
             .arg(N(ThemeKeys::inputBackground), N(ThemeKeys::inputForeground), N(ThemeKeys::inputBorder));
    s += QStringLiteral("#scmView QPlainTextEdit:focus { border-color: %1; }\n").arg(N(ThemeKeys::inputFocus));
    s += QStringLiteral("#scmView QCheckBox { color: %1; font-size: 12px; spacing: 5px; }\n").arg(N(ThemeKeys::text));
    s += QStringLiteral("#scmView QCheckBox::indicator { width: 14px; height: 14px; border: 1px solid %1; border-radius: 3px; background: %2; }\n").arg(N(ThemeKeys::border), N(ThemeKeys::inputBackground));
    s += QStringLiteral("#scmView QCheckBox::indicator:checked { background: %1; border-color: %1; }\n").arg(N(ThemeKeys::accent));
    s += QStringLiteral("#scmStatus { color: %1; background: transparent; font-size: 11px; border-top: 1px solid %2; padding: 4px 10px; }\n")
             .arg(N(ThemeKeys::secondaryText), N(ThemeKeys::divider));
    m_sheetCache = s;
    m_sheetForTheme = key;
    return s;
}

GitPanel::GitPanel(QWidget *parent) : QWidget(parent) {
    setObjectName(QStringLiteral("scmView"));
    auto *l = new QVBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(0);
    setStyleSheet(scmStyleSheet());

    // Provider header, mirroring VS Code's SCM view: branch, then compact
    // sync/pull/push/refresh actions.
    m_header = new QWidget(this);
    m_header->setObjectName(QStringLiteral("scmProviderHeader"));
    auto *hl = new QHBoxLayout(m_header);
    hl->setContentsMargins(10, 6, 8, 4);
    hl->setSpacing(3);
    auto *branchIcon = new QLabel(m_header);
    branchIcon->setObjectName(QStringLiteral("scmBranchIcon"));
    branchIcon->setPixmap(iconFor(QStringLiteral("git")).pixmap(14, 14));
    hl->addWidget(branchIcon);
    m_branchLabel = new ElidedLabel(m_header);
    m_branchLabel->setObjectName(QStringLiteral("branchLabel"));
    m_branchLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_branchLabel->setMinimumWidth(40);
    hl->addWidget(m_branchLabel, 1);
    m_branchCount = new QLabel(m_header);
    m_branchCount->setObjectName(QStringLiteral("scmBranchCount"));
    m_branchCount->hide();
    hl->addWidget(m_branchCount);

    auto addAction = [this, hl](const QString &text, const QIcon &icon, const QString &tip,
                                void (GitPanel::*slot)()) {
        auto *b = new QToolButton(m_header);
        b->setObjectName(QStringLiteral("scmHeaderAction"));
        if (!text.isEmpty()) b->setText(text);
        if (!icon.isNull()) {
            b->setIcon(icon);
            b->setIconSize(QSize(15, 15));
        }
        b->setToolTip(tip);
        b->setAutoRaise(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setFixedHeight(24);
        if (!text.isEmpty()) b->setMinimumWidth(36);
        else b->setFixedWidth(24);
        hl->addWidget(b);
        connect(b, &QToolButton::clicked, this, slot);
        return b;
    };
    m_syncButton = addAction(QStringLiteral("Sync"), QIcon(), QStringLiteral("Sync Changes (Pull then Push)"),
                             &GitPanel::sync);
    m_pullButton = addAction(QString(), iconFor(QStringLiteral("arrow-down")), QStringLiteral("Pull"),
                             &GitPanel::pull);
    m_pushButton = addAction(QString(), iconFor(QStringLiteral("arrow-up")), QStringLiteral("Push"),
                             &GitPanel::push);
    m_refreshButton = addAction(QString(), iconFor(QStringLiteral("refresh")),
                                QStringLiteral("Refresh Source Control"), &GitPanel::refresh);
    l->addWidget(m_header);

    // Commit box: message first, then Amend + primary Commit button.
    m_commitBox = new QWidget(this);
    m_commitBox->setObjectName(QStringLiteral("scmCommitBox"));
    auto *cbl = new QVBoxLayout(m_commitBox);
    cbl->setContentsMargins(0, 0, 0, 0);
    cbl->setSpacing(0);
    auto *inputWrap = new QWidget(m_commitBox);
    auto *iw = new QVBoxLayout(inputWrap);
    iw->setContentsMargins(10, 2, 10, 4);
    iw->setSpacing(0);
    m_message = new QPlainTextEdit(inputWrap);
    m_message->setObjectName(QStringLiteral("scmMessageInput"));
    m_message->setPlaceholderText(QStringLiteral("Message (Ctrl+Enter to commit)"));
    m_message->setFixedHeight(64);
    m_message->setTabChangesFocus(true);
    iw->addWidget(m_message);
    cbl->addWidget(inputWrap);
    auto *commitShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), m_message);
    commitShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(commitShortcut, &QShortcut::activated, this, &GitPanel::commit);

    auto *commitRow = new QWidget(m_commitBox);
    auto *cl = new QHBoxLayout(commitRow);
    cl->setContentsMargins(10, 0, 10, 6);
    cl->setSpacing(6);
    m_amend = new QCheckBox(QStringLiteral("Amend"), commitRow);
    m_amend->setObjectName(QStringLiteral("scmAmend"));
    m_amend->setToolTip(QStringLiteral("Amend the previous commit"));
    m_commitButton = new QPushButton(QStringLiteral("Commit"), commitRow);
    m_commitButton->setObjectName(QStringLiteral("scmCommitButton"));
    m_commitButton->setToolTip(QStringLiteral("Commit (Ctrl+Enter)"));
    m_commitButton->setCursor(Qt::PointingHandCursor);
    m_commitButton->setMinimumHeight(28);
    cl->addWidget(m_amend);
    cl->addStretch(1);
    cl->addWidget(m_commitButton);
    cbl->addWidget(commitRow);
    connect(m_commitButton, &QPushButton::clicked, this, &GitPanel::commit);

    m_busyLabel = new QLabel(m_commitBox);
    m_busyLabel->setObjectName(QStringLiteral("scmBusy"));
    m_busyLabel->setWordWrap(true);
    m_busyLabel->hide();
    m_spinner = new ToolSweep(m_busyLabel);
    m_spinner->hide();
    cbl->addWidget(m_busyLabel);
    l->addWidget(m_commitBox);

    m_actions = new QWidget(this);
    auto *al = new QVBoxLayout(m_actions);
    al->setContentsMargins(0, 0, 0, 0);
    al->setSpacing(0);

    auto makeGroupHead = [this, al](const QString &title, const QString &objectName) {
        auto *head = new QWidget(m_actions);
        head->setObjectName(objectName);
        auto *lay = new QHBoxLayout(head);
        lay->setContentsMargins(10, 6, 6, 2);
        lay->setSpacing(4);
        auto *chevron = new QLabel(head);
        chevron->setObjectName(QStringLiteral("scmChevron"));
        chevron->setText(QStringLiteral("\u25be"));
        auto *label = new QLabel(title, head);
        label->setObjectName(QStringLiteral("scmGroupTitle"));
        auto *count = new QLabel(head);
        count->setObjectName(QStringLiteral("count"));
        count->hide();
        lay->addWidget(chevron);
        lay->addWidget(label);
        lay->addWidget(count);
        lay->addStretch(1);
        al->addWidget(head);
        return head;
    };
    m_changesHead = makeGroupHead(QStringLiteral("CHANGES"), QStringLiteral("changesHead"));
    m_changesHeaderCount = m_changesHead->findChild<QLabel *>(QStringLiteral("count"));
    m_stageAllButton = new QToolButton(m_changesHead);
    m_stageAllButton->setObjectName(QStringLiteral("scmStageAllButton"));
    m_stageAllButton->setIcon(iconFor(QStringLiteral("plus")));
    m_stageAllButton->setIconSize(QSize(14, 14));
    m_stageAllButton->setToolTip(QStringLiteral("Stage All Changes"));
    m_stageAllButton->setCursor(Qt::PointingHandCursor);
    m_stageAllButton->setFixedSize(22, 22);
    if (auto *lay = qobject_cast<QHBoxLayout *>(m_changesHead->layout()))
        lay->addWidget(m_stageAllButton);
    connect(m_stageAllButton, &QToolButton::clicked, this, &GitPanel::stageAll);

    m_changes = new QListWidget(m_actions);
    m_changes->setObjectName(QStringLiteral("changesList"));
    m_changes->setFrameShape(QFrame::NoFrame);
    m_changes->setSpacing(0);
    m_changes->setMouseTracking(true);
    m_changes->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_changes->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_changes->setSelectionMode(QAbstractItemView::SingleSelection);
    al->addWidget(m_changes);

    m_stagedHead = makeGroupHead(QStringLiteral("STAGED CHANGES"), QStringLiteral("stagedHead"));
    m_stagedHeaderCount = m_stagedHead->findChild<QLabel *>(QStringLiteral("count"));
    m_staged = new QListWidget(m_actions);
    m_staged->setObjectName(QStringLiteral("stagedList"));
    m_staged->setFrameShape(QFrame::NoFrame);
    m_staged->setSpacing(0);
    m_staged->setMouseTracking(true);
    m_staged->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_staged->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_staged->setSelectionMode(QAbstractItemView::SingleSelection);
    al->addWidget(m_stagedHead);
    al->addWidget(m_staged);
    al->addStretch(1);
    l->addWidget(m_actions, 1);

    // Empty state for folders that are not a Git repository (VS Code shows
    // the same explanation and Initialize Repository action).
    m_emptyState = new QWidget(this);
    m_emptyState->setObjectName(QStringLiteral("scmEmptyState"));
    auto *emptyLayout = new QVBoxLayout(m_emptyState);
    emptyLayout->setContentsMargins(24, 28, 24, 24);
    emptyLayout->setSpacing(8);
    auto *emptyIcon = new QLabel(m_emptyState);
    emptyIcon->setObjectName(QStringLiteral("scmEmptyIcon"));
    emptyIcon->setPixmap(iconFor(QStringLiteral("git")).pixmap(28, 28));
    emptyLayout->addWidget(emptyIcon, 0, Qt::AlignHCenter);
    m_emptyTitle = new QLabel(m_emptyState);
    m_emptyTitle->setObjectName(QStringLiteral("scmEmptyTitle"));
    m_emptyTitle->setAlignment(Qt::AlignCenter);
    emptyLayout->addWidget(m_emptyTitle);
    m_emptyText = new QLabel(m_emptyState);
    m_emptyText->setObjectName(QStringLiteral("scmEmptyText"));
    m_emptyText->setWordWrap(true);
    m_emptyText->setAlignment(Qt::AlignHCenter);
    emptyLayout->addWidget(m_emptyText);
    m_initButton = new QPushButton(QStringLiteral("Initialize Repository"), m_emptyState);
    m_initButton->setObjectName(QStringLiteral("scmInitButton"));
    m_initButton->setCursor(Qt::PointingHandCursor);
    m_initButton->setMinimumHeight(28);
    emptyLayout->addWidget(m_initButton, 0, Qt::AlignHCenter);
    emptyLayout->addStretch(1);
    connect(m_initButton, &QPushButton::clicked, this, &GitPanel::initRepository);
    l->addWidget(m_emptyState, 1);
    m_emptyState->hide();

    m_statusLabel = new QLabel(this);
    m_statusLabel->setObjectName(QStringLiteral("scmStatus"));
    m_statusLabel->setWordWrap(true);
    l->addWidget(m_statusLabel);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
        setStyleSheet(scmStyleSheet());
    });

    m_commitButton->setEnabled(false);
    m_amend->setEnabled(false);
    connect(m_changes, &QListWidget::itemClicked, this, &GitPanel::onFileClicked);
    connect(m_staged, &QListWidget::itemClicked, this, &GitPanel::onFileClicked);
}

void GitPanel::setRoot(const QString &path) {
    m_root = path;
}

void GitPanel::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    refresh();
}

bool GitPanel::runGitOk(const QStringList &args, QString *output) {
    QProcess p;
    p.setProcessEnvironment(ChildEnv::sanitized());
    p.setWorkingDirectory(m_root);
    p.start(QStringLiteral("git"), args);
    if (!p.waitForFinished(60000)) {
        p.kill();
        p.waitForFinished(2000);
        if (output) *output = QStringLiteral("git timed out after 60s");
        return false;
    }
    // git reports failures and most progress on stderr. Reading only stdout
    // discarded exactly the text that explains why a commit failed, which is
    // why the panel used to say only "Commit failed."
    QString all = QString::fromUtf8(p.readAllStandardOutput());
    const QString err = QString::fromUtf8(p.readAllStandardError());
    if (!err.trimmed().isEmpty())
        all = all.trimmed().isEmpty() ? err.trimmed()
                                      : all.trimmed() + QLatin1Char('\n') + err.trimmed();
    if (output) *output = all.trimmed();
    return p.exitCode() == 0;
}

// Run a git command with the UI kept alive: the panel shows a spinner and the
// output as it arrives, so a slow push/pull is visibly running rather than
// looking frozen.
bool GitPanel::runGitVisible(const QStringList &args, const QString &busyLabel) {
    auto *p = new QProcess(this);
    p->setProcessEnvironment(ChildEnv::sanitized());
    p->setWorkingDirectory(m_root);

    setBusy(true, busyLabel);
    auto *buffer = new QString;
    auto *appended = new QString;
    connect(p, &QProcess::readyReadStandardOutput, p, [this, p, buffer, appended] {
        buffer->append(QString::fromUtf8(p->readAllStandardOutput()));
        QStringList lines = buffer->split(QLatin1Char('\n'));
        buffer->clear();
        for (qsizetype i = 0; i < lines.size() - 1; ++i) {
            const QString line = lines.at(i);
            *appended += line + QLatin1Char('\n');
            appendBusyLine(line);
        }
        *buffer = lines.isEmpty() ? QString() : lines.last();
    });
    connect(p, &QProcess::readyReadStandardError, p, [this, p, buffer, appended] {
        buffer->append(QString::fromUtf8(p->readAllStandardError()));
        QStringList lines = buffer->split(QLatin1Char('\n'));
        buffer->clear();
        for (qsizetype i = 0; i < lines.size() - 1; ++i) {
            const QString line = lines.at(i);
            *appended += line + QLatin1Char('\n');
            appendBusyLine(line);
        }
        *buffer = lines.isEmpty() ? QString() : lines.last();
    });

    p->start(QStringLiteral("git"), args);
    p->waitForFinished(120000);

    QString tail = QString::fromUtf8(p->readAllStandardError());
    if (tail.trimmed().isEmpty()) tail = QString::fromUtf8(p->readAllStandardOutput());
    const bool ok = p->exitCode() == 0;
    QString report = (appended ? *appended : QString()).trimmed();
    if (!tail.trimmed().isEmpty() && !report.contains(tail.trimmed()))
        report = report.isEmpty() ? tail.trimmed()
                                  : report + QLatin1Char('\n') + tail.trimmed();
    delete appended;
    delete buffer;

    setBusy(false);
    setStatus(report.isEmpty() ? (ok ? QStringLiteral("Done.") : QStringLiteral("Failed."))
                              : report);
    p->deleteLater();
    return ok;
}

void GitPanel::setBusy(bool on, const QString &what) {
    m_busy = on;
    if (m_busyLabel) {
        m_busyLabel->setVisible(on);
        if (on) m_busyLabel->setText(QStringLiteral("Running %1\u2026").arg(what));
    }
    for (QAbstractButton *b : busyButtons()) b->setEnabled(!on);
    if (m_spinner) {
        m_spinner->setVisible(on);
        if (on) m_spinner->start();
    }
    if (m_commitButton) m_commitButton->setEnabled(!on && m_hasStaged);
    if (m_amend) m_amend->setEnabled(!on && m_hasStaged);
}

void GitPanel::appendBusyLine(const QString &line) {
    if (!m_busyLabel || line.trimmed().isEmpty()) return;
    static constexpr int kMaxBusyLines = 12;
    m_busyLines.append(line.trimmed());
    while (m_busyLines.size() > kMaxBusyLines) m_busyLines.removeFirst();
    m_busyLabel->setText(m_busyLines.join(QLatin1Char('\n')));
}

QList<QAbstractButton *> GitPanel::busyButtons() const {
    return {m_syncButton, m_pullButton, m_pushButton, m_refreshButton, m_stageAllButton};
}

QString GitPanel::runGit(const QStringList &args) {
    QString out;
    runGitOk(args, &out);
    return out;
}

bool GitPanel::isRepo() {
    QString out;
    return runGitOk({QStringLiteral("rev-parse"), QStringLiteral("--is-inside-work-tree")}, &out)
        && out == QStringLiteral("true");
}

void GitPanel::setStatus(const QString &text) {
    m_statusLabel->setText(text);
}

void GitPanel::refresh() {
    m_changes->clear();
    m_staged->clear();
    auto showEmpty = [this](const QString &title, const QString &text, bool offerInit) {
        m_header->hide();
        m_commitBox->hide();
        m_actions->hide();
        m_statusLabel->hide();
        m_emptyTitle->setText(title);
        m_emptyText->setText(text);
        m_initButton->setVisible(offerInit);
        m_emptyState->show();
    };
    if (m_root.isEmpty()) {
        m_branchLabel->setText(QStringLiteral("—"));
        showEmpty(QStringLiteral("No folder open"),
                  QStringLiteral("Open a folder to use Source Control."), false);
        return;
    }
    const bool repo = isRepo();
    if (!repo) {
        m_branchLabel->setText(QStringLiteral("—"));
        showEmpty(QStringLiteral("No Git repository"),
                  QStringLiteral("The folder currently open doesn't have a Git repository. "
                                 "Initialize a repository to enable source control features."),
                  true);
        return;
    }
    m_emptyState->hide();
    m_header->show();
    m_commitBox->show();
    m_actions->show();
    m_statusLabel->show();
    // -unormal (not -uall): a working tree with build/ or node_modules/ can hold
    // tens of thousands of untracked files, and one widget row each made
    // refresh() quadratic (2000 files measured 4.8s) and froze the panel.
    // Git collapses untracked directories into a single entry.
    rebuildLists(runGit({QStringLiteral("-c"), QStringLiteral("core.quotepath=false"),
                         QStringLiteral("status"), QStringLiteral("--porcelain=v1"),
                         QStringLiteral("-b"), QStringLiteral("-unormal")}));
}

void GitPanel::initRepository() {
    if (m_root.isEmpty()) return;
    QString out;
    if (!runGitOk({QStringLiteral("init")}, &out)) setStatus(out);
    refresh();
    emit changed();
}

void GitPanel::rebuildLists(const QString &porcelain) {
    int changes = 0, staged = 0;
    bool truncated = false;
    // Each row is a widget tree (two buttons + two labels), so the cost per row
    // is real. Bounding it keeps refresh() fast on any working tree.
    static constexpr int kMaxRenderedRows = 300;
    m_branchLabel->setText(QStringLiteral("—"));
    QString branchName = QStringLiteral("HEAD");
    // Adding one row at a time re-lays out the whole list on every insert, so
    // freeze updates for the duration and lay out once at the end.
    m_changes->setUpdatesEnabled(false);
    m_staged->setUpdatesEnabled(false);
    for (const QString &rawLine : porcelain.split(QLatin1Char('\n'))) {
        QString line = rawLine;
        line.remove(QLatin1Char('\r'));
        if (line.startsWith(QStringLiteral("## "))) {
            // ## main...origin/main [ahead 2, behind 1]
            QString head = line.mid(3);
            const int dots = head.indexOf(QStringLiteral("..."));
            QString branch = dots >= 0 ? head.left(dots) : head;
            const int space = branch.lastIndexOf(QLatin1Char(' '));
            if (space >= 0) branch = branch.mid(space + 1); // "No commits yet on main"
            QString extra;
            const int aheadAt = head.indexOf(QStringLiteral("ahead "));
            if (aheadAt >= 0) extra += QStringLiteral(" ↑") + head.mid(aheadAt + 6).split(QLatin1Char(',')).first().split(QLatin1Char(']')).first().trimmed();
            const int behindAt = head.indexOf(QStringLiteral("behind "));
            if (behindAt >= 0) extra += QStringLiteral(" ↓") + head.mid(behindAt + 7).split(QLatin1Char(',')).first().split(QLatin1Char(']')).first().trimmed();
            branchName = branch;
            m_branchLabel->setText(branch + extra);
            m_branchLabel->setToolTip(branch + extra);
            continue;
        }
        if (line.size() < 4) continue;
        const QString code = line.left(2);
        QString path = line.mid(3);
        const int arrow = path.indexOf(QStringLiteral(" -> "));
        if (arrow >= 0) path = path.mid(arrow + 4);
        path = path.trimmed();
        if (path.isEmpty()) continue;
        const QString abs = QDir::cleanPath(m_root + QLatin1Char('/') + path);
        const QChar x = code.at(0), y = code.at(1);
        const bool hasStaged = (x != QLatin1Char(' ') && x != QLatin1Char('?') && x != QLatin1Char('!'));
        const bool hasUnstaged = (y != QLatin1Char(' ') && y != QLatin1Char('!'));
        const bool untracked = (x == QLatin1Char('?'));
        // Cap what the panel materialises. A working tree can hold thousands
        // of untracked files; one widget row each cost ~2.4ms and made the
        // panel unusable. The cap keeps refresh() bounded and the full list is
        // always available from git or the explorer.
        if (staged + changes >= kMaxRenderedRows) {
            if (!truncated) {
                truncated = true;
                setStatus(QStringLiteral("Showing the first %1 changes. "
                                         "Run git status for the complete list.")
                              .arg(kMaxRenderedRows));
            }
            continue;
        }
        if (hasStaged) {
            const QString stagedCode = QString(x) + QStringLiteral(" ");
            addFileRow(m_staged, QString(GitStatus::badgeFor(stagedCode)),
                       gitBadgeColor(stagedCode, isMonoTheme()), path, abs, true);
            ++staged;
        }
        if (hasUnstaged || untracked) {
            const QString workCode = untracked ? QStringLiteral("??") : QStringLiteral(" ") + QString(y);
            addFileRow(m_changes, QString(GitStatus::badgeFor(workCode)),
                       gitBadgeColor(workCode, isMonoTheme()), path, abs, false);
            ++changes;
        }
    }
    // VS Code shows the count as a muted badge beside the group title.
    if (m_message) {
        m_message->setPlaceholderText(QStringLiteral("Message (Ctrl+Enter to commit on '%1')").arg(branchName));
    }
    if (m_changesHeaderCount) {
        m_changesHeaderCount->setText(QString::number(changes));
        m_changesHeaderCount->setVisible(changes > 0);
    }
    if (m_stagedHeaderCount) {
        m_stagedHeaderCount->setText(QString::number(staged));
        m_stagedHeaderCount->setVisible(staged > 0);
    }
    const int rowHeight = 26;
    const int maxVisibleRows = 8;
    m_changes->setFixedHeight(changes > 0 ? qMin(changes, maxVisibleRows) * rowHeight + 2 : 0);
    m_staged->setFixedHeight(staged > 0 ? qMin(staged, maxVisibleRows) * rowHeight + 2 : 0);
    m_changes->setVisible(changes > 0);
    m_changesHead->setVisible(changes > 0);
    m_staged->setVisible(staged > 0);
    if (m_stagedHead) m_stagedHead->setVisible(staged > 0);
    // Commit applies to the staged set, so enable it exactly when something is
    // staged. The old code left it always-enabled, which produced an immediate
    // "Commit failed." with nothing staged.
    m_hasStaged = staged > 0;
    if (!m_busy) {
        m_commitButton->setEnabled(m_hasStaged);
        m_amend->setEnabled(m_hasStaged);
    }
    m_changes->setUpdatesEnabled(true);
    m_staged->setUpdatesEnabled(true);
    if (m_changes->layout()) m_changes->layout()->activate();
    if (m_staged->layout()) m_staged->layout()->activate();
    if (changes == 0 && staged == 0) setStatus(QStringLiteral("Working tree clean."));
}

// A readable word for the change state. Colour alone is not enough, and the
// badge letters (M/A/D/R/U) are too terse on their own.
static QString statusWordFor(const QString &badge) {
    if (badge.isEmpty() || badge == QStringLiteral("\u00b7")) return QStringLiteral("Modified");
    if (badge == QStringLiteral("M")) return QStringLiteral("Modified");
    if (badge == QStringLiteral("A")) return QStringLiteral("Added");
    if (badge == QStringLiteral("D")) return QStringLiteral("Deleted");
    if (badge == QStringLiteral("R")) return QStringLiteral("Renamed");
    if (badge == QStringLiteral("U") || badge == QStringLiteral("??"))
        return QStringLiteral("Untracked");
    return badge;
}

QListWidgetItem *GitPanel::addFileRow(QListWidget *list, const QString &badge, const QColor &color,
                                      const QString &relPath, const QString &absPath, bool staged) {
    auto *item = new QListWidgetItem(list);
    auto *row = new QWidget(list);
    row->setAttribute(Qt::WA_TranslucentBackground, true);
    auto *hl = new QHBoxLayout(row);
    hl->setContentsMargins(8, 0, 4, 0);
    hl->setSpacing(6);
    auto *mark = new QLabel(badge.isEmpty() ? QStringLiteral("·") : badge, row);
    mark->setObjectName(QStringLiteral("scmStatusBadge"));
    mark->setFixedWidth(14);
    mark->setAlignment(Qt::AlignCenter);
    QFont markFont = mark->font();
    markFont.setBold(true);
    markFont.setPixelSize(11);
    mark->setFont(markFont);
    if (color.isValid()) {
        mark->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(color.name()));
        mark->setToolTip(statusWordFor(badge));
    }
    auto *name = new ElidedLabel(row);
    name->setObjectName(QStringLiteral("scmPath"));
    name->setText(relPath);
    name->setToolTip(absPath);
    name->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    name->setMinimumWidth(20);
    name->elideMode = Qt::ElideMiddle;
    hl->addWidget(mark);
    hl->addWidget(name, 1);
    auto *act = new QPushButton(row);
    act->setObjectName(QStringLiteral("scmRowAction"));
    act->setIcon(iconFor(staged ? QStringLiteral("close") : QStringLiteral("plus")));
    act->setIconSize(QSize(12, 12));
    act->setToolTip(staged ? QStringLiteral("Unstage") : QStringLiteral("Stage"));
    act->setFixedSize(20, 20);
    act->setCursor(Qt::PointingHandCursor);
    connect(act, &QPushButton::clicked, this, [this, absPath, staged] {
        QString out;
        const bool ok = staged ? runGitOk({QStringLiteral("restore"), QStringLiteral("--staged"),
                                           QStringLiteral("--"), absPath}, &out)
                               : runGitOk({QStringLiteral("add"), QStringLiteral("--"), absPath}, &out);
        setStatus(ok ? QString() : out);
        refresh();
        emit changed();
    });
    hl->addWidget(act);
    if (!staged) {
        auto *discard = new QPushButton(row);
        discard->setObjectName(QStringLiteral("scmRowAction"));
        discard->setIcon(iconFor(QStringLiteral("trash")));
        discard->setIconSize(QSize(12, 12));
        discard->setToolTip(QStringLiteral("Discard changes"));
        discard->setFixedSize(20, 20);
        discard->setCursor(Qt::PointingHandCursor);
        connect(discard, &QPushButton::clicked, this, [this, absPath] {
            const bool tracked = QFileInfo(absPath).exists()
                && runGitOk({QStringLiteral("ls-files"), QStringLiteral("--error-unmatch"),
                             QStringLiteral("--"), absPath}, nullptr);
            if (tracked) {
                if (QMessageBox::question(this, QStringLiteral("Discard changes"),
                                          QStringLiteral("Throw away local changes to\n%1?").arg(absPath))
                    != QMessageBox::Yes)
                    return;
                QString out;
                if (!runGitOk({QStringLiteral("restore"), QStringLiteral("--"), absPath}, &out)) {
                    // Older git without restore: fall back to checkout.
                    if (!runGitOk({QStringLiteral("checkout"), QStringLiteral("--"), absPath}, &out)) {
                        setStatus(out);
                        return;
                    }
                }
            } else {
                if (QMessageBox::question(this, QStringLiteral("Delete untracked file"),
                                          QStringLiteral("Permanently delete\n%1?").arg(absPath))
                    != QMessageBox::Yes)
                    return;
                QFile::remove(absPath);
            }
            refresh();
            emit changed();
        });
        hl->addWidget(discard);
    }
    item->setData(Qt::UserRole, absPath);
    item->setData(Qt::UserRole + 1, staged);
    item->setSizeHint(QSize(0, 26));
    list->setItemWidget(item, row);
    return item;
}

void GitPanel::onFileClicked(QListWidgetItem *item) {
    if (!item) return;
    openDiff(item->data(Qt::UserRole).toString(), item->data(Qt::UserRole + 1).toBool());
}

void GitPanel::openDiff(const QString &absPath, bool staged) {
    if (absPath.isEmpty()) return;
    if (!QFileInfo(absPath).exists()) {
        setStatus(QStringLiteral("File no longer on disk."));
        return;
    }
    QFile f(absPath);
    if (f.size() > 500000) {
        setStatus(QStringLiteral("Too large to preview."));
        return;
    }
    const QString rel = QDir(m_root).relativeFilePath(absPath);
    QString head;
    runGitOk({QStringLiteral("show"), QStringLiteral("HEAD:") + rel}, &head);
    QString current;
    if (f.open(QIODevice::ReadOnly)) current = QString::fromUtf8(f.readAll().left(1000000));
    auto *dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(staged ? QStringLiteral("Staged: %1").arg(rel)
                                  : QStringLiteral("Changes: %1").arg(rel));
    dialog->resize(900, 600);
    auto *l = new QVBoxLayout(dialog);
    auto *diff = new DiffViewer(dialog);
    diff->setTexts(head, current, QStringLiteral("HEAD"), rel);
    l->addWidget(diff);
    dialog->show();
}

void GitPanel::stageAll() {
    QString out;
    if (!runGitOk({QStringLiteral("add"), QStringLiteral("-A")}, &out)) setStatus(out);
    else setStatus(QString());
    refresh();
    emit changed();
}

void GitPanel::commit() {
    const QString msg = m_message->toPlainText().trimmed();
    if (msg.isEmpty()) {
        setStatus(QStringLiteral("Write a commit message first."));
        return;
    }
    QStringList args{QStringLiteral("commit"), QStringLiteral("-m"), msg};
    if (m_amend->isChecked()) args.append(QStringLiteral("--amend"));
    // Run through the visible path so the spinner shows and git's own output
    // (which is on stderr) is surfaced instead of a bare "Commit failed.".
    if (!runGitVisible(args, QStringLiteral("git commit"))) {
        refresh();
        emit changed();
        return;
    }
    m_message->clear();
    refresh();
    emit changed();
}

void GitPanel::pull() {
    runGitVisible({QStringLiteral("pull"), QStringLiteral("--ff-only")},
                  QStringLiteral("git pull"));
    refresh();
    emit changed();
}

void GitPanel::push() {
    runGitVisible({QStringLiteral("push")}, QStringLiteral("git push"));
    refresh();
    emit changed();
}

void GitPanel::sync() {
    runGitVisible({QStringLiteral("pull"), QStringLiteral("--ff-only"),
                   QStringLiteral("&&"), QStringLiteral("push")},
                  QStringLiteral("git sync"));
    refresh();
    emit changed();
}
