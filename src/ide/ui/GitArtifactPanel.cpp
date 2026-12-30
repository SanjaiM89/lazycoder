#include "ide/ui/GitArtifactPanel.h"
#include "ide/core/ChildEnv.h"
#include "ide/ui/FileIcons.h"
#include "ide/ui/Icons.h"
#include "ide/ui/Theme.h"
#include "ide/ui/ThemeManager.h"
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QEnterEvent>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>

namespace {

constexpr int kArtifactRowHeight = 26;

enum ArtifactRole {
    ARoleKind = Qt::UserRole,
    ARoleGroup,
    ARoleArtifactIndex,
    ARoleRelPath,
    ARoleFolderPath
};

class ElidedLabel : public QLabel {
public:
    explicit ElidedLabel(QWidget *parent = nullptr) : QLabel(parent) {}
    Qt::TextElideMode elideMode = Qt::ElideRight;
    QColor color;

    QSize minimumSizeHint() const override {
        return QSize(12, QLabel::minimumSizeHint().height());
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        QStyleOption option;
        option.initFrom(this);
        const QColor c = color.isValid() ? color : option.palette.color(QPalette::WindowText);
        painter.setPen(c);
        painter.setFont(font());
        const QRect area = contentsRect();
        const QString shown = fontMetrics().elidedText(text(), elideMode, area.width());
        painter.drawText(area, int(Qt::AlignVCenter | Qt::AlignLeft), shown);
    }
};

class ArtifactRowWidget : public QWidget {
public:
    explicit ArtifactRowWidget(int height = kArtifactRowHeight, QWidget *parent = nullptr) : QWidget(parent) {
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_Hover, true);
        setMouseTracking(true);
        setAutoFillBackground(false);
        setFixedHeight(height);
    }
    std::function<void()> onClick;
    std::function<void()> onDoubleClick;
    std::function<void(const QPoint &)> onContext;
    void setSelected(bool selected) {
        if (m_selected == selected) return;
        m_selected = selected;
        update();
    }

protected:
    void mousePressEvent(QMouseEvent *e) override {
        if (e->button() == Qt::RightButton) {
            if (onContext) onContext(e->globalPosition().toPoint());
            e->accept();
            return;
        }
        if (e->button() == Qt::LeftButton && onClick) onClick();
        QWidget::mousePressEvent(e);
    }
    void mouseDoubleClickEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton && onDoubleClick) onDoubleClick();
        QWidget::mouseDoubleClickEvent(e);
    }
    void enterEvent(QEnterEvent *e) override {
        m_hover = true;
        update();
        QWidget::enterEvent(e);
    }
    void leaveEvent(QEvent *e) override {
        m_hover = false;
        update();
        QWidget::leaveEvent(e);
    }
    void paintEvent(QPaintEvent *) override {
        if (m_selected) {
            QPainter p(this);
            p.fillRect(rect(), ThemeManager::instance().color(ThemeKeys::treeSelected));
        } else if (m_hover) {
            QPainter p(this);
            p.fillRect(rect(), ThemeManager::instance().color(ThemeKeys::treeHover));
        }
    }

private:
    bool m_hover = false;
    bool m_selected = false;
};

QString relativeTime(qint64 epochSeconds) {
    if (epochSeconds <= 0) return QString();
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const qint64 diff = qMax<qint64>(0, now - epochSeconds);
    if (diff < 60) return QStringLiteral("now");
    if (diff < 3600) return QStringLiteral("%1m ago").arg(diff / 60);
    if (diff < 86400) return QStringLiteral("%1h ago").arg(diff / 3600);
    if (diff < 30 * 86400) return QStringLiteral("%1d ago").arg(diff / 86400);
    if (diff < 365 * 86400) return QStringLiteral("%1mo ago").arg(diff / (30 * 86400));
    return QStringLiteral("%1y ago").arg(diff / (365 * 86400));
}

} // namespace

struct GitArtifactPanel::Impl {
    struct Artifact {
        QString type; // branch, tag, stash, worktree
        QString name;
        QString description;
        QString ref;
        QString path;
        QString shortHash;
        QString subject;
        qint64 timestamp = 0;
        bool isHead = false;
        bool isMainWorktree = false;
        bool isCurrentWorktree = false;
    };

    struct FolderNode {
        QString name;
        QString relPath;
        QList<FolderNode *> children;
        QList<int> artifactIndices;
        QMap<QString, FolderNode *> byName;
    };

    GitArtifactPanel *q = nullptr;
    QString m_root;
    QString m_gitRoot;
    QVector<Artifact> m_artifacts;
    QSet<QString> m_collapsedGroups;
    QString m_sheetForTheme;
    QString m_sheetCache;

    QWidget *m_header = nullptr;
    ElidedLabel *m_repoLabel = nullptr;
    QToolButton *m_refreshButton = nullptr;
    QToolButton *m_moreButton = nullptr;
    QTreeWidget *m_tree = nullptr;
    QLabel *m_emptyLabel = nullptr;
    QLabel *m_statusLabel = nullptr;
    QPointer<ArtifactRowWidget> m_selectedRow;

    explicit Impl(GitArtifactPanel *owner) : q(owner) {
        buildUi();
        connect(&ThemeManager::instance(), &ThemeManager::themeChanged, q, [this] {
            q->setStyleSheet(styleSheet());
            refresh();
        });
    }

