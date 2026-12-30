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
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QAbstractButton>
#include <QProcess>
#include <QPushButton>
#include <QToolButton>
#include <QShowEvent>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QShortcut>

// The Source Control view follows the active theme rather than carrying its own
// palette, so switching theme restyles it with everything else. Built once per
// (theme) and rebuilt on themeChanged.
QString GitPanel::scmStyleSheet() const {
    const QString key = ThemeManager::instance().themeId();
    if (m_sheetForTheme == key && !m_sheetCache.isEmpty()) return m_sheetCache;
    const ThemeManager &t = ThemeManager::instance();
    auto N = [&t](const QString &k) { return t.color(k).name(); };
    QString s;
    s += QStringLiteral("#scmView { background:transparent; }\n");
    s += QStringLiteral(
             "#scmView QPushButton { padding:2px 6px; border:0; background:transparent;"
             " color:%1; font-size:12px; border-radius:4px; }\n").arg(N(ThemeKeys::text));
    s += QStringLiteral(
             "#scmView QPushButton:hover { background:%1; }\n").arg(N(ThemeKeys::sidebarHover));
    s += QStringLiteral(
             "#scmView QToolButton { border:0; background:transparent; color:%1;"
             " font-size:12px; padding:2px 6px; border-radius:4px; }\n")
             .arg(N(ThemeKeys::text));
    s += QStringLiteral("#scmView QToolButton:hover { background:%1; }\n")
             .arg(N(ThemeKeys::sidebarHover));
    s += QStringLiteral("#scmView QToolButton:disabled { color:%1; }\n")
             .arg(N(ThemeKeys::disabledText));
    s += QStringLiteral(
             "#scmView QListWidget { background:transparent; border:0; outline:0; padding:0; }\n");
    // The row background must stay visible: the row widget is translucent so
    // these states are not painted over by the item's own widget.
    s += QStringLiteral(
             "#scmView QListWidget::item { height:22px; line-height:22px; border:0;"
             " padding:0 12px 0 8px; margin:0; color:%1; background:transparent; }\n")
             .arg(N(ThemeKeys::treeForeground));
    s += QStringLiteral("#scmView QListWidget::item:hover { background:%1; }\n")
             .arg(N(ThemeKeys::treeHover));
    s += QStringLiteral("#scmView QListWidget::item:selected { background:%1; color:%2; }\n")
             .arg(N(ThemeKeys::treeSelected), N(ThemeKeys::accentForeground));
    s += QStringLiteral(
             "#scmView QPlainTextEdit { background:%1; color:%2; border:1px solid %3;"
             " border-radius:4px; padding:4px 6px; font-size:12px; }\n")
             .arg(N(ThemeKeys::inputBackground), N(ThemeKeys::inputForeground),
                  N(ThemeKeys::inputBorder));
    s += QStringLiteral("#scmView QPlainTextEdit:focus { border-color:%1; }\n")
             .arg(N(ThemeKeys::inputFocus));
    s += QStringLiteral("#scmView QCheckBox { color:%1; font-size:12px; spacing:6px; }\n")
             .arg(N(ThemeKeys::text));
    s += QStringLiteral("#scmView QLabel { color:%1; background:transparent; }\n")
             .arg(N(ThemeKeys::text));
    s += QStringLiteral("#scmBusy { color:%1; background:transparent; font-size:11px;"
                        " padding:2px 8px; }\n").arg(N(ThemeKeys::secondaryText));
    s += QStringLiteral("#scmStatus { color:%1; background:transparent; font-size:12px;"
                        " border-top:1px solid %2; padding:4px 8px; }\n")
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
    // Metrics transcribed from VS Code's own scm.css
    // (src/vs/workbench/contrib/scm/browser/media/scm.css):
    //   .monaco-list-row { line-height: 22px } and
    //   .monaco-icon-label-container { height: 22px }
    //   .monaco-tl-contents > div { padding-right: 12px }
    //   .count { font-size:12px; margin-left:4px }
    //   .scm-input { padding-left: 11px }
    setStyleSheet(scmStyleSheet());

    // VS Code scm-provider header: branch name, count, then Sync/Pull/Push.
    auto *header = new QWidget(this);
    header->setObjectName(QStringLiteral("scmProviderHeader"));
    auto *hl = new QHBoxLayout(header);
    hl->setContentsMargins(8, 6, 8, 6);
    hl->setSpacing(4);
    m_branchLabel = new QLabel(QStringLiteral("\u2014"), header);
    m_branchLabel->setStyleSheet(QStringLiteral("font-weight:600; font-size:12px;"));
    m_branchCount = new QLabel(header);
    m_branchCount->setStyleSheet(QStringLiteral("color:%1; font-size:12px; padding-left:4px;")
                                     .arg(ThemeManager::instance().color(ThemeKeys::secondaryText).name()));
    m_branchCount->hide();
    hl->addWidget(m_branchLabel);
    hl->addWidget(m_branchCount);
    hl->addStretch(1);

    auto addAction = [header, hl, this](const QString &text, const QString &tip,
                                          void (GitPanel::*slot)()) {
        auto *b = new QToolButton(header);
        b->setText(text);
        b->setToolTip(tip);
        b->setAutoRaise(true);
        b->setCursor(Qt::PointingHandCursor);
        hl->addWidget(b);
        connect(b, &QToolButton::clicked, this, slot);
        return b;
    };
    m_syncButton = addAction(QStringLiteral("Sync"), QStringLiteral("Pull then push"),
                             &GitPanel::sync);
    m_pullButton = addAction(QStringLiteral("Pull"), QStringLiteral("Pull (git pull)"),
                             &GitPanel::pull);
    m_pushButton = addAction(QStringLiteral("Push"), QStringLiteral("Push (git push)"),
                             &GitPanel::push);
    m_refreshButton = addAction(QStringLiteral("Refresh"),
                                QStringLiteral("Refresh Source Control"), &GitPanel::refresh);
    l->addWidget(header);

    // VS Code order: Amend + Commit, then the message box.
    auto *commitRow = new QWidget(this);
    auto *cl = new QHBoxLayout(commitRow);
    cl->setContentsMargins(8, 4, 8, 0);
    cl->setSpacing(6);
    m_amend = new QCheckBox(QStringLiteral("Amend"), commitRow);
    m_amend->setToolTip(QStringLiteral("Amend the previous commit"));
    m_commitButton = new QPushButton(QStringLiteral("Commit"), commitRow);
    m_commitButton->setToolTip(QStringLiteral("Commit (Ctrl+Enter)"));
    cl->addWidget(m_amend);
    cl->addStretch(1);
    cl->addWidget(m_commitButton);
    l->addWidget(commitRow);
    connect(m_commitButton, &QPushButton::clicked, this, &GitPanel::commit);

    m_message = new QPlainTextEdit(this);
    m_message->setPlaceholderText(QStringLiteral("Message (Ctrl+Enter to commit)"));
    m_message->setFixedHeight(52);
    auto *inputWrap = new QWidget(this);
    auto *iw = new QVBoxLayout(inputWrap);
    iw->setContentsMargins(8, 4, 8, 4);
    iw->addWidget(m_message);
    l->addWidget(inputWrap);
    auto *commitShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), m_message);
    commitShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(commitShortcut, &QShortcut::activated, this, &GitPanel::commit);

    // Busy strip: shows a spinner plus the live git output while a command
    // runs, so long push/pull operations are visible instead of looking dead.
    m_busyLabel = new QLabel(this);
    m_busyLabel->setObjectName(QStringLiteral("scmBusy"));
    m_busyLabel->setWordWrap(true);
    m_busyLabel->setStyleSheet(QStringLiteral(
        "color:%1; font-size:11px; background:transparent; padding:2px 8px;")
        .arg(ThemeManager::instance().color(ThemeKeys::secondaryText).name()));
    m_busyLabel->hide();
    l->addWidget(m_busyLabel);
    m_spinner = new ToolSweep(m_busyLabel);
    m_spinner->hide();

    m_actions = new QWidget(this);
    auto *al = new QVBoxLayout(m_actions);
    al->setContentsMargins(0, 0, 0, 0);
    al->setSpacing(0);

    auto makeGroupHead = [this, al](const QString &title, const QString &objectName) {
        auto *head = new QWidget(m_actions);
        head->setObjectName(objectName);
        auto *lay = new QHBoxLayout(head);
        lay->setContentsMargins(8, 4, 8, 4);
        lay->setSpacing(4);
        auto *chevron = new QLabel(head);
        chevron->setText(QStringLiteral("\u25be"));
        chevron->setStyleSheet(QStringLiteral("color:%1; font-size:10px;")
                                   .arg(ThemeManager::instance().color(ThemeKeys::text).name()));
        auto *label = new QLabel(title, head);
        label->setStyleSheet(QStringLiteral("font-weight:700; font-size:11px; color:%1;")
                                 .arg(ThemeManager::instance().color(ThemeKeys::text).name()));
        auto *count = new QLabel(head);
        count->setObjectName(QStringLiteral("count"));
        count->setStyleSheet(QStringLiteral("color:%1; font-size:12px; padding-left:4px;")
                                 .arg(ThemeManager::instance().color(ThemeKeys::secondaryText).name()));
        count->hide();
        lay->addWidget(chevron);
        lay->addWidget(label);
        lay->addWidget(count);
        al->addWidget(head);
        return head;
    };
    m_changesHead = makeGroupHead(QStringLiteral("Changes"), QStringLiteral("changesHead"));
    m_changesHeaderCount = m_changesHead->findChild<QLabel *>(QStringLiteral("count"));
    m_stageAllButton = new QPushButton(QStringLiteral("Stage all"), m_changesHead);
    m_stageAllButton->setCursor(Qt::PointingHandCursor);
    if (auto *lay = qobject_cast<QHBoxLayout *>(m_changesHead->layout()))
        lay->addWidget(m_stageAllButton);
    connect(m_stageAllButton, &QPushButton::clicked, this, &GitPanel::stageAll);
    m_changes = new QListWidget(m_actions);
    m_changes->setObjectName(QStringLiteral("changesList"));
    al->addWidget(m_changes, 1);

    m_stagedHead = makeGroupHead(QStringLiteral("Staged Changes"), QStringLiteral("stagedHead"));
    m_stagedHeaderCount = m_stagedHead->findChild<QLabel *>(QStringLiteral("count"));
    m_staged = new QListWidget(m_actions);
    m_staged->setObjectName(QStringLiteral("stagedList"));
    al->addWidget(m_stagedHead);
    al->addWidget(m_staged, 1);
    l->addWidget(m_actions, 1);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setObjectName(QStringLiteral("scmStatus"));
    m_statusLabel->setWordWrap(true);
    // VS Code: .scm-provider > .status { border-color: sideBar.border }
    m_statusLabel->setStyleSheet(QStringLiteral(
        "color:%1; font-size:12px; background:transparent;"
        "border-top:1px solid %2; padding:4px 8px;")
        .arg(ThemeManager::instance().color(ThemeKeys::secondaryText).name(),
             ThemeManager::instance().color(ThemeKeys::divider).name()));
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
    if (m_root.isEmpty()) {
        m_branchLabel->setText(QStringLiteral("—"));
        setStatus(QStringLiteral("No folder open."));
        m_actions->setVisible(false);
        return;
    }
    const bool repo = isRepo();
    if (!repo) {
        m_branchLabel->setText(QStringLiteral("—"));
        setStatus(QStringLiteral("Not a git repository."));
        m_actions->setVisible(false);
        return;
    }
    m_actions->setVisible(true);
    // -unormal (not -uall): a working tree with build/ or node_modules/ can hold
    // tens of thousands of untracked files, and one widget row each made
    // refresh() quadratic (2000 files measured 4.8s) and froze the panel.
    // Git collapses untracked directories into a single entry.
    rebuildLists(runGit({QStringLiteral("-c"), QStringLiteral("core.quotepath=false"),
                         QStringLiteral("status"), QStringLiteral("--porcelain=v1"),
                         QStringLiteral("-b"), QStringLiteral("-unormal")}));
}

