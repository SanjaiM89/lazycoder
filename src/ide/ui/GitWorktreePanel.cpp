#include "ide/ui/GitWorktreePanel.h"

#include "core/theme.h"
#include "ide/ui/ThemeManager.h"

#include <QAbstractListModel>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMessageBox>
#include <QInputDialog>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

class GitWorktreeModel final : public QAbstractListModel {
public:
    explicit GitWorktreeModel(QObject *parent = nullptr) : QAbstractListModel(parent) {}
    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : m_items.size(); }
    QVariant data(const QModelIndex &index, int role) const override {
        if (!index.isValid() || index.row() < 0 || index.row() >= m_items.size()) return {};
        const GitWorktree &item = m_items.at(index.row());
        if (role == Qt::UserRole) return QVariant::fromValue(item);
        if (role == Qt::DisplayRole) return item.branch;
        if (role == Qt::ToolTipRole) return item.path;
        return {};
    }
    void setItems(const QList<GitWorktree> &items) {
        beginResetModel(); m_items = items; endResetModel();
    }
    GitWorktree at(int row) const { return row >= 0 && row < m_items.size() ? m_items.at(row) : GitWorktree{}; }
private:
    QList<GitWorktree> m_items;
};

namespace {
class WorktreeDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return {250, 96}; }
    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        const GitWorktree item = index.data(Qt::UserRole).value<GitWorktree>();
        const ThemeManager &tm = ThemeManager::instance();
        p->save();
        p->setRenderHint(QPainter::Antialiasing, true);

        const QRectF r = QRectF(option.rect).adjusted(4, 3, -4, -3);
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        const bool hovered = option.state.testFlag(QStyle::State_MouseOver);

        const QColor textPrimary = tm.color(ThemeKeys::text);
        const QColor textSecondary = tm.color(ThemeKeys::secondaryText);
        const QColor textMuted = tm.color(ThemeKeys::disabledText);
        const QColor accentColor = tm.color(ThemeKeys::accent);
        const QColor cleanColor = tm.color(ThemeKeys::gitAdded);
        const QColor dirtyColor = tm.color(ThemeKeys::gitModified);
        const QColor errorColor = tm.color(ThemeKeys::error);

        QColor bg = selected ? tm.color(ThemeKeys::treeSelected)
                  : hovered  ? tm.color(ThemeKeys::treeHover)
                             : tm.color(ThemeKeys::editorBackground);
        QColor border = (item.isCurrent || selected) ? accentColor : tm.color(ThemeKeys::divider);
        if (item.isCurrent && !selected) border.setAlpha(150);

        p->setPen(QPen(border, 1));
        p->setBrush(bg);
        p->drawRoundedRect(r, 6, 6);

        const bool isDirty = (item.modifiedCount + item.stagedCount + item.untrackedCount) > 0;
        const QColor dotColor = !item.exists || !item.statusError.isEmpty() ? errorColor
                              : item.isCurrent ? accentColor
                              : isDirty ? dirtyColor : cleanColor;

        const qreal x = r.left() + 11;
        p->setPen(Qt::NoPen);
        p->setBrush(dotColor);
        p->drawEllipse(QPointF(x + 4, r.top() + 17), 3.8, 3.8);

        // Right-aligned status flag pills (MAIN, CURRENT, DETACHED, LOCKED, PRUNABLE).
        QStringList flagList;
        if (item.isCurrent) flagList << QStringLiteral("CURRENT");
        if (item.isMain) flagList << QStringLiteral("MAIN");
        if (item.isDetached) flagList << QStringLiteral("DETACHED");
        if (item.isLocked) flagList << QStringLiteral("LOCKED");
        if (item.isPrunable) flagList << QStringLiteral("PRUNABLE");

        qreal rightEdge = r.right() - 8;
        QFont badgeFont = lazycoder::uiFont(8.5, QFont::DemiBold);
        QFontMetrics badgeFm(badgeFont);
        for (const QString &flag : flagList) {
            const qreal bw = badgeFm.horizontalAdvance(flag) + 10;
            if (rightEdge - bw < x + 70) break;
            const QRectF br(rightEdge - bw, r.top() + 9, bw, 16);
            QColor badgeBg = (flag == QStringLiteral("CURRENT")) ? accentColor : textSecondary;
            badgeBg.setAlpha(flag == QStringLiteral("CURRENT") ? 46 : 30);
            p->setPen(Qt::NoPen);
            p->setBrush(badgeBg);
            p->drawRoundedRect(br, 4, 4);
            p->setFont(badgeFont);
            p->setPen(flag == QStringLiteral("CURRENT") ? accentColor : textSecondary);
            p->drawText(br, Qt::AlignCenter, flag);
            rightEdge = br.left() - 4;
        }

        // Branch name (bold primary text).
        QFont branchFont = lazycoder::uiFont(11.5, QFont::DemiBold);
        p->setFont(branchFont);
        p->setPen(textPrimary);
        const QString branch = item.branch.isEmpty() ? QStringLiteral("(unknown branch)") : item.branch;
        const qreal branchAvail = qMax<qreal>(40, rightEdge - (x + 15) - 4);
        const QString branchText = QFontMetrics(branchFont).elidedText(branch, Qt::ElideRight, int(branchAvail));
        p->drawText(QRectF(x + 15, r.top() + 6, branchAvail, 22), Qt::AlignLeft | Qt::AlignVCenter, branchText);

        // Worktree path (clear secondary text).
        QFont smallFont = lazycoder::uiFont(10);
        p->setFont(smallFont);
        p->setPen(textSecondary);
        const qreal fullW = qMax<qreal>(40, r.width() - 22);
        const QString elidedPath = QFontMetrics(smallFont).elidedText(item.path, Qt::ElideMiddle, int(fullW));
        p->drawText(QRectF(x, r.top() + 30, fullW, 18), Qt::AlignLeft | Qt::AlignVCenter, elidedPath);

        // Status summary.
        QString status;
        if (!item.exists) status = QStringLiteral("Directory missing");
        else if (!item.statusError.isEmpty()) status = item.statusError;
        else if (!isDirty) status = QStringLiteral("✓ Clean");
        else status = QStringLiteral("%1 modified  ·  %2 staged  ·  %3 untracked")
                          .arg(item.modifiedCount).arg(item.stagedCount).arg(item.untrackedCount);
        p->setFont(lazycoder::uiFont(10, QFont::Medium));
        p->setPen(!item.exists || !item.statusError.isEmpty() ? errorColor : (isDirty ? dirtyColor : cleanColor));
        p->drawText(QRectF(x, r.top() + 50, fullW, 18),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(p->font()).elidedText(status, Qt::ElideRight, int(fullW)));

        // Commit SHA (clear monospace muted text).
        QFont shaFont = lazycoder::codeFont(9.5);
        p->setFont(shaFont);
        p->setPen(textMuted);
        p->drawText(QRectF(x, r.top() + 69, fullW, 16),
                    Qt::AlignLeft | Qt::AlignVCenter, item.commit.left(8));

        p->restore();
    }
};
}