    QString styleSheet() {
        const ThemeManager &t = ThemeManager::instance();
        const QString key = t.themeId();
        if (m_sheetForTheme == key && !m_sheetCache.isEmpty()) return m_sheetCache;
        auto N = [&t](const QString &k) { return t.color(k).name(); };
        QString s;
        s += QStringLiteral("#artifactView { background: transparent; }\n");
        s += QStringLiteral("#artifactView QLabel { color: %1; background: transparent; font-size: 12px; }\n")
                 .arg(N(ThemeKeys::text));
        s += QStringLiteral("#artifactView QLabel#artifactRepoLabel { font-weight: 600; }\n");
        s += QStringLiteral("#artifactView QLabel#artifactGroupTitle { font-size: 11px; font-weight: 600; }\n");
        s += QStringLiteral("#artifactView QLabel#artifactCount { color: %1; font-size: 10px; background: %2; border-radius: 8px; padding: 0 5px; min-width: 12px; }\n")
                 .arg(N(ThemeKeys::secondaryText), N(ThemeKeys::buttonBackground));
        s += QStringLiteral("#artifactView QLabel#artifactDescription { color: %1; font-size: 10px; }\n")
                 .arg(N(ThemeKeys::secondaryText));
        s += QStringLiteral("#artifactView QLabel#artifactTimestamp { color: %1; font-size: 10px; }\n")
                 .arg(N(ThemeKeys::secondaryText));
        s += QStringLiteral("#artifactView QLabel#artifactEmpty { color: %1; font-size: 12px; padding: 20px; }\n")
                 .arg(N(ThemeKeys::secondaryText));
        s += QStringLiteral("#artifactView QLabel#artifactStatus { color: %1; font-size: 11px; border-top: 1px solid %2; padding: 4px 10px; }\n")
                 .arg(N(ThemeKeys::secondaryText), N(ThemeKeys::divider));
        s += QStringLiteral("#artifactView QToolButton { border: 0; background: transparent; color: %1; padding: 2px; border-radius: 5px; }\n")
                 .arg(N(ThemeKeys::text));
        s += QStringLiteral("#artifactView QToolButton:hover { background: %1; }\n").arg(N(ThemeKeys::sidebarHover));
        s += QStringLiteral("#artifactView QToolButton#artifactRowAction, #artifactView QToolButton#artifactGroupAction, #artifactView QToolButton#artifactChevron { padding: 0; border: none; background: transparent; }\n");
        s += QStringLiteral("#artifactView QToolButton#artifactRowAction:hover, #artifactView QToolButton#artifactGroupAction:hover, #artifactView QToolButton#artifactChevron:hover { background: %1; }\n")
                 .arg(N(ThemeKeys::sidebarHover));
        s += QStringLiteral("#artifactView QTreeWidget { background: transparent; border: 0; outline: 0; padding: 0; }\n");
        s += QStringLiteral("#artifactView QTreeWidget::item { border: 0; padding: 0; margin: 0; background: transparent; }\n");
        s += QStringLiteral("#artifactView QTreeWidget::item:selected, #artifactView QTreeWidget::item:hover { background: transparent; }\n");
        m_sheetCache = s;
        m_sheetForTheme = key;
        return s;
    }

    void buildUi() {
        q->setObjectName(QStringLiteral("artifactView"));
        auto *l = new QVBoxLayout(q);
        l->setContentsMargins(0, 0, 0, 0);
        l->setSpacing(0);
        q->setStyleSheet(styleSheet());

        m_header = new QWidget(q);
        m_header->setObjectName(QStringLiteral("artifactHeader"));
        auto *hl = new QHBoxLayout(m_header);
        hl->setContentsMargins(10, 6, 8, 4);
        hl->setSpacing(3);
        auto *repoIcon = new QLabel(m_header);
        repoIcon->setPixmap(iconFor(QStringLiteral("git-branch")).pixmap(14, 14));
        hl->addWidget(repoIcon);
        m_repoLabel = new ElidedLabel(m_header);
        m_repoLabel->setObjectName(QStringLiteral("artifactRepoLabel"));
        m_repoLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_repoLabel->setMinimumWidth(40);
        hl->addWidget(m_repoLabel, 1);
        auto makeHeaderBtn = [this, hl](const QString &iconName, const QString &tip,
                                        const QString &objName, std::function<void()> fn) {
            auto *b = new QToolButton(m_header);
            b->setObjectName(objName);
            b->setIcon(iconFor(iconName));
            b->setIconSize(QSize(15, 15));
            b->setToolTip(tip);
            b->setAutoRaise(true);
            b->setCursor(Qt::PointingHandCursor);
            b->setFixedSize(24, 24);
            hl->addWidget(b);
            if (fn) QObject::connect(b, &QToolButton::clicked, q, [fn] { fn(); });
            return b;
        };
        m_refreshButton = makeHeaderBtn(QStringLiteral("refresh"), QStringLiteral("Refresh"),
                                        QStringLiteral("artifactRefreshButton"), [this] { refresh(); });
        m_moreButton = makeHeaderBtn(QStringLiteral("more"), QStringLiteral("More Actions..."),
                                     QStringLiteral("artifactMoreButton"), {});
        m_moreButton->setPopupMode(QToolButton::InstantPopup);
        auto *moreMenu = new QMenu(m_moreButton);
        moreMenu->addAction(QStringLiteral("Expand All"), q, [this] { setAllGroupsExpanded(true); });
        moreMenu->addAction(QStringLiteral("Collapse All"), q, [this] { setAllGroupsExpanded(false); });
        moreMenu->addSeparator();
        moreMenu->addAction(QStringLiteral("Refresh"), q, [this] { refresh(); });
        m_moreButton->setMenu(moreMenu);
        l->addWidget(m_header);

        m_tree = new QTreeWidget(q);
        m_tree->setObjectName(QStringLiteral("artifactTree"));
        m_tree->setHeaderHidden(true);
        m_tree->setFrameShape(QFrame::NoFrame);
        m_tree->setRootIsDecorated(false);
        m_tree->setIndentation(0);
        m_tree->setUniformRowHeights(false);
        m_tree->setMouseTracking(true);
        m_tree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_tree->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
        m_tree->setFocusPolicy(Qt::NoFocus);
        m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::connect(m_tree, &QTreeWidget::customContextMenuRequested, q,
                         [this](const QPoint &pos) { showContextMenu(pos); });
        QObject::connect(m_tree, &QTreeWidget::currentItemChanged, q,
                         [this](QTreeWidgetItem *cur, QTreeWidgetItem *) {
                             auto *row = cur ? dynamic_cast<ArtifactRowWidget *>(m_tree->itemWidget(cur, 0)) : nullptr;
                             if (m_selectedRow && m_selectedRow != row) m_selectedRow->setSelected(false);
                             m_selectedRow = row;
                             if (row) row->setSelected(true);
                         });
        QObject::connect(m_tree, &QTreeWidget::itemExpanded, q, [this](QTreeWidgetItem *item) {
            const int kind = item->data(0, ARoleKind).toInt();
            if (kind == 0) {
                const QString group = item->data(0, ARoleGroup).toString();
                m_collapsedGroups.remove(group);
                updateItemChevron(item);
            } else if (kind == 1) {
                updateItemChevron(item);
            }
        });
        QObject::connect(m_tree, &QTreeWidget::itemCollapsed, q, [this](QTreeWidgetItem *item) {
            const int kind = item->data(0, ARoleKind).toInt();
            if (kind == 0) {
                const QString group = item->data(0, ARoleGroup).toString();
                m_collapsedGroups.insert(group);
                updateItemChevron(item);
            } else if (kind == 1) {
                updateItemChevron(item);
            }
        });
        l->addWidget(m_tree, 1);

        m_emptyLabel = new QLabel(q);
        m_emptyLabel->setObjectName(QStringLiteral("artifactEmpty"));
        m_emptyLabel->setAlignment(Qt::AlignCenter);
        m_emptyLabel->setWordWrap(true);
        m_emptyLabel->hide();
        l->addWidget(m_emptyLabel, 1);

        m_statusLabel = new QLabel(q);
        m_statusLabel->setObjectName(QStringLiteral("artifactStatus"));
        m_statusLabel->setWordWrap(true);
        m_statusLabel->hide();
        l->addWidget(m_statusLabel);
    }