void GitPanel::rebuildLists(const QString &porcelain) {
    int changes = 0, staged = 0;
    bool truncated = false;
    // Each row is a widget tree (two buttons + two labels), so the cost per row
    // is real. Bounding it keeps refresh() fast on any working tree.
    static constexpr int kMaxRenderedRows = 300;
    m_branchLabel->setText(QStringLiteral("—"));
    // Adding one row at a time re-lays out the whole list on every insert, so
    // freeze updates for the duration and lay out once at the end.
    const bool updatesWere = m_changes->updatesEnabled();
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
            m_branchLabel->setText(branch + extra);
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
    if (m_changesHeaderCount) {
        m_changesHeaderCount->setText(QString::number(changes));
        m_changesHeaderCount->setVisible(changes > 0);
    }
    if (m_stagedHeaderCount) {
        m_stagedHeaderCount->setText(QString::number(staged));
        m_stagedHeaderCount->setVisible(staged > 0);
    }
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
    m_changes->setUpdatesEnabled(updatesWere);
    m_staged->setUpdatesEnabled(updatesWere);
    if (updatesWere) {
        if (m_changes->layout()) m_changes->layout()->activate();
        if (m_staged->layout()) m_staged->layout()->activate();
    }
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
    // Transparent so the QListWidget::item hover/selection background shows
    // through instead of being painted over by the row widget.
    row->setAttribute(Qt::WA_TranslucentBackground, true);
    auto *hl = new QHBoxLayout(row);
    hl->setContentsMargins(4, 2, 4, 2);
    hl->setSpacing(6);
    auto *mark = new QLabel(badge.isEmpty() ? QStringLiteral("·") : badge, row);
    mark->setFixedWidth(16);
    QFont f = mark->font();
    f.setBold(true);
    mark->setFont(f);
    if (color.isValid()) {
        mark->setStyleSheet(QStringLiteral("color: %1; background:transparent;").arg(color.name()));
        mark->setToolTip(statusWordFor(badge));
    }
    auto *name = new QLabel(relPath, row);
    name->setToolTip(absPath);
    name->setMinimumWidth(20);
    // Deliberately NOT TextSelectableByMouse: that flag makes QLabel render as
    // rich text and paint an opaque fill over its whole rect, which covered the
    // list item's background so the row looked blank until hovered. The row is
    // clickable, so selection text bought nothing here.
    hl->addWidget(mark);
    hl->addWidget(name, 1);
    auto *act = new QPushButton(row);
    act->setIcon(iconFor(staged ? QStringLiteral("close") : QStringLiteral("plus")));
    act->setToolTip(staged ? QStringLiteral("Unstage") : QStringLiteral("Stage"));
    act->setFixedSize(28, 28);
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
        discard->setIcon(iconFor(QStringLiteral("trash")));
        discard->setToolTip(QStringLiteral("Discard changes"));
        discard->setFixedSize(28, 28);
        discard->setToolTip(QStringLiteral("Throw away local changes (deleted files are removed)"));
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
    item->setSizeHint(QSize(0, 32));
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