GitWorktreePanel::GitWorktreePanel(QWidget *parent) : QWidget(parent), m_manager(new GitWorktreeManager(this)),
    m_model(new GitWorktreeModel(this)) {
    auto *layout = new QVBoxLayout(this); layout->setContentsMargins(8, 8, 8, 8); layout->setSpacing(6);
    auto *header = new QHBoxLayout;
    auto *title = new QLabel(QStringLiteral("Git Worktrees"), this); QFont titleFont = title->font(); titleFont.setBold(true); title->setFont(titleFont);
    header->addWidget(title); header->addStretch();
    auto *refresh = new QToolButton(this); refresh->setText(QStringLiteral("↻")); refresh->setToolTip(QStringLiteral("Refresh worktrees"));
    refresh->setCursor(Qt::PointingHandCursor); refresh->setAutoRaise(true);
    header->addWidget(refresh); layout->addLayout(header);
    m_repositoryLabel = new QLabel(QStringLiteral("No Git repository"), this); m_repositoryLabel->setObjectName(QStringLiteral("worktreeRepository"));
    m_pathLabel = new QLabel(this); m_pathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse); m_pathLabel->setWordWrap(true);
    m_statusLabel = new QLabel(QStringLiteral("Open a repository to view its worktrees."), this);
    m_statusLabel->setWordWrap(true);
    layout->addWidget(m_repositoryLabel); layout->addWidget(m_pathLabel);
    m_list = new QListView(this); m_list->setModel(m_model); m_list->setItemDelegate(new WorktreeDelegate(m_list));
    m_list->setSpacing(2); m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu); m_list->setFrameShape(QFrame::NoFrame);
    m_list->setMouseTracking(true); m_list->setCursor(Qt::PointingHandCursor);
    if (m_list->viewport()) m_list->viewport()->setCursor(Qt::PointingHandCursor);
    layout->addWidget(m_list, 1);
    auto *buttons = new QHBoxLayout;
    m_addButton = new QPushButton(QStringLiteral("+ New Worktree"), this);
    m_addButton->setCursor(Qt::PointingHandCursor);
    m_openButton = new QPushButton(QStringLiteral("Open"), this);
    m_openButton->setCursor(Qt::PointingHandCursor);
    auto *more = new QToolButton(this); more->setText(QStringLiteral("More ▾")); more->setPopupMode(QToolButton::InstantPopup);
    more->setCursor(Qt::PointingHandCursor);
    auto *menu = new QMenu(more); menu->setCursor(Qt::PointingHandCursor);
    menu->addAction(QStringLiteral("Prune stale worktrees"), m_manager, &GitWorktreeManager::pruneWorktrees);
    menu->addAction(QStringLiteral("Repair worktree links"), m_manager, &GitWorktreeManager::repairWorktrees); more->setMenu(menu);
    buttons->addWidget(m_addButton); buttons->addWidget(m_openButton); buttons->addWidget(more); layout->addLayout(buttons);
    layout->addWidget(m_statusLabel);

    auto applyTheme = [this, title, refresh, more] {
        const ThemeManager &tm = ThemeManager::instance();
        const QString fg = tm.cssColor(ThemeKeys::text);
        const QString sec = tm.cssColor(ThemeKeys::secondaryText);
        const QString muted = tm.cssColor(ThemeKeys::disabledText);
        const QString bg = tm.cssColor(ThemeKeys::sidebarBackground);
        const QString hover = tm.cssColor(ThemeKeys::treeHover);
        const QString border = tm.cssColor(ThemeKeys::divider);
        title->setStyleSheet(QStringLiteral("color:%1; background:transparent;").arg(fg));
        refresh->setStyleSheet(QStringLiteral("QToolButton{color:%1; border:none; border-radius:4px; padding:2px 5px;}"
                                              "QToolButton:hover{background:%2; color:%3;}").arg(sec, hover, fg));
        m_repositoryLabel->setStyleSheet(QStringLiteral("color:%1; font-weight:600; background:transparent;").arg(fg));
        m_pathLabel->setStyleSheet(QStringLiteral("color:%1; font-size:11px; background:transparent;").arg(sec));
        m_statusLabel->setStyleSheet(QStringLiteral("color:%1; font-size:11px; background:transparent;").arg(muted));
        m_list->setStyleSheet(QStringLiteral("QListView{background:%1; border:none; outline:0;}").arg(bg));
        const QString btnCss = QStringLiteral(
            "QPushButton, QToolButton { color:%1; background:%2; border:1px solid %3;"
            "  border-radius:4px; padding:4px 9px; font-size:11px; }"
            "QPushButton:hover:enabled, QToolButton:hover:enabled { background:%4; }"
            "QPushButton:disabled, QToolButton:disabled { color:%5; }")
            .arg(fg, tm.cssColor(ThemeKeys::editorBackground), border, hover, muted);
        m_addButton->setStyleSheet(btnCss);
        m_openButton->setStyleSheet(btnCss);
        more->setStyleSheet(btnCss);
        if (m_list->viewport()) m_list->viewport()->update();
    };
    applyTheme();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [applyTheme](const QString &) { applyTheme(); });
    connect(refresh, &QToolButton::clicked, m_manager, &GitWorktreeManager::refresh);
    connect(m_addButton, &QPushButton::clicked, this, &GitWorktreePanel::addWorktree);
    connect(m_openButton, &QPushButton::clicked, this, &GitWorktreePanel::openSelected);
    connect(m_list, &QListView::doubleClicked, this, [this] { openSelected(); });
    connect(m_list, &QListView::customContextMenuRequested, this, &GitWorktreePanel::showContextMenu);
    connect(m_list->selectionModel(), &QItemSelectionModel::selectionChanged, this, &GitWorktreePanel::updateButtons);
    connect(m_manager, &GitWorktreeManager::worktreesChanged, this, &GitWorktreePanel::onWorktreesChanged);
    connect(m_manager, &GitWorktreeManager::operationFinished, this, &GitWorktreePanel::onOperationFinished);
    connect(m_manager, &GitWorktreeManager::comparisonReady, this, &GitWorktreePanel::showComparison);
    connect(m_manager, &GitWorktreeManager::operationStarted, m_statusLabel, &QLabel::setText);
    connect(m_manager, &GitWorktreeManager::repositoryChanged, this, [this](const QString &root, bool valid) {
        m_repositoryLabel->setText(valid ? QFileInfo(root).fileName() : QStringLiteral("No Git repository"));
        m_pathLabel->setText(root);
    });
    updateButtons();
}