    QString gitDir() const { return m_gitRoot.isEmpty() ? m_root : m_gitRoot; }

    bool runGit(const QStringList &args, QString *output = nullptr, int timeoutMs = 30000) {
        QProcess p;
        p.setProcessEnvironment(ChildEnv::sanitized());
        p.setWorkingDirectory(gitDir());
        p.start(QStringLiteral("git"), args);
        if (!p.waitForFinished(timeoutMs)) {
            p.kill();
            p.waitForFinished(1500);
            if (output) *output = QStringLiteral("git timed out");
            return false;
        }
        QString out = QString::fromUtf8(p.readAllStandardOutput());
        const QString err = QString::fromUtf8(p.readAllStandardError());
        if (!err.trimmed().isEmpty())
            out = out.trimmed().isEmpty() ? err.trimmed()
                                          : out.trimmed() + QLatin1Char('\n') + err.trimmed();
        if (output) *output = out.trimmed();
        return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
    }

    void setStatus(const QString &text) {
        m_statusLabel->setText(text);
        m_statusLabel->setVisible(!text.trimmed().isEmpty());
    }

    bool resolveRoot() {
        m_gitRoot.clear();
        QString out;
        if (!runGit({QStringLiteral("rev-parse"), QStringLiteral("--is-inside-work-tree")}, &out)
            || out.trimmed() != QStringLiteral("true"))
            return false;
        if (runGit({QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")}, &out)
            && !out.trimmed().isEmpty())
            m_gitRoot = QDir::cleanPath(out.trimmed());
        else
            m_gitRoot = m_root;
        return true;
    }

    QToolButton *makeActionButton(QWidget *parent, const QString &iconName, const QString &tip,
                                  const QString &objName, int size = 20, int iconSize = 12) {
        auto *b = new QToolButton(parent);
        b->setObjectName(objName);
        if (!iconName.isEmpty()) b->setIcon(iconFor(iconName));
        b->setIconSize(QSize(iconSize, iconSize));
        b->setToolTip(tip);
        b->setAutoRaise(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setFixedSize(size, size);
        b->setFocusPolicy(Qt::NoFocus);
        return b;
    }

    void updateItemChevron(QTreeWidgetItem *item) {
        if (!item) return;
        QWidget *row = m_tree->itemWidget(item, 0);
        if (!row) return;
        if (auto *b = row->findChild<QToolButton *>(QStringLiteral("artifactChevron")))
            b->setIcon(iconFor(item->isExpanded() ? QStringLiteral("chevron-down")
                                                   : QStringLiteral("chevron-right")));
        if (auto *icon = row->findChild<QLabel *>(QStringLiteral("artifactFolderIcon")))
            icon->setPixmap(FileIcons::folderIcon(item->isExpanded()).pixmap(15, 15));
    }

    void selectRow(ArtifactRowWidget *row, QTreeWidgetItem *item) {
        if (m_selectedRow && m_selectedRow != row) m_selectedRow->setSelected(false);
        m_selectedRow = row;
        if (row) row->setSelected(true);
        if (item) m_tree->setCurrentItem(item);
    }

    QString groupTitle(const QString &group) const {
        if (group == QStringLiteral("branches")) return QStringLiteral("Branches");
        if (group == QStringLiteral("stashes")) return QStringLiteral("Stashes");
        if (group == QStringLiteral("tags")) return QStringLiteral("Tags");
        if (group == QStringLiteral("worktrees")) return QStringLiteral("Worktrees");
        return group;
    }

    QString groupIcon(const QString &group) const {
        if (group == QStringLiteral("branches")) return QStringLiteral("git-branch");
        if (group == QStringLiteral("stashes")) return QStringLiteral("history");
        if (group == QStringLiteral("tags")) return QStringLiteral("star");
        if (group == QStringLiteral("worktrees")) return QStringLiteral("git-fork");
        return QStringLiteral("folder");
    }

    ArtifactRowWidget *makeGroupRow(QTreeWidgetItem *item, const QString &groupId, int count) {
        auto *row = new ArtifactRowWidget(kArtifactRowHeight, m_tree);
        auto *hl = new QHBoxLayout(row);
        hl->setContentsMargins(8, 0, 6, 0);
        hl->setSpacing(4);
        auto *chev = makeActionButton(row, item->isExpanded() ? QStringLiteral("chevron-down")
                                                              : QStringLiteral("chevron-right"),
                                      QStringLiteral("Expand/Collapse"), QStringLiteral("artifactChevron"),
                                      16, 12);
        hl->addWidget(chev);
        QObject::connect(chev, &QToolButton::clicked, q, [item] {
            item->setExpanded(!item->isExpanded());
        });
        auto *icon = new QLabel(row);
        icon->setObjectName(QStringLiteral("artifactGroupIcon"));
        icon->setPixmap(iconFor(groupIcon(groupId)).pixmap(15, 15));
        icon->setFixedSize(15, 15);
        icon->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(icon);
        auto *title = new ElidedLabel(row);
        title->setObjectName(QStringLiteral("artifactGroupTitle"));
        title->setText(groupTitle(groupId));
        title->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        title->setMinimumWidth(30);
        title->color = ThemeManager::instance().color(ThemeKeys::text);
        title->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(title);
        auto *badge = new QLabel(QString::number(count), row);
        badge->setObjectName(QStringLiteral("artifactCount"));
        badge->setAlignment(Qt::AlignCenter);
        badge->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(badge);
        hl->addStretch(1);

        if (groupId == QStringLiteral("branches")) {
            auto *add = makeActionButton(row, QStringLiteral("plus"), QStringLiteral("Create Branch..."),
                                         QStringLiteral("artifactGroupAction"));
            QObject::connect(add, &QToolButton::clicked, q, [this] { createBranch(); });
            hl->addWidget(add);
        } else if (groupId == QStringLiteral("tags")) {
            auto *add = makeActionButton(row, QStringLiteral("plus"), QStringLiteral("Create Tag..."),
                                         QStringLiteral("artifactGroupAction"));
            QObject::connect(add, &QToolButton::clicked, q, [this] { createTag(); });
            hl->addWidget(add);
        } else if (groupId == QStringLiteral("worktrees")) {
            auto *add = makeActionButton(row, QStringLiteral("plus"), QStringLiteral("Create Worktree..."),
                                         QStringLiteral("artifactGroupAction"));
            QObject::connect(add, &QToolButton::clicked, q, [this] { createWorktree(); });
            hl->addWidget(add);
        } else if (groupId == QStringLiteral("stashes")) {
            auto *add = makeActionButton(row, QStringLiteral("plus"), QStringLiteral("Stash..."),
                                         QStringLiteral("artifactGroupAction"));
            QObject::connect(add, &QToolButton::clicked, q, [this, add] {
                QMenu menu(q);
                menu.addAction(QStringLiteral("Stash Changes"), q, [this] { stashPush(false, false); });
                menu.addAction(QStringLiteral("Stash Changes (Include Untracked)"), q, [this] { stashPush(true, false); });
                menu.addAction(QStringLiteral("Stash Changes (Staged)"), q, [this] { stashPush(false, true); });
                menu.exec(add->mapToGlobal(QPoint(0, add->height())));
            });
            hl->addWidget(add);
        }

        row->onClick = [this, row, item] {
            selectRow(row, item);
            item->setExpanded(!item->isExpanded());
        };
        row->onDoubleClick = [item] { item->setExpanded(!item->isExpanded()); };
        row->onContext = [this, row, item, groupId](const QPoint &globalPos) {
            selectRow(row, item);
            showGroupMenu(groupId, globalPos);
        };
        return row;
    }

    ArtifactRowWidget *makeFolderRow(QTreeWidgetItem *item, const QString &name, int depth) {
        auto *row = new ArtifactRowWidget(kArtifactRowHeight, m_tree);
        auto *hl = new QHBoxLayout(row);
        hl->setContentsMargins(8 + depth * 14, 0, 6, 0);
        hl->setSpacing(4);
        auto *chev = makeActionButton(row, item->isExpanded() ? QStringLiteral("chevron-down")
                                                              : QStringLiteral("chevron-right"),
                                      QStringLiteral("Expand/Collapse"), QStringLiteral("artifactChevron"),
                                      16, 12);
        hl->addWidget(chev);
        QObject::connect(chev, &QToolButton::clicked, q, [item] {
            item->setExpanded(!item->isExpanded());
        });
        auto *icon = new QLabel(row);
        icon->setObjectName(QStringLiteral("artifactFolderIcon"));
        icon->setPixmap(FileIcons::folderIcon(item->isExpanded()).pixmap(15, 15));
        icon->setFixedSize(15, 15);
        icon->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(icon);
        auto *label = new ElidedLabel(row);
        label->setObjectName(QStringLiteral("artifactFolderName"));
        label->setText(name);
        label->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        label->setMinimumWidth(20);
        label->elideMode = Qt::ElideMiddle;
        label->color = ThemeManager::instance().color(ThemeKeys::treeForeground);
        label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(label, 1);
        row->onClick = [this, row, item] { selectRow(row, item); };
        row->onDoubleClick = [item] { item->setExpanded(!item->isExpanded()); };
        row->onContext = [this, row, item](const QPoint &globalPos) {
            selectRow(row, item);
            QMenu menu(q);
            menu.addAction(item->isExpanded() ? QStringLiteral("Collapse") : QStringLiteral("Expand"),
                           q, [item] { item->setExpanded(!item->isExpanded()); });
            menu.exec(globalPos);
        };
        return row;
    }

    ArtifactRowWidget *makeArtifactRow(QTreeWidgetItem *item, const Artifact &a, int depth) {
        auto *row = new ArtifactRowWidget(kArtifactRowHeight, m_tree);
        auto *hl = new QHBoxLayout(row);
        hl->setContentsMargins(8 + depth * 14, 0, 6, 0);
        hl->setSpacing(5);
        auto *icon = new QLabel(row);
        icon->setObjectName(QStringLiteral("artifactIcon"));
        QString iconName = QStringLiteral("git-branch");
        if (a.type == QStringLiteral("tag")) iconName = QStringLiteral("star");
        else if (a.type == QStringLiteral("stash")) iconName = QStringLiteral("history");
        else if (a.type == QStringLiteral("worktree")) iconName = a.isMainWorktree ? QStringLiteral("folder-open")
                                                                                  : QStringLiteral("git-fork");
        icon->setPixmap(iconFor(iconName).pixmap(15, 15));
        icon->setFixedSize(15, 15);
        icon->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(icon);
        const QString displayName = a.type == QStringLiteral("branch") || a.type == QStringLiteral("tag")
            ? (a.name.section(QLatin1Char('/'), -1))
            : a.name;
        auto *name = new ElidedLabel(row);
        name->setObjectName(QStringLiteral("artifactName"));
        name->setText(displayName);
        name->setToolTip(a.name);
        name->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        name->setMinimumWidth(20);
        name->elideMode = Qt::ElideMiddle;
        name->color = ThemeManager::instance().color(ThemeKeys::treeForeground);
        name->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(name);
        if (a.isHead) {
            auto *head = new QLabel(QStringLiteral("HEAD"), row);
            head->setStyleSheet(QStringLiteral("background: %1; color: %2; border-radius: 7px; padding: 1px 5px; font-size: 9px; font-weight: 600;")
                                    .arg(ThemeManager::instance().color(ThemeKeys::accent).name(),
                                         ThemeManager::instance().color(ThemeKeys::accentForeground).name()));
            head->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            hl->addWidget(head);
        }
        auto *desc = new ElidedLabel(row);
        desc->setObjectName(QStringLiteral("artifactDescription"));
        desc->setText(a.description);
        desc->setToolTip(a.description);
        desc->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        desc->setMinimumWidth(0);
        desc->elideMode = Qt::ElideRight;
        desc->color = ThemeManager::instance().color(ThemeKeys::secondaryText);
        QFont df = desc->font();
        df.setPixelSize(10);
        desc->setFont(df);
        desc->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(desc, 1);

        if (a.type == QStringLiteral("branch")) {
            auto *checkout = makeActionButton(row, QStringLiteral("check"),
                                              a.isHead ? QStringLiteral("Current Branch")
                                                       : QStringLiteral("Checkout Branch"),
                                              QStringLiteral("artifactRowAction"));
            checkout->setEnabled(!a.isHead);
            QObject::connect(checkout, &QToolButton::clicked, q, [this, name = a.name] { checkoutBranch(name); });
            hl->addWidget(checkout);
        } else if (a.type == QStringLiteral("tag")) {
            auto *checkout = makeActionButton(row, QStringLiteral("check"), QStringLiteral("Checkout Tag (Detached)"),
                                              QStringLiteral("artifactRowAction"));
            QObject::connect(checkout, &QToolButton::clicked, q, [this, name = a.name] { checkoutTag(name); });
            hl->addWidget(checkout);
        } else if (a.type == QStringLiteral("stash")) {
            auto *apply = makeActionButton(row, QStringLiteral("arrow-down"), QStringLiteral("Apply Stash"),
                                           QStringLiteral("artifactRowAction"));
            QObject::connect(apply, &QToolButton::clicked, q, [this, ref = a.ref] { stashApply(ref); });
            hl->addWidget(apply);
        } else if (a.type == QStringLiteral("worktree")) {
            auto *open = makeActionButton(row, QStringLiteral("external"), QStringLiteral("Open Worktree"),
                                          QStringLiteral("artifactRowAction"));
            open->setEnabled(!a.isCurrentWorktree);
            QObject::connect(open, &QToolButton::clicked, q, [this, path = a.path] { openWorktree(path); });
            hl->addWidget(open);
        }

        if (!a.description.isEmpty() && a.type == QStringLiteral("stash")) {
            // stash branch name is already the description; keep layout compact
        }
        const QString ts = relativeTime(a.timestamp);
        if (!ts.isEmpty()) {
            auto *time = new QLabel(ts, row);
            time->setObjectName(QStringLiteral("artifactTimestamp"));
            time->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            hl->addWidget(time);
        }

        row->onClick = [this, row, item] { selectRow(row, item); };
        row->onDoubleClick = [this, row, a, item] {
            selectRow(row, item);
            if (a.type == QStringLiteral("branch") && !a.isHead) checkoutBranch(a.name);
            else if (a.type == QStringLiteral("tag")) checkoutTag(a.name);
            else if (a.type == QStringLiteral("stash")) stashApply(a.ref);
            else if (a.type == QStringLiteral("worktree") && !a.isCurrentWorktree) openWorktree(a.path);
        };
        row->onContext = [this, row, item, a](const QPoint &globalPos) {
            selectRow(row, item);
            showArtifactMenu(a, globalPos);
        };
        return row;
    }

    ArtifactRowWidget *makeEmptyGroupRow(QTreeWidgetItem *item, const QString &text) {
        auto *row = new ArtifactRowWidget(kArtifactRowHeight, m_tree);
        auto *hl = new QHBoxLayout(row);
        hl->setContentsMargins(28, 0, 6, 0);
        auto *label = new QLabel(text, row);
        label->setObjectName(QStringLiteral("artifactDescription"));
        label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(label);
        hl->addStretch(1);
        row->onClick = [this, row, item] { selectRow(row, item); };
        return row;
    }

    void compressNode(FolderNode *node) {
        for (FolderNode *c : node->children) {
            while (c->artifactIndices.isEmpty() && c->children.size() == 1) {
                FolderNode *gc = c->children.first();
                c->name += QLatin1Char('/') + gc->name;
                c->relPath = gc->relPath;
                c->children = gc->children;
                c->artifactIndices = gc->artifactIndices;
                c->byName = gc->byName;
                gc->children.clear();
                gc->artifactIndices.clear();
                gc->byName.clear();
                delete gc;
            }
            compressNode(c);
        }
    }

    void sortNode(FolderNode *node, const QVector<Artifact> &artifacts) {
        std::sort(node->children.begin(), node->children.end(),
                  [](FolderNode *a, FolderNode *b) {
                      return QString::localeAwareCompare(a->name, b->name) < 0;
                  });
        std::sort(node->artifactIndices.begin(), node->artifactIndices.end(),
                  [&artifacts](int a, int b) {
                      return QString::localeAwareCompare(artifacts.at(a).name, artifacts.at(b).name) < 0;
                  });
        for (FolderNode *c : node->children) sortNode(c, artifacts);
    }

    void freeNode(FolderNode *node) {
        for (FolderNode *c : node->children) freeNode(c);
        delete node;
    }

    void addGroup(const QString &groupId, const QList<Artifact> &artifacts, bool supportsFolders) {
        QTreeWidgetItem *groupItem = new QTreeWidgetItem(m_tree);
        groupItem->setData(0, ARoleKind, 0);
        groupItem->setData(0, ARoleGroup, groupId);
        groupItem->setSizeHint(0, QSize(0, kArtifactRowHeight));
        groupItem->setExpanded(!m_collapsedGroups.contains(groupId));
        auto *groupRow = makeGroupRow(groupItem, groupId, artifacts.size());
        m_tree->setItemWidget(groupItem, 0, groupRow);

        if (artifacts.isEmpty()) {
            auto *emptyItem = new QTreeWidgetItem(groupItem);
            emptyItem->setData(0, ARoleKind, 3);
            emptyItem->setSizeHint(0, QSize(0, kArtifactRowHeight));
            m_tree->setItemWidget(emptyItem, 0, makeEmptyGroupRow(emptyItem, QStringLiteral("None")));
            return;
        }
        QVector<int> indices;
        for (const Artifact &a : artifacts) {
            indices.append(m_artifacts.size());
            m_artifacts.append(a);
        }
        if (!supportsFolders) {
            for (int idx : indices) {
                auto *item = new QTreeWidgetItem(groupItem);
                item->setData(0, ARoleKind, 2);
                item->setData(0, ARoleGroup, groupId);
                item->setData(0, ARoleArtifactIndex, idx);
                item->setSizeHint(0, QSize(0, kArtifactRowHeight));
                m_tree->setItemWidget(item, 0, makeArtifactRow(item, m_artifacts.at(idx), 0));
            }
            return;
        }
        FolderNode *root = new FolderNode;
        for (int idx : indices) {
            const QStringList parts = m_artifacts.at(idx).name.split(QLatin1Char('/'));
            FolderNode *node = root;
            for (int p = 0; p < parts.size() - 1; ++p) {
                const QString seg = parts.at(p);
                FolderNode *child = node->byName.value(seg);
                if (!child) {
                    child = new FolderNode;
                    child->name = seg;
                    child->relPath = node == root ? seg : node->relPath + QLatin1Char('/') + seg;
                    node->children.append(child);
                    node->byName.insert(seg, child);
                }
                node = child;
            }
            node->artifactIndices.append(idx);
        }
        compressNode(root);
        sortNode(root, m_artifacts);
        std::function<void(FolderNode *, QTreeWidgetItem *, int)> addNode =
            [&](FolderNode *node, QTreeWidgetItem *parentItem, int depth) {
                for (FolderNode *folder : node->children) {
                    auto *folderItem = new QTreeWidgetItem(parentItem);
                    folderItem->setData(0, ARoleKind, 1);
                    folderItem->setData(0, ARoleGroup, groupId);
                    folderItem->setData(0, ARoleFolderPath, folder->relPath);
                    folderItem->setSizeHint(0, QSize(0, kArtifactRowHeight));
                    folderItem->setExpanded(true);
                    m_tree->setItemWidget(folderItem, 0, makeFolderRow(folderItem, folder->name, depth));
                    addNode(folder, folderItem, depth + 1);
                }
                for (int idx : node->artifactIndices) {
                    auto *item = new QTreeWidgetItem(parentItem);
                    item->setData(0, ARoleKind, 2);
                    item->setData(0, ARoleGroup, groupId);
                    item->setData(0, ARoleArtifactIndex, idx);
                    item->setSizeHint(0, QSize(0, kArtifactRowHeight));
                    m_tree->setItemWidget(item, 0, makeArtifactRow(item, m_artifacts.at(idx), depth));
                }
            };
        addNode(root, groupItem, 0);
        freeNode(root);
    }

    void loadBranches(QList<Artifact> &out) {
        QString text;
        if (!runGit({QStringLiteral("for-each-ref"), QStringLiteral("--sort=-creatordate"),
                     QStringLiteral("--format=%(refname:short)%00%(objectname:short)%00%(subject)%00%(committerdate:unix)%00%(HEAD)"),
                     QStringLiteral("refs/heads")}, &text))
            return;
        for (const QString &line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            const QStringList f = line.split(QChar(0));
            if (f.size() < 4) continue;
            Artifact a;
            a.type = QStringLiteral("branch");
            a.name = f.at(0).trimmed();
            if (a.name.isEmpty()) continue;
            a.shortHash = f.at(1).trimmed();
            a.subject = f.at(2).trimmed();
            a.description = a.shortHash + (a.subject.isEmpty() ? QString() : QStringLiteral(" \u2022 ") + a.subject);
            a.timestamp = f.at(3).trimmed().toLongLong();
            a.isHead = f.size() > 4 && f.at(4).trimmed() == QStringLiteral("*");
            a.ref = a.name;
            out.append(a);
        }
    }

    void loadTags(QList<Artifact> &out) {
        QString text;
        if (!runGit({QStringLiteral("for-each-ref"), QStringLiteral("--sort=-creatordate"),
                     QStringLiteral("--format=%(refname:short)%00%(objectname:short)%00%(subject)%00%(creatordate:unix)"),
                     QStringLiteral("refs/tags")}, &text))
            return;
        for (const QString &line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            const QStringList f = line.split(QChar(0));
            if (f.size() < 3) continue;
            Artifact a;
            a.type = QStringLiteral("tag");
            a.name = f.at(0).trimmed();
            if (a.name.isEmpty()) continue;
            a.shortHash = f.at(1).trimmed();
            a.subject = f.at(2).trimmed();
            a.description = a.shortHash + (a.subject.isEmpty() ? QString() : QStringLiteral(" \u2022 ") + a.subject);
            a.timestamp = f.size() > 3 ? f.at(3).trimmed().toLongLong() : 0;
            a.ref = a.name;
            out.append(a);
        }
    }

    void loadStashes(QList<Artifact> &out) {
        QString text;
        if (!runGit({QStringLiteral("stash"), QStringLiteral("list"),
                     QStringLiteral("--format=%gd%x1f%gs%x1f%ct")}, &text))
            return;
        static const QRegularExpression branchRe(QStringLiteral("^(?:WIP on|On) ([^:]+):"));
        for (const QString &line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            const QStringList f = line.split(QChar(0x1f));
            if (f.size() < 2) continue;
            Artifact a;
            a.type = QStringLiteral("stash");
            a.ref = f.at(0).trimmed();
            a.name = f.at(1).trimmed();
            if (a.ref.isEmpty()) continue;
            const QRegularExpressionMatch m = branchRe.match(a.name);
            a.description = m.hasMatch() ? m.captured(1) : QString();
            a.timestamp = f.size() > 2 ? f.at(2).trimmed().toLongLong() : 0;
            out.append(a);
        }
    }

    void loadWorktrees(QList<Artifact> &out) {
        QString text;
        if (!runGit({QStringLiteral("worktree"), QStringLiteral("list"), QStringLiteral("--porcelain")}, &text))
            return;
        Artifact current;
        bool hasCurrent = false;
        bool first = true;
        auto flush = [&] {
            if (!hasCurrent) return;
            current.isMainWorktree = first;
            first = false;
            current.type = QStringLiteral("worktree");
            current.name = QFileInfo(current.path).fileName();
            if (current.name.isEmpty()) current.name = current.path;
            current.isCurrentWorktree = QDir::cleanPath(current.path) == QDir::cleanPath(m_root);
            QStringList bits;
            bits << (current.ref.isEmpty() ? QStringLiteral("detached") : current.ref);
            if (!current.shortHash.isEmpty()) bits << current.shortHash;
            if (!current.subject.isEmpty()) bits << current.subject;
            current.description = bits.join(QStringLiteral(" \u2022 "));
            out.append(current);
            current = Artifact();
            hasCurrent = false;
        };
        for (const QString &rawLine : text.split(QLatin1Char('\n'))) {
            const QString line = rawLine.trimmed();
            if (line.isEmpty()) {
                flush();
                continue;
            }
            if (line.startsWith(QStringLiteral("worktree "))) {
                if (hasCurrent) flush();
                current = Artifact();
                hasCurrent = true;
                current.path = line.mid(9).trimmed();
            } else if (line.startsWith(QStringLiteral("HEAD "))) {
                current.shortHash = line.mid(5).trimmed().left(7);
                if (!current.shortHash.isEmpty()) {
                    QString subj;
                    if (runGit({QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%s"),
                                current.shortHash}, &subj))
                        current.subject = subj.trimmed();
                }
            } else if (line.startsWith(QStringLiteral("branch "))) {
                QString branch = line.mid(7).trimmed();
                if (branch.startsWith(QStringLiteral("refs/heads/"))) branch = branch.mid(11);
                current.ref = branch;
            } else if (line == QStringLiteral("detached")) {
                current.ref.clear();
            }
        }
        flush();
    }

    void refresh() {
        m_tree->clear();
        m_artifacts.clear();
        m_selectedRow = nullptr;
        if (m_root.isEmpty()) {
            m_tree->hide();
            m_repoLabel->setText(QStringLiteral("\u2014"));
            m_emptyLabel->setText(QStringLiteral("Open a folder to view branches, tags, stashes and worktrees."));
            m_emptyLabel->show();
            setStatus(QString());
            return;
        }
        if (!resolveRoot()) {
            m_tree->hide();
            m_repoLabel->setText(QStringLiteral("\u2014"));
            m_emptyLabel->setText(QStringLiteral("The folder currently open doesn't have a Git repository."));
            m_emptyLabel->show();
            setStatus(QString());
            return;
        }
        m_emptyLabel->hide();
        m_tree->show();
        m_repoLabel->setText(QFileInfo(m_gitRoot).fileName());
        m_repoLabel->setToolTip(m_gitRoot);
        QList<Artifact> branches, stashes, tags, worktrees;
        loadBranches(branches);
        loadStashes(stashes);
        loadTags(tags);
        loadWorktrees(worktrees);
        QSignalBlocker blocker(m_tree);
        m_tree->setUpdatesEnabled(false);
        addGroup(QStringLiteral("branches"), branches, true);
        addGroup(QStringLiteral("stashes"), stashes, false);
        addGroup(QStringLiteral("tags"), tags, true);
        addGroup(QStringLiteral("worktrees"), worktrees, false);
        m_tree->setUpdatesEnabled(true);
    }

    void setAllGroupsExpanded(bool expanded) {
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
            QTreeWidgetItem *item = m_tree->topLevelItem(i);
            if (item->data(0, ARoleKind).toInt() != 0) continue;
            const QString group = item->data(0, ARoleGroup).toString();
            if (expanded) m_collapsedGroups.remove(group);
            else m_collapsedGroups.insert(group);
            item->setExpanded(expanded);
            updateItemChevron(item);
        }
    }

    bool confirm(const QString &title, const QString &text, const QString &accept) {
        QMessageBox box(QMessageBox::Warning, title, text, QMessageBox::NoButton, q);
        QPushButton *yes = box.addButton(accept, QMessageBox::AcceptRole);
        box.addButton(QStringLiteral("Cancel"), QMessageBox::RejectRole);
        box.exec();
        return box.clickedButton() == yes;
    }

    bool runMutation(const QStringList &args, const QString &label) {
        QString out;
        const bool ok = runGit(args, &out, 120000);
        setStatus(ok ? (out.trimmed().isEmpty() ? label + QStringLiteral(" completed.") : out)
                     : (out.trimmed().isEmpty() ? label + QStringLiteral(" failed.") : out));
        if (ok) {
            emit q->repositoryChanged();
            refresh();
        }
        return ok;
    }

    void checkoutBranch(const QString &name) {
        if (name.isEmpty()) return;
        runMutation({QStringLiteral("checkout"), name}, QStringLiteral("Checkout branch"));
    }

    void mergeBranch(const QString &name) {
        runMutation({QStringLiteral("merge"), QStringLiteral("--no-edit"), name}, QStringLiteral("Merge branch"));
    }

    void rebaseOnto(const QString &name) {
        runMutation({QStringLiteral("rebase"), name}, QStringLiteral("Rebase"));
    }

    void deleteBranch(const QString &name) {
        if (!confirm(QStringLiteral("Delete Branch"),
                     QStringLiteral("Are you sure you want to delete branch '%1'?").arg(name),
                     QStringLiteral("Delete Branch")))
            return;
        runMutation({QStringLiteral("branch"), QStringLiteral("-d"), name}, QStringLiteral("Delete branch"));
    }

    void checkoutTag(const QString &name) {
        if (name.isEmpty()) return;
        runMutation({QStringLiteral("checkout"), QStringLiteral("--detach"), name}, QStringLiteral("Checkout tag"));
    }

    void deleteTag(const QString &name) {
        if (!confirm(QStringLiteral("Delete Tag"),
                     QStringLiteral("Are you sure you want to delete tag '%1'?").arg(name),
                     QStringLiteral("Delete Tag")))
            return;
        runMutation({QStringLiteral("tag"), QStringLiteral("-d"), name}, QStringLiteral("Delete tag"));
    }

    void stashApply(const QString &ref) {
        runMutation({QStringLiteral("stash"), QStringLiteral("apply"), ref}, QStringLiteral("Apply stash"));
    }

    void stashPop(const QString &ref) {
        runMutation({QStringLiteral("stash"), QStringLiteral("pop"), ref}, QStringLiteral("Pop stash"));
    }

    void stashDrop(const QString &ref) {
        if (!confirm(QStringLiteral("Drop Stash"),
                     QStringLiteral("Are you sure you want to drop '%1'?").arg(ref),
                     QStringLiteral("Drop Stash")))
            return;
        runMutation({QStringLiteral("stash"), QStringLiteral("drop"), ref}, QStringLiteral("Drop stash"));
    }

    void createBranch() {
        bool ok = false;
        const QString name = QInputDialog::getText(q, QStringLiteral("Create Branch"),
                                                   QStringLiteral("Branch name:"), QLineEdit::Normal,
                                                   QString(), &ok).trimmed();
        if (!ok || name.isEmpty()) return;
        runMutation({QStringLiteral("checkout"), QStringLiteral("-b"), name}, QStringLiteral("Create branch"));
    }

    void createTag() {
        bool ok = false;
        const QString name = QInputDialog::getText(q, QStringLiteral("Create Tag"),
                                                   QStringLiteral("Tag name:"), QLineEdit::Normal,
                                                   QString(), &ok).trimmed();
        if (!ok || name.isEmpty()) return;
        runMutation({QStringLiteral("tag"), name}, QStringLiteral("Create tag"));
    }

    void stashPush(bool includeUntracked, bool stagedOnly) {
        bool ok = false;
        const QString message = QInputDialog::getText(q, QStringLiteral("Stash Changes"),
                                                      QStringLiteral("Stash message (optional):"),
                                                      QLineEdit::Normal, QString(), &ok).trimmed();
        if (!ok) return;
        QStringList args{QStringLiteral("stash"), QStringLiteral("push")};
        if (includeUntracked) args << QStringLiteral("-u");
        if (stagedOnly) args << QStringLiteral("--staged");
        if (!message.isEmpty()) args << QStringLiteral("-m") << message;
        runMutation(args, QStringLiteral("Stash changes"));
    }

    void createWorktree() {
        bool ok = false;
        const QString branch = QInputDialog::getText(q, QStringLiteral("Create Worktree"),
                                                     QStringLiteral("New branch name:"), QLineEdit::Normal,
                                                     QString(), &ok).trimmed();
        if (!ok || branch.isEmpty()) return;
        const QString defaultPath = QDir::cleanPath(
            QDir(m_gitRoot).absoluteFilePath(QStringLiteral("../") + QFileInfo(m_gitRoot).fileName()
                                             + QLatin1Char('-') + branch));
        const QString path = QInputDialog::getText(q, QStringLiteral("Create Worktree"),
                                                   QStringLiteral("Worktree path:"), QLineEdit::Normal,
                                                   defaultPath, &ok).trimmed();
        if (!ok || path.isEmpty()) return;
        runMutation({QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-b"),
                     branch, path}, QStringLiteral("Create worktree"));
    }

    void openWorktree(const QString &path) {
        if (!path.isEmpty()) emit q->openWorktreeRequested(path);
    }

    void showArtifactMenu(const Artifact &a, const QPoint &globalPos) {
        QMenu menu(q);
        auto add = [this, &menu](const QString &iconName, const QString &text, std::function<void()> fn,
                                 bool enabled = true) {
            QAction *act = menu.addAction(iconName.isEmpty() ? QIcon() : iconFor(iconName), text);
            act->setEnabled(enabled);
            if (fn) QObject::connect(act, &QAction::triggered, q, [fn] { fn(); });
            return act;
        };
        if (a.type == QStringLiteral("branch")) {
            add(QStringLiteral("check"), QStringLiteral("Checkout Branch"),
                [this, name = a.name] { checkoutBranch(name); }, !a.isHead);
            menu.addSeparator();
            add(QStringLiteral("git-branch"), QStringLiteral("Merge into Current Branch"),
                [this, name = a.name] { mergeBranch(name); }, !a.isHead);
            add(QStringLiteral("history"), QStringLiteral("Rebase Current Branch onto This"),
                [this, name = a.name] { rebaseOnto(name); }, !a.isHead);
            menu.addSeparator();
            add(QStringLiteral("copy"), QStringLiteral("Copy Branch Name"),
                [name = a.name] { QApplication::clipboard()->setText(name); });
            add(QStringLiteral("trash"), QStringLiteral("Delete Branch"),
                [this, name = a.name] { deleteBranch(name); }, !a.isHead);
        } else if (a.type == QStringLiteral("tag")) {
            add(QStringLiteral("check"), QStringLiteral("Checkout Tag (Detached)"),
                [this, name = a.name] { checkoutTag(name); });
            menu.addSeparator();
            add(QStringLiteral("copy"), QStringLiteral("Copy Tag Name"),
                [name = a.name] { QApplication::clipboard()->setText(name); });
            add(QStringLiteral("trash"), QStringLiteral("Delete Tag"),
                [this, name = a.name] { deleteTag(name); });
        } else if (a.type == QStringLiteral("stash")) {
            add(QStringLiteral("arrow-down"), QStringLiteral("Apply Stash"),
                [this, ref = a.ref] { stashApply(ref); });
            add(QStringLiteral("arrow-up"), QStringLiteral("Pop Stash"),
                [this, ref = a.ref] { stashPop(ref); });
            menu.addSeparator();
            add(QStringLiteral("copy"), QStringLiteral("Copy Stash Name"),
                [name = a.name] { QApplication::clipboard()->setText(name); });
            if (!a.description.isEmpty()) {
                add(QStringLiteral("copy"), QStringLiteral("Copy Branch Name"),
                    [name = a.description] { QApplication::clipboard()->setText(name); });
            }
            menu.addSeparator();
            add(QStringLiteral("trash"), QStringLiteral("Drop Stash"),
                [this, ref = a.ref] { stashDrop(ref); });
        } else if (a.type == QStringLiteral("worktree")) {
            add(QStringLiteral("external"), QStringLiteral("Open Worktree"),
                [this, path = a.path] { openWorktree(path); }, !a.isCurrentWorktree);
            add(QStringLiteral("files"), QStringLiteral("Copy Worktree Path"),
                [path = a.path] { QApplication::clipboard()->setText(path); });
        }
        menu.addSeparator();
        add(QStringLiteral("refresh"), QStringLiteral("Refresh"), [this] { refresh(); });
        menu.exec(globalPos);
    }

    void showGroupMenu(const QString &groupId, const QPoint &globalPos) {
        QMenu menu(q);
        const bool collapsed = m_collapsedGroups.contains(groupId);
        menu.addAction(collapsed ? QStringLiteral("Expand Group") : QStringLiteral("Collapse Group"),
                       q, [this, groupId, collapsed] {
                           if (collapsed) m_collapsedGroups.remove(groupId);
                           else m_collapsedGroups.insert(groupId);
                           refresh();
                       });
        menu.addSeparator();
        if (groupId == QStringLiteral("branches")) {
            menu.addAction(QStringLiteral("Create Branch..."), q, [this] { createBranch(); });
        } else if (groupId == QStringLiteral("tags")) {
            menu.addAction(QStringLiteral("Create Tag..."), q, [this] { createTag(); });
        } else if (groupId == QStringLiteral("stashes")) {
            menu.addAction(QStringLiteral("Stash Changes"), q, [this] { stashPush(false, false); });
            menu.addAction(QStringLiteral("Stash Changes (Include Untracked)"), q, [this] { stashPush(true, false); });
            menu.addAction(QStringLiteral("Stash Changes (Staged)"), q, [this] { stashPush(false, true); });
        } else if (groupId == QStringLiteral("worktrees")) {
            menu.addAction(QStringLiteral("Create Worktree..."), q, [this] { createWorktree(); });
        }
        menu.addSeparator();
        menu.addAction(QStringLiteral("Refresh"), q, [this] { refresh(); });
        menu.exec(globalPos);
    }

    void showContextMenu(const QPoint &pos) {
        QTreeWidgetItem *item = m_tree->itemAt(pos);
        if (!item) return;
        m_tree->setCurrentItem(item);
        const QPoint globalPos = m_tree->viewport()->mapToGlobal(pos);
        const int kind = item->data(0, ARoleKind).toInt();
        if (kind == 0) {
            showGroupMenu(item->data(0, ARoleGroup).toString(), globalPos);
        } else if (kind == 2) {
            const int idx = item->data(0, ARoleArtifactIndex).toInt();
            if (idx >= 0 && idx < m_artifacts.size()) showArtifactMenu(m_artifacts.at(idx), globalPos);
        } else if (kind == 1) {
            QMenu menu(q);
            menu.addAction(item->isExpanded() ? QStringLiteral("Collapse") : QStringLiteral("Expand"),
                           q, [item] { item->setExpanded(!item->isExpanded()); });
            menu.exec(globalPos);
        }
    }
};

GitArtifactPanel::GitArtifactPanel(QWidget *parent) : QWidget(parent), d(new Impl(this)) {}

GitArtifactPanel::~GitArtifactPanel() = default;

void GitArtifactPanel::setRoot(const QString &path) {
    d->m_root = path;
}

void GitArtifactPanel::refresh() {
    d->refresh();
}

void GitArtifactPanel::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    refresh();
}