void GitWorktreePanel::setRepositoryPath(const QString &path) { m_manager->setRepositoryPath(path); }
void GitWorktreePanel::showEvent(QShowEvent *event) { QWidget::showEvent(event); m_manager->refresh(); }
GitWorktree GitWorktreePanel::selectedWorktree() const {
    return m_model->at(m_list->currentIndex().row());
}
void GitWorktreePanel::updateButtons() {
    const bool selected = m_list->currentIndex().isValid();
    m_openButton->setEnabled(selected); m_addButton->setEnabled(!m_manager->repositoryRoot().isEmpty());
}
void GitWorktreePanel::onWorktreesChanged(const QList<GitWorktree> &items) {
    m_model->setItems(items);
    m_statusLabel->setText(items.isEmpty() ? QStringLiteral("No worktrees found.")
        : QStringLiteral("%1 worktree%2") .arg(items.size()).arg(items.size() == 1 ? QString() : QStringLiteral("s")));
    updateButtons();
}
void GitWorktreePanel::onOperationFinished(const QString &label, bool ok, const QString &details) {
    if (!ok && label == QStringLiteral("Refresh worktrees")) {
        const QString lower = details.toLower();
        m_statusLabel->setText(lower.contains(QStringLiteral("not a git repository"))
            ? QStringLiteral("This folder is not a Git repository.")
            : details.isEmpty() ? QStringLiteral("Could not refresh worktrees.") : details);
    } else {
        m_statusLabel->setText(ok ? label + QStringLiteral(" completed") : label + QStringLiteral(" failed"));
    }
    // Refresh is also used to detect that a newly opened folder is not a
    // repository. Show that state inline instead of blocking normal browsing
    // with a modal dialog.
    if (!ok && label != QStringLiteral("Refresh worktrees"))
        QMessageBox::warning(this, label, details.isEmpty() ? QStringLiteral("The Git operation failed.") : details);
}
void GitWorktreePanel::openSelected() {
    const auto item = selectedWorktree(); if (item.path.isEmpty() || !item.exists) return;
    emit openWorktreeRequested(item.path, false);
}

void GitWorktreePanel::addWorktree() {
    if (m_manager->repositoryRoot().isEmpty()) return;
    QDialog dialog(this); dialog.setWindowTitle(QStringLiteral("Create Git Worktree"));
    auto *form = new QFormLayout(&dialog);
    auto *mode = new QComboBox(&dialog); mode->addItems({QStringLiteral("Existing branch"), QStringLiteral("Create new branch"), QStringLiteral("Detached HEAD")});
    auto *branch = new QLineEdit(&dialog); branch->setPlaceholderText(QStringLiteral("feature/new-ui"));
    auto *start = new QLineEdit(&dialog); start->setText(QStringLiteral("HEAD"));
    auto *path = new QLineEdit(&dialog);
    auto *browse = new QPushButton(QStringLiteral("Browse…"), &dialog);
    auto *pathRow = new QWidget(&dialog); auto *pathLayout = new QHBoxLayout(pathRow); pathLayout->setContentsMargins(0,0,0,0); pathLayout->addWidget(path,1); pathLayout->addWidget(browse);
    form->addRow(QStringLiteral("Mode"), mode); form->addRow(QStringLiteral("Branch"), branch); form->addRow(QStringLiteral("Starting point"), start); form->addRow(QStringLiteral("Location"), pathRow);
    connect(browse, &QPushButton::clicked, &dialog, [&] {
        const QString dir = QFileDialog::getExistingDirectory(&dialog, QStringLiteral("Choose parent folder"), m_manager->repositoryRoot());
        if (!dir.isEmpty()) path->setText(QDir(dir).filePath(QFileInfo(m_manager->repositoryRoot()).fileName() + QStringLiteral("-") + branch->text().replace(QLatin1Char('/'), QLatin1Char('-'))));
    });
    connect(mode, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, [branch](int i) { branch->setEnabled(i != 2); });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel | QDialogButtonBox::Ok, &dialog); buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Create"));
    form->addRow(buttons); connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept); connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    const QString target = QDir::cleanPath(path->text().trimmed());
    if (target.isEmpty() || QFileInfo::exists(target) || (mode->currentIndex() != 2 && branch->text().trimmed().isEmpty())) {
        QMessageBox::warning(this, QStringLiteral("Create worktree"), QStringLiteral("Choose a new, unused location and provide the required branch name.")); return;
    }
    m_manager->createWorktree(target, branch->text().trimmed(), mode->currentIndex() == 1,
                              start->text().trimmed().isEmpty() ? QStringLiteral("HEAD") : start->text().trimmed(), mode->currentIndex() == 2);
}

void GitWorktreePanel::runMove(const GitWorktree &item) {
    const QString path = QInputDialog::getText(this, QStringLiteral("Move worktree"), QStringLiteral("New location:"), QLineEdit::Normal, item.path);
    if (!path.trimmed().isEmpty()) m_manager->moveWorktree(item, path.trimmed());
}
void GitWorktreePanel::runLock(const GitWorktree &item) {
    if (item.isLocked) m_manager->unlockWorktree(item);
    else {
        const QString reason = QInputDialog::getText(this, QStringLiteral("Lock worktree"), QStringLiteral("Reason (optional):"));
        if (!reason.isNull()) m_manager->lockWorktree(item, reason);
    }
}
void GitWorktreePanel::showContextMenu(const QPoint &position) {
    const QModelIndex index = m_list->indexAt(position); if (!index.isValid()) return;
    m_list->setCurrentIndex(index); const GitWorktree item = m_model->at(index.row());
    QMenu menu(this);
    menu.addAction(QStringLiteral("Open Worktree"), this, &GitWorktreePanel::openSelected);
    menu.addAction(QStringLiteral("Open in New Window"), this, [this, item] { emit openWorktreeRequested(item.path, true); })->setEnabled(item.exists);
    menu.addAction(QStringLiteral("Open in File Manager"), this, [item] { if (item.exists) QDesktopServices::openUrl(QUrl::fromLocalFile(item.path)); });
    menu.addAction(QStringLiteral("Open Source Control"), this, [this, item] { emit sourceControlRequested(item.path); })->setEnabled(item.exists);
    menu.addSeparator();
    menu.addAction(QStringLiteral("Compare with Current Worktree"), this, [this, item] { m_manager->compareWorktree(item); })->setEnabled(!item.isCurrent && item.exists);
    menu.addAction(QStringLiteral("Move Worktree…"), this, [this, item] { runMove(item); })->setEnabled(!item.isMain && !item.isCurrent && item.exists && !item.isLocked);
    menu.addAction(QStringLiteral("Remove Worktree…"), this, [this, item] {
        if (item.isMain) return;
        const QString changes = QStringLiteral("\n\nModified: %1   Staged: %2   Untracked: %3")
            .arg(item.modifiedCount).arg(item.stagedCount).arg(item.untrackedCount);
        QMessageBox box(QMessageBox::Warning, QStringLiteral("Remove Worktree"),
            QStringLiteral("Remove %1 at\n%2?%3\n\nGit will refuse removal if local changes make it unsafe.")
                .arg(item.branch, item.path, changes), QMessageBox::NoButton, this);
        box.addButton(QMessageBox::Cancel);
        QAbstractButton *remove = box.addButton(QStringLiteral("Remove"), QMessageBox::DestructiveRole);
        box.exec();
        if (box.clickedButton() == remove) m_manager->removeWorktree(item);
    })->setEnabled(!item.isMain && !item.isCurrent && item.exists);
    menu.addAction(item.isLocked ? QStringLiteral("Unlock Worktree") : QStringLiteral("Lock Worktree…"), this, [this, item] { runLock(item); })->setEnabled(!item.isMain);
    menu.addSeparator(); menu.addAction(QStringLiteral("Refresh"), m_manager, &GitWorktreeManager::refresh);
    menu.exec(m_list->viewport()->mapToGlobal(position));
}
void GitWorktreePanel::showComparison(const QString &title, const QString &patch) {
    QDialog dialog(this); dialog.setWindowTitle(title); dialog.resize(760, 520);
    auto *layout = new QVBoxLayout(&dialog); auto *view = new QPlainTextEdit(&dialog); view->setReadOnly(true); view->setPlainText(patch.isEmpty() ? QStringLiteral("No differences.") : patch); layout->addWidget(view);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog); layout->addWidget(buttons); connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject); dialog.exec();
}
