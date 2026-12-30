#include "ide/ui/GitPanel.h"
#include "ide/core/ChildEnv.h"
#include "ide/ui/FileIcons.h"
#include "ide/ui/Icons.h"
#include "ide/ui/Theme.h"
#include "ide/ui/ThemeManager.h"
#include "ide/ui/ToolSweep.h"
#include <QAbstractButton>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDir>
#include <QEnterEvent>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSet>
#include <QShortcut>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyleOption>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

constexpr int kRowHeight = 26;
constexpr int kMaxRenderedRows = 500;

enum ItemRole {
    RoleKind = Qt::UserRole,
    RoleGroup,
    RoleIndex,
    RoleRelPath,
    RoleAbsPath,
    RoleFolderPath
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

class ScmRowWidget : public QWidget {
public:
    explicit ScmRowWidget(QWidget *parent = nullptr) : QWidget(parent) {
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_Hover, true);
        setMouseTracking(true);
        setAutoFillBackground(false);
        setFixedHeight(kRowHeight);
    }

    std::function<void()> onClick;
    std::function<void()> onDoubleClick;
    std::function<void(const QPoint &)> onContext;
    void setSelected(bool selected) {
        if (m_selected == selected) return;
        m_selected = selected;
        update();
    }
    bool isSelected() const { return m_selected; }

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

class ScmGroupHeader : public QWidget {
public:
    explicit ScmGroupHeader(QWidget *parent = nullptr) : QWidget(parent) {
        setAttribute(Qt::WA_Hover, true);
        setMouseTracking(true);
    }
    std::function<void()> onToggle;

protected:
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->position().toPoint()) && onToggle)
            onToggle();
        QWidget::mouseReleaseEvent(e);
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
        if (!m_hover) return;
        QPainter p(this);
        p.fillRect(rect(), ThemeManager::instance().color(ThemeKeys::treeHover));
    }

private:
    bool m_hover = false;
};

QString conflictText(const QString &code) {
    if (code == QStringLiteral("DD")) return QStringLiteral("Conflict: Both Deleted");
    if (code == QStringLiteral("AU")) return QStringLiteral("Conflict: Added By Us");
    if (code == QStringLiteral("UD")) return QStringLiteral("Conflict: Deleted By Them");
    if (code == QStringLiteral("UA")) return QStringLiteral("Conflict: Added By Them");
    if (code == QStringLiteral("DU")) return QStringLiteral("Conflict: Deleted By Us");
    if (code == QStringLiteral("AA")) return QStringLiteral("Conflict: Both Added");
    if (code == QStringLiteral("UU")) return QStringLiteral("Conflict: Both Modified");
    return QStringLiteral("Conflict");
}

bool isConflictCode(const QString &code) {
    return code == QStringLiteral("DD") || code == QStringLiteral("AU")
        || code == QStringLiteral("UD") || code == QStringLiteral("UA")
        || code == QStringLiteral("DU") || code == QStringLiteral("AA")
        || code == QStringLiteral("UU");
}

QColor gitColorFor(const QString &letter) {
    const ThemeManager &t = ThemeManager::instance();
    QColor c;
    if (letter == QStringLiteral("M") || letter == QStringLiteral("T"))
        c = t.color(ThemeKeys::gitModified);
    else if (letter == QStringLiteral("A"))
        c = t.color(ThemeKeys::gitAdded);
    else if (letter == QStringLiteral("D"))
        c = t.color(ThemeKeys::gitDeleted);
    else if (letter == QStringLiteral("R") || letter == QStringLiteral("C"))
        c = t.color(ThemeKeys::gitRenamed);
    else if (letter == QStringLiteral("U"))
        c = t.color(ThemeKeys::gitUntracked);
    else if (letter == QStringLiteral("!"))
        c = t.color(ThemeKeys::gitConflict);
    else
        c = t.color(ThemeKeys::gitModified);
    return desaturate(c);
}

QToolButton *makeIconButton(QWidget *parent, const QString &iconName, const QString &tip,
                            const QString &objectName, int size = 20, int iconSize = 12) {
    auto *b = new QToolButton(parent);
    b->setObjectName(objectName);
    if (!iconName.isEmpty()) b->setIcon(iconFor(iconName));
    b->setIconSize(QSize(iconSize, iconSize));
    b->setToolTip(tip);
    b->setAutoRaise(true);
    b->setCursor(Qt::PointingHandCursor);
    b->setFixedSize(size, size);
    b->setFocusPolicy(Qt::NoFocus);
    return b;
}

} // namespace

struct GitPanel::Impl {
    enum class UntrackedMode { Mixed, Separate, Hidden };

    struct Resource {
        QString relPath;
        QString absPath;
        QString oldRelPath;
        QString code;
        QString letter;
        QString tooltip;
        bool staged = false;
        bool untracked = false;
        bool conflict = false;
        bool strike = false;
        QColor color;
    };

    struct FolderNode {
        QString name;
        QString relPath;
        QList<FolderNode *> children;
        QList<int> fileIndices;
        QMap<QString, FolderNode *> byName;
    };

    struct GroupUi {
        QString id;
        QString title;
        QWidget *container = nullptr;
        ScmGroupHeader *head = nullptr;
        QToolButton *chevron = nullptr;
        QLabel *titleLabel = nullptr;
        QLabel *countLabel = nullptr;
        QStackedWidget *stack = nullptr;
        QListWidget *list = nullptr;
        QTreeWidget *tree = nullptr;
        QToolButton *viewBtn = nullptr;
        QToolButton *discardBtn = nullptr;
        QToolButton *stageBtn = nullptr;
        QToolButton *unstageBtn = nullptr;
        QList<Resource> resources;
        QPointer<ScmRowWidget> selectedRow;
    };

    GitPanel *q = nullptr;
    QString m_root;
    QString m_gitRoot;
    bool m_isRepo = false;
    bool m_busy = false;
    bool m_truncated = false;
    bool m_hasStaged = false;
    bool m_hasWorking = false;
    bool m_inMerge = false;
    bool m_inRebase = false;
    bool m_inCherryPick = false;
    bool m_inRevert = false;
    QString m_branch;
    QString m_upstream;
    int m_ahead = 0;
    int m_behind = 0;
    QString m_viewMode = QStringLiteral("list");
    UntrackedMode m_untrackedMode = UntrackedMode::Mixed;
    QSet<QString> m_collapsedGroups;
    QSet<QString> m_collapsedFolders;
    QMap<QString, GroupUi *> m_groups;
    int m_lastCount = -1;
    QString m_sheetForTheme;
    QString m_sheetCache;

    QWidget *m_header = nullptr;
    ElidedLabel *m_branchLabel = nullptr;
    QLabel *m_branchCount = nullptr;
    QToolButton *m_syncButton = nullptr;
    QToolButton *m_pullButton = nullptr;
    QToolButton *m_pushButton = nullptr;
    QToolButton *m_fetchButton = nullptr;
    QToolButton *m_refreshButton = nullptr;
    QToolButton *m_viewModeButton = nullptr;
    QToolButton *m_moreButton = nullptr;
    QMenu *m_moreMenu = nullptr;

    QWidget *m_commitBox = nullptr;
    QPlainTextEdit *m_message = nullptr;
    QCheckBox *m_amend = nullptr;
    QToolButton *m_commitMenuButton = nullptr;
    QMenu *m_commitMenu = nullptr;
    QPushButton *m_commitButton = nullptr;
    QLabel *m_busyLabel = nullptr;
    ToolSweep *m_spinner = nullptr;
    QStringList m_busyLines;

    QScrollArea *m_scroll = nullptr;
    QWidget *m_actions = nullptr;
    QWidget *m_emptyState = nullptr;
    QLabel *m_emptyTitle = nullptr;
    QLabel *m_emptyText = nullptr;
    QPushButton *m_initButton = nullptr;
    QLabel *m_statusLabel = nullptr;

    explicit Impl(GitPanel *owner) : q(owner) {
        buildUi();
        connect(&ThemeManager::instance(), &ThemeManager::themeChanged, q, [this] {
            q->setStyleSheet(styleSheet());
            refresh();
        });
    }

    ~Impl() {
        qDeleteAll(m_groups);
        m_groups.clear();
    }

    QString styleSheet() {
        const ThemeManager &t = ThemeManager::instance();
        const QString key = t.themeId();
        if (m_sheetForTheme == key && !m_sheetCache.isEmpty()) return m_sheetCache;
        auto N = [&t](const QString &k) { return t.color(k).name(); };
        QString s;
        s += QStringLiteral("#scmView { background: transparent; }\n");
        s += QStringLiteral("#scmView QLabel { color: %1; background: transparent; font-size: 12px; }\n")
                 .arg(N(ThemeKeys::text));
        s += QStringLiteral("#scmView QLabel#branchLabel { font-weight: 600; font-size: 12px; }\n");
        s += QStringLiteral("#scmView QLabel#scmBranchCount, #scmView QLabel#scmPathMuted { color: %1; font-size: 11px; }\n")
                 .arg(N(ThemeKeys::secondaryText));
        s += QStringLiteral("#scmView QLabel#scmGroupTitle { color: %1; font-size: 11px; font-weight: 600; }\n")
                 .arg(N(ThemeKeys::text));
        s += QStringLiteral("#scmView QLabel#count { color: %1; font-size: 10px; background: %2; border-radius: 8px; padding: 0 5px; min-width: 12px; }\n")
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
        s += QStringLiteral("#scmView QToolButton#scmRowAction, #scmView QToolButton#scmGroupAction, #scmView QToolButton#scmTreeChevron, #scmView QToolButton#scmChevron { padding: 0; border: none; background: transparent; }\n");
        s += QStringLiteral("#scmView QToolButton#scmRowAction:hover, #scmView QToolButton#scmGroupAction:hover, #scmView QToolButton#scmTreeChevron:hover, #scmView QToolButton#scmChevron:hover { background: %1; }\n")
                 .arg(N(ThemeKeys::sidebarHover));
        s += QStringLiteral("#scmView QPushButton { padding: 3px 8px; border: 1px solid %1; background: transparent; color: %2; font-size: 12px; border-radius: 6px; }\n")
                 .arg(N(ThemeKeys::border), N(ThemeKeys::text));
        s += QStringLiteral("#scmView QPushButton:hover { background: %1; }\n").arg(N(ThemeKeys::sidebarHover));
        s += QStringLiteral("#scmView QPushButton#scmCommitButton, #scmView QPushButton#scmInitButton { background: %1; color: %2; border: none; border-radius: 6px; padding: 5px 16px; font-weight: 600; font-size: 12px; }\n")
                 .arg(N(ThemeKeys::accent), N(ThemeKeys::accentForeground));
        s += QStringLiteral("#scmView QPushButton#scmCommitButton:hover, #scmView QPushButton#scmInitButton:hover { background: %1; }\n")
                 .arg(N(ThemeKeys::accentHover));
        s += QStringLiteral("#scmView QPushButton#scmCommitButton:disabled { background: %1; color: %2; }\n")
                 .arg(N(ThemeKeys::buttonBackground), N(ThemeKeys::disabledText));
        s += QStringLiteral("#scmView QToolButton#scmCommitMenuButton { border: 1px solid %1; border-radius: 6px; padding: 0; min-height: 26px; }\n")
                 .arg(N(ThemeKeys::border));
        s += QStringLiteral("#scmView QListWidget, #scmView QTreeWidget { background: transparent; border: 0; outline: 0; padding: 0; }\n");
        s += QStringLiteral("#scmView QListWidget::item, #scmView QTreeWidget::item { border: 0; padding: 0; margin: 0; background: transparent; }\n");
        s += QStringLiteral("#scmView QListWidget::item:selected, #scmView QTreeWidget::item:selected, #scmView QListWidget::item:hover, #scmView QTreeWidget::item:hover { background: transparent; }\n");
        s += QStringLiteral("#scmView QScrollArea, #scmView QWidget#scmActions { background: transparent; border: none; }\n");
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

    QToolButton *addHeaderAction(QHBoxLayout *hl, const QString &text, const QString &iconName,
                                 const QString &tip, std::function<void()> fn) {
        auto *b = new QToolButton(m_header);
        b->setObjectName(QStringLiteral("scmHeaderAction"));
        if (!text.isEmpty()) b->setText(text);
        if (!iconName.isEmpty()) {
            b->setIcon(iconFor(iconName));
            b->setIconSize(QSize(15, 15));
        }
        b->setToolTip(tip);
        b->setAutoRaise(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setFixedHeight(24);
        if (!text.isEmpty()) b->setMinimumWidth(36);
        else b->setFixedWidth(24);
        hl->addWidget(b);
        if (fn) QObject::connect(b, &QToolButton::clicked, q, [fn] { fn(); });
        return b;
    }

    QToolButton *addGroupAction(QWidget *parent, QHBoxLayout *hl, const QString &iconName,
                                const QString &tip, const QString &objectName, std::function<void()> fn) {
        auto *b = makeIconButton(parent, iconName, tip, objectName, 22, 14);
        hl->addWidget(b);
        if (fn) QObject::connect(b, &QToolButton::clicked, q, [fn] { fn(); });
        return b;
    }

    void buildUi() {
        q->setObjectName(QStringLiteral("scmView"));
        auto *l = new QVBoxLayout(q);
        l->setContentsMargins(0, 0, 0, 0);
        l->setSpacing(0);
        q->setStyleSheet(styleSheet());

        // Provider header, mirroring VS Code's SCM view: branch, then compact
        // sync/pull/push/fetch/refresh/view actions.
        m_header = new QWidget(q);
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

        m_syncButton = addHeaderAction(hl, QStringLiteral("Sync"), QString(),
                                       QStringLiteral("Sync Changes (Pull then Push)"),
                                       [this] { sync(); });
        m_pullButton = addHeaderAction(hl, QString(), QStringLiteral("arrow-down"), QStringLiteral("Pull"),
                                       [this] { pull(); });
        m_pushButton = addHeaderAction(hl, QString(), QStringLiteral("arrow-up"), QStringLiteral("Push"),
                                       [this] { push(); });
        m_fetchButton = addHeaderAction(hl, QString(), QStringLiteral("download"), QStringLiteral("Fetch"),
                                        [this] { fetch(); });
        m_refreshButton = addHeaderAction(hl, QString(), QStringLiteral("refresh"),
                                          QStringLiteral("Refresh Source Control"),
                                          [this] { refresh(); });
        m_viewModeButton = addHeaderAction(hl, QString(), QStringLiteral("folder"),
                                           QStringLiteral("View as Tree"),
                                           [this] { toggleViewMode(); });
        m_viewModeButton->setObjectName(QStringLiteral("scmViewModeButton"));
        m_moreButton = addHeaderAction(hl, QString(), QStringLiteral("more"),
                                       QStringLiteral("More Actions..."), {});
        m_moreButton->setObjectName(QStringLiteral("scmMoreButton"));
        m_moreButton->setPopupMode(QToolButton::InstantPopup);
        m_moreMenu = new QMenu(m_moreButton);
        m_moreButton->setMenu(m_moreMenu);
        QObject::connect(m_moreMenu, &QMenu::aboutToShow, q, [this] { buildMoreMenu(); });
        l->addWidget(m_header);

        // Commit box: message first, then Amend + split Commit button.
        m_commitBox = new QWidget(q);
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
        QObject::connect(commitShortcut, &QShortcut::activated, q, [this] { commitPrimary(); });
        QObject::connect(m_message, &QPlainTextEdit::textChanged, q, [this] { updateCommitState(); });

        auto *commitRow = new QWidget(m_commitBox);
        auto *cl = new QHBoxLayout(commitRow);
        cl->setContentsMargins(10, 0, 10, 6);
        cl->setSpacing(4);
        m_amend = new QCheckBox(QStringLiteral("Amend"), commitRow);
        m_amend->setObjectName(QStringLiteral("scmAmend"));
        m_amend->setToolTip(QStringLiteral("Amend the previous commit"));
        QObject::connect(m_amend, &QCheckBox::toggled, q, [this] { updateCommitState(); });
        m_commitMenuButton = new QToolButton(commitRow);
        m_commitMenuButton->setObjectName(QStringLiteral("scmCommitMenuButton"));
        m_commitMenuButton->setIcon(iconFor(QStringLiteral("chevron-down")));
        m_commitMenuButton->setIconSize(QSize(12, 12));
        m_commitMenuButton->setToolTip(QStringLiteral("More Commit Actions..."));
        m_commitMenuButton->setPopupMode(QToolButton::InstantPopup);
        m_commitMenuButton->setFixedSize(26, 28);
        m_commitMenu = new QMenu(m_commitMenuButton);
        m_commitMenuButton->setMenu(m_commitMenu);
        QObject::connect(m_commitMenu, &QMenu::aboutToShow, q, [this] { buildCommitMenu(); });
        m_commitButton = new QPushButton(QStringLiteral("Commit"), commitRow);
        m_commitButton->setObjectName(QStringLiteral("scmCommitButton"));
        m_commitButton->setToolTip(QStringLiteral("Commit (Ctrl+Enter)"));
        m_commitButton->setCursor(Qt::PointingHandCursor);
        m_commitButton->setMinimumHeight(28);
        cl->addWidget(m_amend);
        cl->addStretch(1);
        cl->addWidget(m_commitMenuButton);
        cl->addWidget(m_commitButton);
        cbl->addWidget(commitRow);
        QObject::connect(m_commitButton, &QPushButton::clicked, q, [this] { commitPrimary(); });

        m_busyLabel = new QLabel(m_commitBox);
        m_busyLabel->setObjectName(QStringLiteral("scmBusy"));
        m_busyLabel->setWordWrap(true);
        m_busyLabel->hide();
        m_spinner = new ToolSweep(m_busyLabel);
        m_spinner->hide();
        cbl->addWidget(m_busyLabel);
        l->addWidget(m_commitBox);

        m_scroll = new QScrollArea(q);
        m_scroll->setObjectName(QStringLiteral("scmScroll"));
        m_scroll->setWidgetResizable(true);
        m_scroll->setFrameShape(QFrame::NoFrame);
        m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        m_scroll->viewport()->setAutoFillBackground(false);
        m_actions = new QWidget(m_scroll);
        m_actions->setObjectName(QStringLiteral("scmActions"));
        m_actions->setAttribute(Qt::WA_TranslucentBackground, true);
        auto *al = new QVBoxLayout(m_actions);
        al->setContentsMargins(0, 0, 0, 0);
        al->setSpacing(0);
        m_scroll->setWidget(m_actions);
        l->addWidget(m_scroll, 1);

        createGroup(al, QStringLiteral("merge"), QStringLiteral("Merge Changes"),
                    QStringLiteral("mergeHead"), QStringLiteral("mergeList"),
                    QStringLiteral("mergeTree"));
        createGroup(al, QStringLiteral("index"), QStringLiteral("Staged Changes"),
                    QStringLiteral("stagedHead"), QStringLiteral("stagedList"),
                    QStringLiteral("stagedTree"));
        createGroup(al, QStringLiteral("workingTree"), QStringLiteral("Changes"),
                    QStringLiteral("changesHead"), QStringLiteral("changesList"),
                    QStringLiteral("changesTree"));
        createGroup(al, QStringLiteral("untracked"), QStringLiteral("Untracked Changes"),
                    QStringLiteral("untrackedHead"), QStringLiteral("untrackedList"),
                    QStringLiteral("untrackedTree"));
        al->addStretch(1);

        // Empty state for folders that are not a Git repository (VS Code shows
        // the same explanation and Initialize Repository action).
        m_emptyState = new QWidget(q);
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
        QObject::connect(m_initButton, &QPushButton::clicked, q, [this] { initRepository(); });
        l->addWidget(m_emptyState, 1);
        m_emptyState->hide();

        m_statusLabel = new QLabel(q);
        m_statusLabel->setObjectName(QStringLiteral("scmStatus"));
        m_statusLabel->setWordWrap(true);
        l->addWidget(m_statusLabel);

        m_commitButton->setEnabled(false);
        m_amend->setEnabled(false);
    }

    void createGroup(QVBoxLayout *al, const QString &id, const QString &title,
                     const QString &headName, const QString &listName, const QString &treeName) {
        auto *g = new GroupUi;
        g->id = id;
        g->title = title;
        m_groups.insert(id, g);
        g->container = new QWidget(m_actions);
        g->container->setObjectName(id + QStringLiteral("Group"));
        g->container->setAttribute(Qt::WA_TranslucentBackground, true);
        auto *vl = new QVBoxLayout(g->container);
        vl->setContentsMargins(0, 0, 0, 0);
        vl->setSpacing(0);

        g->head = new ScmGroupHeader(g->container);
        g->head->setObjectName(headName);
        g->head->setContextMenuPolicy(Qt::CustomContextMenu);
        g->head->onToggle = [this, id] { toggleGroup(id); };
        QObject::connect(g->head, &QWidget::customContextMenuRequested, q,
                         [this, id](const QPoint &pos) {
                             GroupUi *grp = m_groups.value(id);
                             if (grp) showGroupMenu(id, grp->head->mapToGlobal(pos));
                         });
        auto *hl = new QHBoxLayout(g->head);
        hl->setContentsMargins(8, 6, 6, 2);
        hl->setSpacing(4);
        g->chevron = makeIconButton(g->head, QStringLiteral("chevron-down"),
                                    QStringLiteral("Expand/Collapse"), QStringLiteral("scmChevron"),
                                    16, 12);
        QObject::connect(g->chevron, &QToolButton::clicked, q, [this, id] { toggleGroup(id); });
        g->titleLabel = new QLabel(title, g->head);
        g->titleLabel->setObjectName(QStringLiteral("scmGroupTitle"));
        g->titleLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        g->countLabel = new QLabel(g->head);
        g->countLabel->setObjectName(QStringLiteral("count"));
        g->countLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        g->countLabel->hide();
        hl->addWidget(g->chevron);
        hl->addWidget(g->titleLabel);
        hl->addWidget(g->countLabel);
        hl->addStretch(1);

        if (id == QStringLiteral("merge")) {
            g->stageBtn = addGroupAction(g->head, hl, QStringLiteral("plus"),
                                         QStringLiteral("Stage All Merge Changes"),
                                         QStringLiteral("scmGroupAction"),
                                         [this, id] { stageGroup(id); });
        } else if (id == QStringLiteral("index")) {
            g->viewBtn = addGroupAction(g->head, hl, QStringLiteral("diff"),
                                        QStringLiteral("Open Staged Changes"),
                                        QStringLiteral("scmGroupAction"),
                                        [this, id] { viewGroupChanges(id); });
            g->unstageBtn = addGroupAction(g->head, hl, QStringLiteral("minus"),
                                           QStringLiteral("Unstage All Changes"),
                                           QStringLiteral("scmGroupAction"),
                                           [this, id] { unstageGroup(id); });
        } else if (id == QStringLiteral("workingTree")) {
            g->viewBtn = addGroupAction(g->head, hl, QStringLiteral("diff"),
                                        QStringLiteral("Open Changes"),
                                        QStringLiteral("scmGroupAction"),
                                        [this, id] { viewGroupChanges(id); });
            g->discardBtn = addGroupAction(g->head, hl, QStringLiteral("trash"),
                                           QStringLiteral("Discard All Changes"),
                                           QStringLiteral("scmGroupAction"),
                                           [this, id] { cleanGroup(id); });
            g->stageBtn = addGroupAction(g->head, hl, QStringLiteral("plus"),
                                         QStringLiteral("Stage All Changes"),
                                         QStringLiteral("scmStageAllButton"),
                                         [this, id] { stageGroup(id); });
        } else if (id == QStringLiteral("untracked")) {
            g->viewBtn = addGroupAction(g->head, hl, QStringLiteral("diff"),
                                        QStringLiteral("Open Changes"),
                                        QStringLiteral("scmGroupAction"),
                                        [this, id] { viewGroupChanges(id); });
            g->discardBtn = addGroupAction(g->head, hl, QStringLiteral("trash"),
                                           QStringLiteral("Discard All Untracked Changes"),
                                           QStringLiteral("scmGroupAction"),
                                           [this, id] { cleanGroup(id); });
            g->stageBtn = addGroupAction(g->head, hl, QStringLiteral("plus"),
                                         QStringLiteral("Stage All Untracked Changes"),
                                         QStringLiteral("scmGroupAction"),
                                         [this, id] { stageGroup(id); });
        }
        vl->addWidget(g->head);

        g->stack = new QStackedWidget(g->container);
        g->stack->setObjectName(id + QStringLiteral("Stack"));
        g->stack->setAttribute(Qt::WA_TranslucentBackground, true);
        g->list = new QListWidget(g->stack);
        g->list->setObjectName(listName);
        g->list->setFrameShape(QFrame::NoFrame);
        g->list->setSpacing(0);
        g->list->setMouseTracking(true);
        g->list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        g->list->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        g->list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        g->list->setSelectionMode(QAbstractItemView::SingleSelection);
        g->list->setFocusPolicy(Qt::NoFocus);
        g->list->setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::connect(g->list, &QListWidget::customContextMenuRequested, q,
                         [this, id](const QPoint &pos) { showListContextMenu(id, pos); });
        QObject::connect(g->list, &QListWidget::currentItemChanged, q,
                         [this, g](QListWidgetItem *cur, QListWidgetItem *) {
                             updateSelectedRow(g, cur ? g->list->itemWidget(cur) : nullptr);
                         });

        g->tree = new QTreeWidget(g->stack);
        g->tree->setObjectName(treeName);
        g->tree->setHeaderHidden(true);
        g->tree->setFrameShape(QFrame::NoFrame);
        g->tree->setRootIsDecorated(false);
        g->tree->setIndentation(0);
        g->tree->setUniformRowHeights(false);
        g->tree->setMouseTracking(true);
        g->tree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        g->tree->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        g->tree->setSelectionMode(QAbstractItemView::SingleSelection);
        g->tree->setFocusPolicy(Qt::NoFocus);
        g->tree->setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::connect(g->tree, &QTreeWidget::customContextMenuRequested, q,
                         [this, id](const QPoint &pos) { showTreeContextMenu(id, pos); });
        QObject::connect(g->tree, &QTreeWidget::currentItemChanged, q,
                         [this, g](QTreeWidgetItem *cur, QTreeWidgetItem *) {
                             updateSelectedRow(g, cur ? g->tree->itemWidget(cur, 0) : nullptr);
                         });
        QObject::connect(g->tree, &QTreeWidget::itemExpanded, q,
                         [this, g](QTreeWidgetItem *item) {
                             const QString key = g->id + QLatin1Char(':')
                                 + item->data(0, RoleRelPath).toString();
                             m_collapsedFolders.remove(key);
                             updateTreeItemRow(item);
                             updateTreeHeight(g->tree);
                             if (g->stack->currentWidget() == g->tree)
                                 g->stack->setFixedHeight(g->tree->height());
                         });
        QObject::connect(g->tree, &QTreeWidget::itemCollapsed, q,
                         [this, g](QTreeWidgetItem *item) {
                             const QString key = g->id + QLatin1Char(':')
                                 + item->data(0, RoleRelPath).toString();
                             m_collapsedFolders.insert(key);
                             updateTreeItemRow(item);
                             updateTreeHeight(g->tree);
                             if (g->stack->currentWidget() == g->tree)
                                 g->stack->setFixedHeight(g->tree->height());
                         });
        g->list->setFixedHeight(0);
        g->tree->setFixedHeight(0);
        g->stack->addWidget(g->list);
        g->stack->addWidget(g->tree);
        g->stack->setCurrentWidget(g->list);
        g->stack->setFixedHeight(0);
        vl->addWidget(g->stack);
        g->container->hide();
        al->addWidget(g->container);
    }

    QString gitDir() const { return m_gitRoot.isEmpty() ? m_root : m_gitRoot; }

    bool runGitOkAt(const QString &dir, const QStringList &args, QString *output = nullptr) {
        QProcess p;
        p.setProcessEnvironment(ChildEnv::sanitized());
        p.setWorkingDirectory(dir.isEmpty() ? m_root : dir);
        p.start(QStringLiteral("git"), args);
        if (!p.waitForFinished(60000)) {
            p.kill();
            p.waitForFinished(2000);
            if (output) *output = QStringLiteral("git timed out after 60s");
            return false;
        }
        QString all = QString::fromUtf8(p.readAllStandardOutput());
        const QString err = QString::fromUtf8(p.readAllStandardError());
        if (!err.trimmed().isEmpty())
            all = all.trimmed().isEmpty() ? err.trimmed()
                                          : all.trimmed() + QLatin1Char('\n') + err.trimmed();
        if (output) *output = all.trimmed();
        return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
    }

    bool runGitOk(const QStringList &args, QString *output = nullptr) {
        return runGitOkAt(gitDir(), args, output);
    }

    bool runGitStatus(QString *output) {
        QProcess p;
        p.setProcessEnvironment(ChildEnv::sanitized());
        p.setWorkingDirectory(gitDir());
        p.start(QStringLiteral("git"),
                {QStringLiteral("-c"), QStringLiteral("core.quotepath=false"),
                 QStringLiteral("status"), QStringLiteral("--porcelain=v1"),
                 QStringLiteral("-z"), QStringLiteral("-b"),
                 m_untrackedMode == UntrackedMode::Hidden ? QStringLiteral("-uno")
                                                          : QStringLiteral("-uall")});
        if (!p.waitForFinished(60000)) {
            p.kill();
            p.waitForFinished(2000);
            if (output) *output = QStringLiteral("git timed out after 60s");
            return false;
        }
        QString out = QString::fromUtf8(p.readAllStandardOutput());
        QString err = QString::fromUtf8(p.readAllStandardError()).trimmed();
        if (!err.isEmpty() && out.trimmed().isEmpty()) out = err;
        if (output) *output = out;
        return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
    }

    QString runGit(const QStringList &args) {
        QString out;
        runGitOk(args, &out);
        return out;
    }

    bool runGitVisible(const QStringList &args, const QString &busyLabel) {
        auto *p = new QProcess(q);
        p->setProcessEnvironment(ChildEnv::sanitized());
        p->setWorkingDirectory(gitDir());
        setBusy(true, busyLabel);
        auto *buffer = new QString;
        auto *appended = new QString;
        auto readChunk = [this, appended, buffer](const QByteArray &bytes) {
            buffer->append(QString::fromUtf8(bytes));
            QStringList lines = buffer->split(QLatin1Char('\n'));
            buffer->clear();
            for (qsizetype i = 0; i < lines.size() - 1; ++i) {
                const QString line = lines.at(i);
                *appended += line + QLatin1Char('\n');
                appendBusyLine(line);
            }
            *buffer = lines.isEmpty() ? QString() : lines.last();
        };
        QObject::connect(p, &QProcess::readyReadStandardOutput, p,
                         [p, readChunk] { readChunk(p->readAllStandardOutput()); });
        QObject::connect(p, &QProcess::readyReadStandardError, p,
                         [p, readChunk] { readChunk(p->readAllStandardError()); });
        p->start(QStringLiteral("git"), args);
        if (!p->waitForFinished(120000)) {
            p->kill();
            p->waitForFinished(2000);
        }
        readChunk(p->readAllStandardOutput());
        readChunk(p->readAllStandardError());
        const bool ok = p->exitStatus() == QProcess::NormalExit && p->exitCode() == 0;
        QString report = appended ? appended->trimmed() : QString();
        if (!buffer->trimmed().isEmpty()) {
            report = report.isEmpty() ? buffer->trimmed()
                                      : report + QLatin1Char('\n') + buffer->trimmed();
        }
        delete appended;
        delete buffer;
        setBusy(false);
        setStatus(report.isEmpty() ? (ok ? QStringLiteral("Done.") : QStringLiteral("Failed."))
                                   : report);
        p->deleteLater();
        return ok;
    }

    QList<QAbstractButton *> busyButtons() const {
        QList<QAbstractButton *> list{m_syncButton, m_pullButton, m_pushButton,
                                      m_fetchButton, m_refreshButton, m_viewModeButton,
                                      m_moreButton, m_commitMenuButton, m_commitButton,
                                      m_amend};
        for (GroupUi *g : m_groups) {
            if (!g) continue;
            for (QToolButton *b : {g->viewBtn, g->discardBtn, g->stageBtn, g->unstageBtn})
                if (b) list.append(b);
        }
        return list;
    }

    void setBusy(bool on, const QString &what = QString()) {
        m_busy = on;
        if (m_busyLabel) {
            m_busyLabel->setVisible(on);
            if (on) {
                m_busyLines.clear();
                m_busyLabel->setText(QStringLiteral("Running %1\u2026").arg(what));
            }
        }
        for (QAbstractButton *b : busyButtons()) if (b) b->setEnabled(!on);
        if (m_spinner) {
            m_spinner->setVisible(on);
            if (on) m_spinner->start();
            else m_spinner->stop();
        }
        if (!on) updateCommitState();
    }

    void appendBusyLine(const QString &line) {
        if (!m_busyLabel || line.trimmed().isEmpty()) return;
        static constexpr int kMaxBusyLines = 12;
        m_busyLines.append(line.trimmed());
        while (m_busyLines.size() > kMaxBusyLines) m_busyLines.removeFirst();
        m_busyLabel->setText(m_busyLines.join(QLatin1Char('\n')));
    }

    void setStatus(const QString &text) {
        if (m_statusLabel) m_statusLabel->setText(text);
    }

    bool resolveRepo() {
        m_gitRoot.clear();
        QString out;
        if (!runGitOkAt(m_root, {QStringLiteral("rev-parse"), QStringLiteral("--is-inside-work-tree")}, &out)
            || out.trimmed() != QStringLiteral("true"))
            return false;
        if (runGitOkAt(m_root, {QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")}, &out)
            && !out.trimmed().isEmpty())
            m_gitRoot = QDir::cleanPath(out.trimmed());
        else
            m_gitRoot = m_root;
        return true;
    }

    QString gitPath(const QString &name) {
        QString out;
        if (!runGitOk({QStringLiteral("rev-parse"), QStringLiteral("--git-path"), name}, &out))
            return QString();
        QString p = out.trimmed();
        if (p.isEmpty()) return p;
        if (QDir::isRelativePath(p)) p = QDir(gitDir()).absoluteFilePath(p);
        return QDir::cleanPath(p);
    }

    void refreshRepoState() {
        m_inMerge = QFileInfo::exists(gitPath(QStringLiteral("MERGE_HEAD")));
        m_inRebase = QFileInfo::exists(gitPath(QStringLiteral("rebase-merge")))
            || QFileInfo::exists(gitPath(QStringLiteral("rebase-apply")));
        m_inCherryPick = QFileInfo::exists(gitPath(QStringLiteral("CHERRY_PICK_HEAD")));
        m_inRevert = QFileInfo::exists(gitPath(QStringLiteral("REVERT_HEAD")));
    }

    void parseBranchHeader(const QString &head) {
        m_branch.clear();
        m_upstream.clear();
        m_ahead = 0;
        m_behind = 0;
        QString h = head;
        if (h.startsWith(QStringLiteral("No commits yet on "))) {
            m_branch = h.mid(19).trimmed();
            return;
        }
        if (h.startsWith(QStringLiteral("HEAD (no branch)"))) {
            m_branch = QStringLiteral("HEAD");
            return;
        }
        QString branchPart = h;
        QString tracking;
        const int bracket = h.indexOf(QStringLiteral(" ["));
        if (bracket >= 0) {
            branchPart = h.left(bracket);
            tracking = h.mid(bracket + 2);
            if (tracking.endsWith(QLatin1Char(']'))) tracking.chop(1);
        }
        const int dots = branchPart.indexOf(QStringLiteral("..."));
        if (dots >= 0) {
            m_branch = branchPart.left(dots);
            m_upstream = branchPart.mid(dots + 3);
        } else {
            m_branch = branchPart.trimmed();
        }
        if (m_branch.startsWith(QStringLiteral("No commits yet on ")))
            m_branch = m_branch.mid(19).trimmed();
        if (m_branch.isEmpty()) m_branch = QStringLiteral("HEAD");
        static const QRegularExpression aheadRe(QStringLiteral("ahead (\\d+)"));
        static const QRegularExpression behindRe(QStringLiteral("behind (\\d+)"));
        auto ma = aheadRe.match(tracking);
        if (ma.hasMatch()) m_ahead = ma.captured(1).toInt();
        auto mb = behindRe.match(tracking);
        if (mb.hasMatch()) m_behind = mb.captured(1).toInt();
    }

    void fillResourceStatus(Resource &r) const {
        const QChar x = r.code.size() > 0 ? r.code.at(0) : QLatin1Char(' ');
        const QChar y = r.code.size() > 1 ? r.code.at(1) : QLatin1Char(' ');
        r.letter.clear();
        r.tooltip.clear();
        r.strike = false;
        if (r.conflict) {
            r.letter = QStringLiteral("!");
            r.tooltip = conflictText(r.code);
            r.strike = r.code == QStringLiteral("DD") || r.code == QStringLiteral("UD")
                || r.code == QStringLiteral("DU");
            r.color = gitColorFor(r.letter);
            return;
        }
        if (r.untracked) {
            r.letter = QStringLiteral("U");
            r.tooltip = QStringLiteral("Untracked");
            r.color = gitColorFor(r.letter);
            return;
        }
        if (r.staged) {
            if (x == QLatin1Char('M')) { r.letter = QStringLiteral("M"); r.tooltip = QStringLiteral("Index Modified"); }
            else if (x == QLatin1Char('A')) { r.letter = QStringLiteral("A"); r.tooltip = QStringLiteral("Index Added"); }
            else if (x == QLatin1Char('D')) { r.letter = QStringLiteral("D"); r.tooltip = QStringLiteral("Index Deleted"); r.strike = true; }
            else if (x == QLatin1Char('R')) { r.letter = QStringLiteral("R"); r.tooltip = QStringLiteral("Index Renamed"); }
            else if (x == QLatin1Char('C')) { r.letter = QStringLiteral("C"); r.tooltip = QStringLiteral("Index Copied"); }
            else if (x == QLatin1Char('T')) { r.letter = QStringLiteral("T"); r.tooltip = QStringLiteral("Index Type Changed"); }
            else { r.letter = QString(x).trimmed(); r.tooltip = QStringLiteral("Index Changed"); }
        } else {
            if (y == QLatin1Char('M')) { r.letter = QStringLiteral("M"); r.tooltip = QStringLiteral("Modified"); }
            else if (y == QLatin1Char('D')) { r.letter = QStringLiteral("D"); r.tooltip = QStringLiteral("Deleted"); r.strike = true; }
            else if (y == QLatin1Char('A')) { r.letter = QStringLiteral("A"); r.tooltip = QStringLiteral("Intent to Add"); }
            else if (y == QLatin1Char('R')) { r.letter = QStringLiteral("R"); r.tooltip = QStringLiteral("Intent to Rename"); }
            else if (y == QLatin1Char('C')) { r.letter = QStringLiteral("C"); r.tooltip = QStringLiteral("Intent to Copy"); }
            else if (y == QLatin1Char('T')) { r.letter = QStringLiteral("T"); r.tooltip = QStringLiteral("Type Changed"); }
            else { r.letter = QString(y).trimmed(); r.tooltip = QStringLiteral("Modified"); }
        }
        if (r.letter.isEmpty()) r.letter = QStringLiteral("\u00b7");
        r.color = gitColorFor(r.letter);
    }

    Resource makeResource(const QString &relPath, const QString &oldRelPath, const QString &code,
                          bool staged, bool untracked, bool conflict) {
        Resource r;
        r.relPath = relPath;
        r.oldRelPath = oldRelPath;
        r.absPath = QDir::cleanPath(gitDir() + QLatin1Char('/') + relPath);
        r.code = code;
        r.staged = staged;
        r.untracked = untracked;
        r.conflict = conflict;
        fillResourceStatus(r);
        return r;
    }

    void addResource(const QString &groupId, const Resource &r, int &rendered) {
        if (rendered >= kMaxRenderedRows) {
            m_truncated = true;
            return;
        }
        GroupUi *g = m_groups.value(groupId);
        if (!g) return;
        g->resources.append(r);
        ++rendered;
    }

    void parseStatus(const QString &porcelain) {
        for (GroupUi *g : m_groups) if (g) g->resources.clear();
        m_branch.clear();
        m_upstream.clear();
        m_ahead = 0;
        m_behind = 0;
        m_truncated = false;
        int rendered = 0;
        const QStringList tokens = porcelain.split(QChar(QLatin1Char('\0')));
        for (int i = 0; i < tokens.size(); ++i) {
            const QString t = tokens.at(i);
            if (t.isEmpty()) continue;
            if (t.startsWith(QStringLiteral("## "))) {
                parseBranchHeader(t.mid(3));
                continue;
            }
            if (t.size() < 4) continue;
            const QString code = t.left(2);
            QString path = t.mid(3);
            QString oldPath;
            if (code.contains(QLatin1Char('R')) || code.contains(QLatin1Char('C'))) {
                if (i + 1 < tokens.size()) oldPath = tokens.at(++i);
            }
            if (path.isEmpty()) continue;
            const QChar x = code.at(0);
            const QChar y = code.at(1);
            if (x == QLatin1Char('!') && y == QLatin1Char('!')) continue;
            if (isConflictCode(code)) {
                addResource(QStringLiteral("merge"),
                            makeResource(path, oldPath, code, false, false, true), rendered);
                continue;
            }
            const bool untracked = (x == QLatin1Char('?') && y == QLatin1Char('?'));
            if (untracked) {
                if (m_untrackedMode == UntrackedMode::Hidden) continue;
                const QString group = m_untrackedMode == UntrackedMode::Separate
                    ? QStringLiteral("untracked") : QStringLiteral("workingTree");
                addResource(group, makeResource(path, QString(), code, false, true, false), rendered);
                continue;
            }
            const bool hasStaged = x != QLatin1Char(' ') && x != QLatin1Char('?') && x != QLatin1Char('!');
            const bool hasWorking = y != QLatin1Char(' ') && y != QLatin1Char('!');
            if (hasStaged) {
                addResource(QStringLiteral("index"),
                            makeResource(path, oldPath, QString(x) + QStringLiteral(" "), true, false, false),
                            rendered);
            }
            if (hasWorking) {
                addResource(QStringLiteral("workingTree"),
                            makeResource(path, oldPath, QStringLiteral(" ") + QString(y), false, false, false),
                            rendered);
            }
        }
        if (m_branch.isEmpty()) m_branch = QStringLiteral("HEAD");
    }

    void updateBranchHeader() {
        QString branch = m_branch;
        if (branch.isEmpty()) branch = QStringLiteral("\u2014");
        m_branchLabel->setText(branch);
        QString extra;
        if (m_ahead > 0) extra += QStringLiteral("\u2191%1").arg(m_ahead);
        if (m_behind > 0) {
            if (!extra.isEmpty()) extra += QLatin1Char(' ');
            extra += QStringLiteral("\u2193%1").arg(m_behind);
        }
        m_branchCount->setText(extra);
        m_branchCount->setVisible(!extra.isEmpty());
        QString tip = branch;
        if (!m_upstream.isEmpty()) tip += QStringLiteral(" \u2192 ") + m_upstream;
        if (m_ahead > 0) tip += QStringLiteral("\nAhead %1").arg(m_ahead);
        if (m_behind > 0) tip += QStringLiteral("\nBehind %1").arg(m_behind);
        m_branchLabel->setToolTip(tip);
        if (m_message) {
            if (m_branch.isEmpty() || m_branch == QStringLiteral("HEAD"))
                m_message->setPlaceholderText(QStringLiteral("Message (Ctrl+Enter to commit)"));
            else
                m_message->setPlaceholderText(
                    QStringLiteral("Message (Ctrl+Enter to commit on \"%1\")").arg(m_branch));
        }
    }

    void updateCountBadge() {
        int count = 0;
        for (GroupUi *g : m_groups) {
            if (!g) continue;
            if (g->id == QStringLiteral("untracked")) continue;
            count += g->resources.size();
        }
        if (m_untrackedMode == UntrackedMode::Separate) {
            GroupUi *u = m_groups.value(QStringLiteral("untracked"));
            if (u) count += u->resources.size();
        }
        if (count != m_lastCount) {
            m_lastCount = count;
            emit q->countChanged(count);
        }
    }

    void updateCommitState() {
        GroupUi *index = m_groups.value(QStringLiteral("index"));
        GroupUi *work = m_groups.value(QStringLiteral("workingTree"));
        GroupUi *untracked = m_groups.value(QStringLiteral("untracked"));
        GroupUi *merge = m_groups.value(QStringLiteral("merge"));
        m_hasStaged = index && !index->resources.isEmpty();
        m_hasWorking = (work && !work->resources.isEmpty())
            || (untracked && !untracked->resources.isEmpty())
            || (merge && !merge->resources.isEmpty());
        const bool hasText = m_message && !m_message->toPlainText().trimmed().isEmpty();
        if (m_commitButton) {
            const bool enable = !m_busy && (m_hasStaged || (m_hasWorking && hasText)
                                            || m_inMerge || m_inRebase || m_amend->isChecked());
            m_commitButton->setEnabled(enable);
        }
        if (m_amend) m_amend->setEnabled(!m_busy && (m_hasStaged || m_hasWorking || !m_allEmpty()));
    }

    bool m_allEmpty() const {
        for (GroupUi *g : m_groups)
            if (g && !g->resources.isEmpty()) return false;
        return true;
    }

    void updateSelectedRow(GroupUi *g, QWidget *widget) {
        if (!g) return;
        auto *row = dynamic_cast<ScmRowWidget *>(widget);
        if (g->selectedRow && g->selectedRow != row) g->selectedRow->setSelected(false);
        g->selectedRow = row;
        if (row) row->setSelected(true);
    }

    void selectRow(GroupUi *g, ScmRowWidget *row, QListWidgetItem *listItem, QTreeWidgetItem *treeItem,
                   bool inTree) {
        if (!g) return;
        if (g->selectedRow && g->selectedRow != row) g->selectedRow->setSelected(false);
        g->selectedRow = row;
        if (row) row->setSelected(true);
        if (inTree) {
            if (treeItem) g->tree->setCurrentItem(treeItem);
        } else {
            if (listItem) g->list->setCurrentItem(listItem);
        }
    }

    QList<int> indicesUnder(const GroupUi *g, const QString &folderRel) const {
        QList<int> out;
        if (!g) return out;
        const QString prefix = folderRel + QLatin1Char('/');
        for (int i = 0; i < g->resources.size(); ++i)
            if (g->resources.at(i).relPath.startsWith(prefix)) out.append(i);
        return out;
    }

    QStringList relPathsFor(const GroupUi *g, const QList<int> &indices) const {
        QStringList out;
        if (!g) return out;
        for (int i : indices)
            if (i >= 0 && i < g->resources.size()) out.append(g->resources.at(i).relPath);
        out.removeDuplicates();
        return out;
    }

    QStringList allRelPaths(const GroupUi *g) const {
        QStringList out;
        if (!g) return out;
        for (const Resource &r : g->resources) out.append(r.relPath);
        out.removeDuplicates();
        return out;
    }

    void clearGroupView(GroupUi *g) {
        g->selectedRow = nullptr;
        if (g->list) g->list->clear();
        if (g->tree) g->tree->clear();
    }

    void renderGroup(GroupUi *g) {
        if (!g) return;
        const bool empty = g->resources.isEmpty();
        bool visible = !empty;
        if (g->id == QStringLiteral("index")) visible = !empty;
        if (g->id == QStringLiteral("workingTree")) visible = !empty;
        if (g->id == QStringLiteral("untracked")) visible = !empty;
        if (g->id == QStringLiteral("merge")) visible = !empty;
        g->container->setVisible(visible);
        g->countLabel->setText(QString::number(g->resources.size()));
        g->countLabel->setVisible(!empty);
        if (!visible) {
            clearGroupView(g);
            return;
        }
        const bool collapsed = m_collapsedGroups.contains(g->id);
        g->chevron->setIcon(iconFor(collapsed ? QStringLiteral("chevron-right")
                                               : QStringLiteral("chevron-down")));
        g->stack->setVisible(!collapsed);
        if (m_viewMode == QStringLiteral("tree")) {
            buildTree(g);
            g->stack->setCurrentWidget(g->tree);
            g->stack->setFixedHeight(g->tree->height());
        } else {
            buildList(g);
            g->stack->setCurrentWidget(g->list);
            g->stack->setFixedHeight(g->list->height());
        }
    }

    void renderAllGroups() {
        for (GroupUi *g : m_groups) renderGroup(g);
        updateCountBadge();
        updateCommitState();
    }

    void buildList(GroupUi *g) {
        g->selectedRow = nullptr;
        g->list->setUpdatesEnabled(false);
        g->list->clear();
        for (int i = 0; i < g->resources.size(); ++i) {
            const Resource &r = g->resources.at(i);
            auto *item = new QListWidgetItem(g->list);
            item->setSizeHint(QSize(0, kRowHeight));
            item->setData(RoleKind, 0);
            item->setData(RoleGroup, g->id);
            item->setData(RoleIndex, i);
            item->setData(RoleRelPath, r.relPath);
            item->setData(RoleAbsPath, r.absPath);
            auto *row = makeFileRow(g, r, i, 0, false, item, nullptr);
            g->list->setItemWidget(item, row);
        }
        g->list->setFixedHeight(qMax(1, g->resources.size()) * kRowHeight + 2);
        g->list->setUpdatesEnabled(true);
        if (g->list->layout()) g->list->layout()->activate();
    }

    void compressNode(FolderNode *node) {
        for (FolderNode *c : node->children) {
            while (c->fileIndices.isEmpty() && c->children.size() == 1) {
                FolderNode *gc = c->children.first();
                c->name += QLatin1Char('/') + gc->name;
                c->relPath = gc->relPath;
                c->children = gc->children;
                c->fileIndices = gc->fileIndices;
                c->byName = gc->byName;
                gc->children.clear();
                gc->fileIndices.clear();
                gc->byName.clear();
                delete gc;
            }
            compressNode(c);
        }
    }

    void sortNode(FolderNode *node, const QList<Resource> &resources) {
        std::sort(node->children.begin(), node->children.end(),
                  [](FolderNode *a, FolderNode *b) {
                      return QString::localeAwareCompare(a->name, b->name) < 0;
                  });
        std::sort(node->fileIndices.begin(), node->fileIndices.end(),
                  [&resources](int a, int b) {
                      const QString na = QFileInfo(resources.at(a).relPath).fileName();
                      const QString nb = QFileInfo(resources.at(b).relPath).fileName();
                      const int cmp = QString::localeAwareCompare(na, nb);
                      if (cmp != 0) return cmp < 0;
                      return QString::localeAwareCompare(resources.at(a).relPath,
                                                         resources.at(b).relPath) < 0;
                  });
        for (FolderNode *c : node->children) sortNode(c, resources);
    }

    void freeNode(FolderNode *node) {
        for (FolderNode *c : node->children) freeNode(c);
        delete node;
    }

    void buildTree(GroupUi *g) {
        g->selectedRow = nullptr;
        g->tree->clear();
        if (g->resources.isEmpty()) {
            g->tree->setFixedHeight(0);
            return;
        }
        FolderNode *root = new FolderNode;
        for (int i = 0; i < g->resources.size(); ++i) {
            const Resource &r = g->resources.at(i);
            const QStringList parts = r.relPath.split(QLatin1Char('/'));
            FolderNode *node = root;
            for (int p = 0; p < parts.size() - 1; ++p) {
                const QString seg = parts.at(p);
                FolderNode *child = node->byName.value(seg);
                if (!child) {
                    child = new FolderNode;
                    child->name = seg;
                    child->relPath = node == root ? seg
                                                  : node->relPath + QLatin1Char('/') + seg;
                    node->children.append(child);
                    node->byName.insert(seg, child);
                }
                node = child;
            }
            node->fileIndices.append(i);
        }
        compressNode(root);
        sortNode(root, g->resources);

        QSignalBlocker blocker(g->tree);
        g->tree->setUpdatesEnabled(false);
        std::function<void(FolderNode *, QTreeWidgetItem *, int)> addNode =
            [&](FolderNode *node, QTreeWidgetItem *parentItem, int depth) {
                for (FolderNode *c : node->children) {
                    auto *item = new QTreeWidgetItem();
                    item->setData(0, RoleKind, 1);
                    item->setData(0, RoleGroup, g->id);
                    item->setData(0, RoleRelPath, c->relPath);
                    item->setData(0, RoleFolderPath, c->relPath);
                    item->setSizeHint(0, QSize(0, kRowHeight));
                    if (parentItem) parentItem->addChild(item);
                    else g->tree->addTopLevelItem(item);
                    const QString key = g->id + QLatin1Char(':') + c->relPath;
                    item->setExpanded(!m_collapsedFolders.contains(key));
                    auto *row = makeFolderRow(g, c, item, depth);
                    g->tree->setItemWidget(item, 0, row);
                    addNode(c, item, depth + 1);
                }
                for (int idx : node->fileIndices) {
                    const Resource &r = g->resources.at(idx);
                    auto *item = new QTreeWidgetItem();
                    item->setData(0, RoleKind, 0);
                    item->setData(0, RoleGroup, g->id);
                    item->setData(0, RoleIndex, idx);
                    item->setData(0, RoleRelPath, r.relPath);
                    item->setData(0, RoleAbsPath, r.absPath);
                    item->setSizeHint(0, QSize(0, kRowHeight));
                    if (parentItem) parentItem->addChild(item);
                    else g->tree->addTopLevelItem(item);
                    auto *row = makeFileRow(g, r, idx, depth, true, nullptr, item);
                    g->tree->setItemWidget(item, 0, row);
                }
            };
        addNode(root, nullptr, 0);
        g->tree->setUpdatesEnabled(true);
        updateTreeHeight(g->tree);
        freeNode(root);
    }

    int visibleTreeRows(QTreeWidgetItem *item) const {
        if (!item) return 0;
        int rows = 1;
        if (item->isExpanded()) {
            for (int i = 0; i < item->childCount(); ++i)
                rows += visibleTreeRows(item->child(i));
        }
        return rows;
    }

    void updateTreeHeight(QTreeWidget *tree) {
        if (!tree) return;
        int rows = 0;
        for (int i = 0; i < tree->topLevelItemCount(); ++i)
            rows += visibleTreeRows(tree->topLevelItem(i));
        tree->setFixedHeight(rows > 0 ? rows * kRowHeight + 2 : 0);
    }

    void updateTreeItemRow(QTreeWidgetItem *item) {
        if (!item) return;
        QTreeWidget *tree = item->treeWidget();
        if (!tree) return;
        QWidget *w = tree->itemWidget(item, 0);
        if (!w) return;
        if (auto *chev = w->findChild<QToolButton *>(QStringLiteral("scmTreeChevron")))
            chev->setIcon(iconFor(item->isExpanded() ? QStringLiteral("chevron-down")
                                                     : QStringLiteral("chevron-right")));
        if (auto *icon = w->findChild<QLabel *>(QStringLiteral("scmFolderIcon")))
            icon->setPixmap(FileIcons::folderIcon(item->isExpanded()).pixmap(16, 16));
    }

    QToolButton *makeRowAction(QWidget *parent, const QString &iconName, const QString &tip,
                               std::function<void()> fn) {
        auto *b = makeIconButton(parent, iconName, tip, QStringLiteral("scmRowAction"), 20, 12);
        if (fn) QObject::connect(b, &QToolButton::clicked, q, [fn] { fn(); });
        return b;
    }

    ScmRowWidget *makeFileRow(GroupUi *g, const Resource &r, int index, int depth, bool inTree,
                              QListWidgetItem *listItem, QTreeWidgetItem *treeItem) {
        auto *row = new ScmRowWidget(inTree ? static_cast<QWidget *>(g->tree)
                                            : static_cast<QWidget *>(g->list));
        auto *hl = new QHBoxLayout(row);
        hl->setContentsMargins(inTree ? 8 + depth * 14 : 8, 0, 4, 0);
        hl->setSpacing(5);

        auto *icon = new QLabel(row);
        icon->setObjectName(QStringLiteral("scmFileIcon"));
        icon->setPixmap(FileIcons::iconForFile(QFileInfo(r.relPath).fileName()).pixmap(16, 16));
        icon->setFixedSize(16, 16);
        icon->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(icon);

        const QString fileName = QFileInfo(r.relPath).fileName();
        auto *name = new ElidedLabel(row);
        name->setObjectName(QStringLiteral("scmPath"));
        name->setText(fileName);
        name->setToolTip(r.absPath + (r.tooltip.isEmpty() ? QString() : QStringLiteral("\n") + r.tooltip));
        name->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        name->setMinimumWidth(24);
        name->elideMode = Qt::ElideMiddle;
        name->color = r.color.isValid() ? r.color : ThemeManager::instance().color(ThemeKeys::treeForeground);
        if (r.strike) {
            QFont f = name->font();
            f.setStrikeOut(true);
            name->setFont(f);
        }
        name->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(name);

        if (!inTree) {
            const QString dirPath = QFileInfo(r.relPath).path();
            auto *dir = new ElidedLabel(row);
            dir->setObjectName(QStringLiteral("scmPathMuted"));
            dir->setText(dirPath == QStringLiteral(".") ? QString() : dirPath);
            dir->setToolTip(r.absPath);
            dir->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
            dir->setMinimumWidth(0);
            dir->elideMode = Qt::ElideLeft;
            dir->color = ThemeManager::instance().color(ThemeKeys::secondaryText);
            dir->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            dir->setVisible(!dir->text().isEmpty());
            hl->addWidget(dir, 1);
        } else {
            hl->addStretch(1);
        }

        // Inline actions, matching VS Code's SCM resource context actions.
        if (g->id == QStringLiteral("merge")) {
            hl->addWidget(makeRowAction(row, QStringLiteral("plus"), QStringLiteral("Stage Changes"),
                                        [this, groupId = g->id, index] { stageResources(groupId, {index}); }));
        } else if (g->id == QStringLiteral("index")) {
            hl->addWidget(makeRowAction(row, QStringLiteral("minus"), QStringLiteral("Unstage Changes"),
                                        [this, groupId = g->id, index] { unstageResources(groupId, {index}); }));
        } else if (g->id == QStringLiteral("workingTree") || g->id == QStringLiteral("untracked")) {
            hl->addWidget(makeRowAction(row, QStringLiteral("plus"), QStringLiteral("Stage Changes"),
                                        [this, groupId = g->id, index] { stageResources(groupId, {index}); }));
            const QString tip = r.untracked ? QStringLiteral("Delete File") : QStringLiteral("Discard Changes");
            hl->addWidget(makeRowAction(row, QStringLiteral("trash"), tip,
                                        [this, groupId = g->id, index] { discardResources(groupId, {index}); }));
        }

        auto *badge = new QLabel(r.letter, row);
        badge->setObjectName(QStringLiteral("scmStatusBadge"));
        badge->setFixedWidth(16);
        badge->setAlignment(Qt::AlignCenter);
        QFont bf = badge->font();
        bf.setBold(true);
        bf.setPixelSize(11);
        badge->setFont(bf);
        badge->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
                                 .arg(r.color.isValid() ? r.color.name()
                                                        : ThemeManager::instance().color(ThemeKeys::text).name()));
        badge->setToolTip(r.tooltip);
        badge->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(badge);

        row->onClick = [this, g, row, listItem, treeItem, inTree, r] {
            selectRow(g, row, listItem, treeItem, inTree);
            openDiff(r);
        };
        row->onDoubleClick = [this, r] {
            if (!r.absPath.isEmpty()) emit q->openFileRequested(r.absPath);
        };
        row->onContext = [this, g, row, listItem, treeItem, inTree, index](const QPoint &globalPos) {
            selectRow(g, row, listItem, treeItem, inTree);
            showResourceMenu(g->id, index, globalPos);
        };
        return row;
    }

    ScmRowWidget *makeFolderRow(GroupUi *g, FolderNode *node, QTreeWidgetItem *item, int depth) {
        auto *row = new ScmRowWidget(g->tree);
        auto *hl = new QHBoxLayout(row);
        hl->setContentsMargins(8 + depth * 14, 0, 4, 0);
        hl->setSpacing(4);

        auto *chev = makeIconButton(row, item->isExpanded() ? QStringLiteral("chevron-down")
                                                            : QStringLiteral("chevron-right"),
                                    QStringLiteral("Expand/Collapse"), QStringLiteral("scmTreeChevron"),
                                    16, 12);
        hl->addWidget(chev);
        QObject::connect(chev, &QToolButton::clicked, q, [item] {
            item->setExpanded(!item->isExpanded());
        });

        auto *icon = new QLabel(row);
        icon->setObjectName(QStringLiteral("scmFolderIcon"));
        icon->setPixmap(FileIcons::folderIcon(item->isExpanded()).pixmap(16, 16));
        icon->setFixedSize(16, 16);
        icon->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(icon);

        const QString folderRel = node->relPath;
        auto *name = new ElidedLabel(row);
        name->setObjectName(QStringLiteral("scmFolderName"));
        name->setText(node->name);
        name->setToolTip(folderRel);
        name->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        name->setMinimumWidth(20);
        name->elideMode = Qt::ElideMiddle;
        name->color = ThemeManager::instance().color(ThemeKeys::treeForeground);
        name->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(name, 1);

        if (g->id == QStringLiteral("merge")) {
            hl->addWidget(makeRowAction(row, QStringLiteral("plus"), QStringLiteral("Stage Changes"),
                                        [this, groupId = g->id, folderRel] {
                                            stageResources(groupId, indicesUnder(m_groups.value(groupId), folderRel));
                                        }));
        } else if (g->id == QStringLiteral("index")) {
            hl->addWidget(makeRowAction(row, QStringLiteral("minus"), QStringLiteral("Unstage Changes"),
                                        [this, groupId = g->id, folderRel] {
                                            unstageResources(groupId, indicesUnder(m_groups.value(groupId), folderRel));
                                        }));
        } else if (g->id == QStringLiteral("workingTree") || g->id == QStringLiteral("untracked")) {
            hl->addWidget(makeRowAction(row, QStringLiteral("plus"), QStringLiteral("Stage Changes"),
                                        [this, groupId = g->id, folderRel] {
                                            stageResources(groupId, indicesUnder(m_groups.value(groupId), folderRel));
                                        }));
            hl->addWidget(makeRowAction(row, QStringLiteral("trash"), QStringLiteral("Discard Changes"),
                                        [this, groupId = g->id, folderRel] {
                                            discardResources(groupId, indicesUnder(m_groups.value(groupId), folderRel));
                                        }));
        }

        row->onClick = [this, g, row, item] {
            selectRow(g, row, nullptr, item, true);
        };
        row->onDoubleClick = [item] {
            item->setExpanded(!item->isExpanded());
        };
        row->onContext = [this, g, row, item, folderRel](const QPoint &globalPos) {
            selectRow(g, row, nullptr, item, true);
            showFolderMenu(g->id, folderRel, globalPos);
        };
        return row;
    }

    void refresh() {
        if (m_root.isEmpty()) {
            m_isRepo = false;
            for (GroupUi *g : m_groups) {
                if (!g) continue;
                g->resources.clear();
                clearGroupView(g);
            }
            m_branchLabel->setText(QStringLiteral("\u2014"));
            m_branchCount->hide();
            showEmpty(QStringLiteral("No folder open"),
                      QStringLiteral("Open a folder to use Source Control."), false);
            updateCountBadge();
            return;
        }
        if (!resolveRepo()) {
            m_isRepo = false;
            for (GroupUi *g : m_groups) {
                if (!g) continue;
                g->resources.clear();
                clearGroupView(g);
            }
            m_branchLabel->setText(QStringLiteral("\u2014"));
            m_branchCount->hide();
            showEmpty(QStringLiteral("No Git repository"),
                      QStringLiteral("The folder currently open doesn't have a Git repository. "
                                     "Initialize a repository to enable source control features."),
                      true);
            updateCountBadge();
            return;
        }
        m_isRepo = true;
        m_emptyState->hide();
        m_header->show();
        m_commitBox->show();
        m_scroll->show();
        m_statusLabel->show();
        refreshRepoState();
        QString out;
        if (!runGitStatus(&out)) {
            setStatus(out);
            parseStatus(QString());
        } else {
            parseStatus(out);
        }
        if (m_truncated) {
            setStatus(QStringLiteral("Showing the first %1 changes. Run git status for the complete list.")
                          .arg(kMaxRenderedRows));
        } else if (m_allEmpty()) {
            if (m_statusLabel->text().isEmpty())
                setStatus(QStringLiteral("Working tree clean."));
        } else if (m_statusLabel->text() == QStringLiteral("Working tree clean.")) {
            setStatus(QString());
        }
        updateBranchHeader();
        updateViewModeButton();
        renderAllGroups();
    }

    void showEmpty(const QString &title, const QString &text, bool offerInit) {
        m_header->hide();
        m_commitBox->hide();
        m_scroll->hide();
        m_statusLabel->hide();
        m_emptyTitle->setText(title);
        m_emptyText->setText(text);
        m_initButton->setVisible(offerInit);
        m_emptyState->show();
    }

    void initRepository() {
        if (m_root.isEmpty()) return;
        QString out;
        if (!runGitOkAt(m_root, {QStringLiteral("init")}, &out)) setStatus(out);
        refresh();
        emit q->changed();
    }

    void updateViewModeButton() {
        if (!m_viewModeButton) return;
        const bool tree = m_viewMode == QStringLiteral("tree");
        m_viewModeButton->setIcon(iconFor(tree ? QStringLiteral("folder-open")
                                               : QStringLiteral("folder")));
        m_viewModeButton->setToolTip(tree ? QStringLiteral("View as List")
                                          : QStringLiteral("View as Tree"));
    }

    void toggleViewMode() {
        m_viewMode = m_viewMode == QStringLiteral("tree") ? QStringLiteral("list")
                                                           : QStringLiteral("tree");
        updateViewModeButton();
        renderAllGroups();
    }

    void setViewMode(const QString &mode) {
        m_viewMode = mode == QStringLiteral("tree") ? QStringLiteral("tree")
                                                    : QStringLiteral("list");
        updateViewModeButton();
        renderAllGroups();
    }

    void toggleGroup(const QString &id) {
        if (m_collapsedGroups.contains(id)) m_collapsedGroups.remove(id);
        else m_collapsedGroups.insert(id);
        renderGroup(m_groups.value(id));
    }

    void setAllGroupsCollapsed(bool collapsed) {
        for (GroupUi *g : m_groups) {
            if (!g) continue;
            if (collapsed) m_collapsedGroups.insert(g->id);
            else m_collapsedGroups.remove(g->id);
            renderGroup(g);
        }
    }

    void openDiff(const Resource &r) {
        if (r.absPath.isEmpty()) return;
        emit q->diffRequested(r.absPath, r.staged, r.untracked);
    }

    void viewGroupChanges(const QString &groupId) {
        GroupUi *g = m_groups.value(groupId);
        if (!g || g->resources.isEmpty()) return;
        openDiff(g->resources.first());
    }

    const Resource *resourceAt(const QString &groupId, int index) const {
        auto it = m_groups.constFind(groupId);
        if (it == m_groups.constEnd()) return nullptr;
        GroupUi *g = it.value();
        if (!g || index < 0 || index >= g->resources.size()) return nullptr;
        return &g->resources.at(index);
    }

    void refreshAfterMutation(bool ok, const QString &output) {
        if (!ok && !output.trimmed().isEmpty()) {
            refresh();
            setStatus(output);
            emit q->changed();
            return;
        }
        if (ok) setStatus(QString());
        refresh();
        if (!ok && !output.trimmed().isEmpty()) setStatus(output);
        emit q->changed();
    }

    bool confirmDialog(const QString &title, const QString &text, const QString &detailed,
                       const QString &acceptText = QString()) {
        QMessageBox box(QMessageBox::Warning, title, text, QMessageBox::NoButton, q);
        if (!detailed.isEmpty()) box.setInformativeText(detailed);
        QPushButton *yes = box.addButton(acceptText.isEmpty() ? QStringLiteral("Yes")
                                                              : acceptText,
                                         QMessageBox::AcceptRole);
        box.addButton(QStringLiteral("Cancel"), QMessageBox::RejectRole);
        box.exec();
        return box.clickedButton() == yes;
    }

    void stageResources(const QString &groupId, const QList<int> &indices) {
        GroupUi *g = m_groups.value(groupId);
        if (!g || indices.isEmpty()) return;
        const QStringList paths = relPathsFor(g, indices);
        if (paths.isEmpty()) return;
        QString out;
        QStringList args{QStringLiteral("add"), QStringLiteral("-A"),
                          QStringLiteral("--")};
        args += paths;
        const bool ok = runGitOk(args, &out);
        refreshAfterMutation(ok, out);
    }

    void stageGroup(const QString &groupId) {
        GroupUi *g = m_groups.value(groupId);
        if (!g || g->resources.isEmpty()) return;
        const QStringList paths = allRelPaths(g);
        if (paths.isEmpty()) return;
        QString out;
        bool ok = false;
        QStringList args;
        if (groupId == QStringLiteral("merge") || groupId == QStringLiteral("untracked"))
            args = {QStringLiteral("add"), QStringLiteral("--")};
        else
            args = {QStringLiteral("add"), QStringLiteral("-A"), QStringLiteral("--")};
        args += paths;
        ok = runGitOk(args, &out);
        refreshAfterMutation(ok, out);
    }

    void unstageResources(const QString &groupId, const QList<int> &indices) {
        GroupUi *g = m_groups.value(groupId);
        if (!g || indices.isEmpty()) return;
        const QStringList paths = relPathsFor(g, indices);
        if (paths.isEmpty()) return;
        QString out;
        QStringList resetArgs{QStringLiteral("reset"), QStringLiteral("-q"),
                              QStringLiteral("HEAD"), QStringLiteral("--")};
        resetArgs += paths;
        bool ok = runGitOk(resetArgs, &out);
        if (!ok) {
            QString out2;
            QStringList rmArgs{QStringLiteral("rm"), QStringLiteral("--cached"),
                               QStringLiteral("-r"), QStringLiteral("-q"), QStringLiteral("--")};
            rmArgs += paths;
            if (runGitOk(rmArgs, &out2))
                ok = true;
            else if (out.trimmed().isEmpty())
                out = out2;
        }
        refreshAfterMutation(ok, out);
    }

    void unstageGroup(const QString &groupId) {
        GroupUi *g = m_groups.value(groupId);
        if (!g || g->resources.isEmpty()) return;
        QList<int> indices;
        for (int i = 0; i < g->resources.size(); ++i) indices.append(i);
        unstageResources(groupId, indices);
    }

    void discardResources(const QString &groupId, const QList<int> &indices) {
        GroupUi *g = m_groups.value(groupId);
        if (!g || indices.isEmpty()) return;
        if (groupId != QStringLiteral("workingTree") && groupId != QStringLiteral("untracked"))
            return;
        QStringList tracked, untracked;
        for (int i : indices) {
            if (i < 0 || i >= g->resources.size()) continue;
            const Resource &r = g->resources.at(i);
            if (r.untracked) untracked.append(r.relPath);
            else tracked.append(r.relPath);
        }
        tracked.removeDuplicates();
        untracked.removeDuplicates();
        const int total = tracked.size() + untracked.size();
        if (total == 0) return;
        QString title = QStringLiteral("Discard Changes");
        QString text;
        QString detailed;
        if (untracked.isEmpty()) {
            text = total == 1
                ? QStringLiteral("Are you sure you want to discard changes in '%1'?")
                      .arg(QFileInfo(tracked.first()).fileName())
                : QStringLiteral("Are you sure you want to discard ALL changes in %1 files?").arg(total);
            detailed = QStringLiteral("This action is irreversible.");
        } else if (tracked.isEmpty()) {
            text = total == 1
                ? QStringLiteral("Are you sure you want to DELETE the untracked file '%1'?")
                      .arg(QFileInfo(untracked.first()).fileName())
                : QStringLiteral("Are you sure you want to DELETE the %1 untracked files?").arg(total);
            detailed = QStringLiteral("This action is irreversible.");
        } else {
            text = QStringLiteral("Are you sure you want to discard ALL changes in %1 files?").arg(total);
            detailed = QStringLiteral("This action is irreversible.");
        }
        if (!confirmDialog(title, text, detailed,
                           total == 1 ? QStringLiteral("Discard Changes")
                                      : QStringLiteral("Discard All %1 Changes").arg(total)))
            return;
        QString out;
        bool ok = true;
        if (!tracked.isEmpty()) {
            QString o;
            QStringList args{QStringLiteral("checkout"), QStringLiteral("--")};
            args += tracked;
            if (!runGitOk(args, &o)) {
                ok = false;
                out = o;
            }
        }
        if (ok && !untracked.isEmpty()) {
            QString o;
            QStringList args{QStringLiteral("clean"), QStringLiteral("-f"), QStringLiteral("-q"),
                             QStringLiteral("--")};
            args += untracked;
            if (!runGitOk(args, &o)) {
                ok = false;
                out = o;
            }
        }
        refreshAfterMutation(ok, out);
    }

    void cleanGroup(const QString &groupId) {
        GroupUi *g = m_groups.value(groupId);
        if (!g || g->resources.isEmpty()) return;
        QList<int> indices;
        for (int i = 0; i < g->resources.size(); ++i) indices.append(i);
        discardResources(groupId, indices);
    }

    void ignoreResources(const QString &groupId, const QList<int> &indices) {
        GroupUi *g = m_groups.value(groupId);
        if (!g || indices.isEmpty()) return;
        QStringList patterns;
        for (int i : indices) {
            if (i < 0 || i >= g->resources.size()) continue;
            QString p = g->resources.at(i).relPath;
            p.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
            p.replace(QLatin1Char('['), QStringLiteral("\\["));
            patterns.append(p);
        }
        patterns.removeDuplicates();
        if (patterns.isEmpty()) return;
        const QString ignorePath = QDir(gitDir()).absoluteFilePath(QStringLiteral(".gitignore"));
        QFile f(ignorePath);
        QString existing;
        if (f.open(QIODevice::ReadOnly)) {
            existing = QString::fromUtf8(f.readAll());
            f.close();
        }
        if (!f.open(QIODevice::WriteOnly | QIODevice::Append)) {
            setStatus(QStringLiteral("Unable to write %1").arg(ignorePath));
            return;
        }
        QString add;
        if (!existing.isEmpty() && !existing.endsWith(QLatin1Char('\n'))) add += QLatin1Char('\n');
        for (const QString &p : patterns) add += p + QLatin1Char('\n');
        f.write(add.toUtf8());
        f.close();
        refresh();
        emit q->changed();
        emit q->openFileRequested(ignorePath);
    }

    void showResourceMenu(const QString &groupId, int index, const QPoint &globalPos) {
        const Resource *rp = resourceAt(groupId, index);
        if (!rp) return;
        const Resource r = *rp;
        QMenu menu(q);
        auto add = [this, &menu](const QString &iconName, const QString &text,
                                 std::function<void()> fn, bool enabled = true) {
            QAction *a = menu.addAction(iconName.isEmpty() ? QIcon() : iconFor(iconName), text);
            a->setEnabled(enabled);
            if (fn) QObject::connect(a, &QAction::triggered, q, [fn] { fn(); });
            return a;
        };
        add(QStringLiteral("diff"), QStringLiteral("Open Changes"), [this, r] { openDiff(r); });
        add(QStringLiteral("file"), QStringLiteral("Open File"),
            [this, r] { emit q->openFileRequested(r.absPath); });
        if (groupId == QStringLiteral("merge")) {
            menu.addSeparator();
            add(QStringLiteral("plus"), QStringLiteral("Stage Changes"),
                [this, groupId, index] { stageResources(groupId, {index}); });
        } else if (groupId == QStringLiteral("index")) {
            menu.addSeparator();
            add(QStringLiteral("minus"), QStringLiteral("Unstage Changes"),
                [this, groupId, index] { unstageResources(groupId, {index}); });
        } else if (groupId == QStringLiteral("workingTree") || groupId == QStringLiteral("untracked")) {
            menu.addSeparator();
            add(QStringLiteral("plus"), QStringLiteral("Stage Changes"),
                [this, groupId, index] { stageResources(groupId, {index}); });
            add(QStringLiteral("trash"),
                r.untracked ? QStringLiteral("Delete File") : QStringLiteral("Discard Changes"),
                [this, groupId, index] { discardResources(groupId, {index}); });
            if (r.untracked) {
                add(QStringLiteral("file-plus"), QStringLiteral("Add to .gitignore"),
                    [this, groupId, index] { ignoreResources(groupId, {index}); });
            }
        }
        menu.addSeparator();
        add(QStringLiteral("files"), QStringLiteral("Reveal in Explorer"),
            [this, r] { emit q->revealInExplorerRequested(r.absPath); });
        add(QStringLiteral("copy"), QStringLiteral("Copy Path"),
            [r] { QApplication::clipboard()->setText(r.absPath); });
        add(QStringLiteral("copy"), QStringLiteral("Copy Relative Path"),
            [r] { QApplication::clipboard()->setText(r.relPath); });
        menu.exec(globalPos);
    }

    void showFolderMenu(const QString &groupId, const QString &folderRel, const QPoint &globalPos) {
        GroupUi *g = m_groups.value(groupId);
        if (!g) return;
        const QList<int> indices = indicesUnder(g, folderRel);
        if (indices.isEmpty()) return;
        QMenu menu(q);
        auto add = [this, &menu](const QString &iconName, const QString &text,
                                 std::function<void()> fn) {
            QAction *a = menu.addAction(iconName.isEmpty() ? QIcon() : iconFor(iconName), text);
            QObject::connect(a, &QAction::triggered, q, [fn] { fn(); });
            return a;
        };
        const Resource first = g->resources.at(indices.first());
        add(QStringLiteral("diff"), QStringLiteral("Open Changes"), [this, first] { openDiff(first); });
        menu.addSeparator();
        if (groupId == QStringLiteral("index")) {
            add(QStringLiteral("minus"), QStringLiteral("Unstage Changes"),
                [this, groupId, indices] { unstageResources(groupId, indices); });
        } else {
            add(QStringLiteral("plus"), QStringLiteral("Stage Changes"),
                [this, groupId, indices] { stageResources(groupId, indices); });
            if (groupId == QStringLiteral("workingTree") || groupId == QStringLiteral("untracked")) {
                add(QStringLiteral("trash"), QStringLiteral("Discard Changes"),
                    [this, groupId, indices] { discardResources(groupId, indices); });
                add(QStringLiteral("file-plus"), QStringLiteral("Add to .gitignore"),
                    [this, groupId, indices] { ignoreResources(groupId, indices); });
            }
        }
        menu.addSeparator();
        add(QStringLiteral("files"), QStringLiteral("Reveal in Explorer"),
            [this, first] { emit q->revealInExplorerRequested(first.absPath); });
        add(QStringLiteral("copy"), QStringLiteral("Copy Path"),
            [first] { QApplication::clipboard()->setText(QDir::cleanPath(first.absPath)); });
        menu.exec(globalPos);
    }

    void showGroupMenu(const QString &groupId, const QPoint &globalPos) {
        GroupUi *g = m_groups.value(groupId);
        if (!g) return;
        QMenu menu(q);
        auto add = [this, &menu](const QString &iconName, const QString &text,
                                 std::function<void()> fn) {
            QAction *a = menu.addAction(iconName.isEmpty() ? QIcon() : iconFor(iconName), text);
            QObject::connect(a, &QAction::triggered, q, [fn] { fn(); });
            return a;
        };
        if (groupId == QStringLiteral("merge")) {
            add(QStringLiteral("plus"), QStringLiteral("Stage All Merge Changes"),
                [this, groupId] { stageGroup(groupId); });
        } else if (groupId == QStringLiteral("index")) {
            add(QStringLiteral("diff"), QStringLiteral("Open Staged Changes"),
                [this, groupId] { viewGroupChanges(groupId); });
            add(QStringLiteral("minus"), QStringLiteral("Unstage All Changes"),
                [this, groupId] { unstageGroup(groupId); });
        } else {
            add(QStringLiteral("diff"), QStringLiteral("Open Changes"),
                [this, groupId] { viewGroupChanges(groupId); });
            add(QStringLiteral("plus"), QStringLiteral("Stage All Changes"),
                [this, groupId] { stageGroup(groupId); });
            add(QStringLiteral("trash"), QStringLiteral("Discard All Changes"),
                [this, groupId] { cleanGroup(groupId); });
        }
        menu.addSeparator();
        add(QString(), m_collapsedGroups.contains(groupId) ? QStringLiteral("Expand Group")
                                                           : QStringLiteral("Collapse Group"),
            [this, groupId] { toggleGroup(groupId); });
        menu.exec(globalPos);
    }

    void showListContextMenu(const QString &groupId, const QPoint &pos) {
        GroupUi *g = m_groups.value(groupId);
        if (!g) return;
        QListWidgetItem *item = g->list->itemAt(pos);
        if (!item) return;
        const int index = item->data(RoleIndex).toInt();
        g->list->setCurrentItem(item);
        showResourceMenu(groupId, index, g->list->viewport()->mapToGlobal(pos));
    }

    void showTreeContextMenu(const QString &groupId, const QPoint &pos) {
        GroupUi *g = m_groups.value(groupId);
        if (!g) return;
        QTreeWidgetItem *item = g->tree->itemAt(pos);
        if (!item) return;
        g->tree->setCurrentItem(item);
        const QPoint globalPos = g->tree->viewport()->mapToGlobal(pos);
        if (item->data(0, RoleKind).toInt() == 1) {
            showFolderMenu(groupId, item->data(0, RoleRelPath).toString(), globalPos);
        } else {
            showResourceMenu(groupId, item->data(0, RoleIndex).toInt(), globalPos);
        }
    }

    void buildCommitMenu() {
        m_commitMenu->clear();
        auto add = [this](QMenu *menu, const QString &text, std::function<void()> fn,
                          const QKeySequence &shortcut = QKeySequence()) {
            QAction *a = menu->addAction(text);
            if (!shortcut.isEmpty()) a->setShortcut(shortcut);
            QObject::connect(a, &QAction::triggered, q, [fn] { fn(); });
            return a;
        };
        add(m_commitMenu, QStringLiteral("Commit"), [this] { commitPrimary(); });
        add(m_commitMenu, QStringLiteral("Commit All"), [this] { doCommit(true, false, false, false, false); });
        add(m_commitMenu, QStringLiteral("Commit Staged"), [this] { doCommit(false, false, false, false, false); });
        add(m_commitMenu, QStringLiteral("Commit (Amend)"), [this] { doCommit(false, true, false, false, false); });
        add(m_commitMenu, QStringLiteral("Commit All (Amend)"), [this] { doCommit(true, true, false, false, false); });
        add(m_commitMenu, QStringLiteral("Commit (Signed Off)"), [this] { doCommit(false, false, true, false, false); });
        add(m_commitMenu, QStringLiteral("Commit (No Verify)"), [this] { doCommit(false, false, false, true, false); });
        add(m_commitMenu, QStringLiteral("Commit Empty"), [this] { doCommit(false, false, false, false, true); });
        m_commitMenu->addSeparator();
        add(m_commitMenu, QStringLiteral("Commit & Push"), [this] {
            if (doCommit(false, false, false, false, false)) push();
        });
        add(m_commitMenu, QStringLiteral("Commit All & Push"), [this] {
            if (doCommit(true, false, false, false, false)) push();
        });
        add(m_commitMenu, QStringLiteral("Undo Last Commit"), [this] { undoCommit(); });
        if (m_inMerge) add(m_commitMenu, QStringLiteral("Abort Merge"), [this] { abortOperation(QStringLiteral("merge")); });
        if (m_inRebase) add(m_commitMenu, QStringLiteral("Abort Rebase"), [this] { abortOperation(QStringLiteral("rebase")); });
        if (m_inCherryPick) add(m_commitMenu, QStringLiteral("Abort Cherry-Pick"), [this] { abortOperation(QStringLiteral("cherry-pick")); });
        if (m_inRevert) add(m_commitMenu, QStringLiteral("Abort Revert"), [this] { abortOperation(QStringLiteral("revert")); });
    }

    void buildMoreMenu() {
        m_moreMenu->clear();
        auto add = [this](QMenu *menu, const QString &text, std::function<void()> fn) {
            QAction *a = menu->addAction(text);
            QObject::connect(a, &QAction::triggered, q, [fn] { fn(); });
            return a;
        };
        QMenu *commitMenu = m_moreMenu->addMenu(QStringLiteral("Commit"));
        add(commitMenu, QStringLiteral("Commit"), [this] { commitPrimary(); });
        add(commitMenu, QStringLiteral("Commit All"), [this] { doCommit(true, false, false, false, false); });
        add(commitMenu, QStringLiteral("Commit Staged"), [this] { doCommit(false, false, false, false, false); });
        add(commitMenu, QStringLiteral("Commit (Amend)"), [this] { doCommit(false, true, false, false, false); });
        add(commitMenu, QStringLiteral("Commit (Signed Off)"), [this] { doCommit(false, false, true, false, false); });
        add(commitMenu, QStringLiteral("Commit (No Verify)"), [this] { doCommit(false, false, false, true, false); });
        add(commitMenu, QStringLiteral("Commit Empty"), [this] { doCommit(false, false, false, false, true); });
        add(commitMenu, QStringLiteral("Undo Last Commit"), [this] { undoCommit(); });

        QMenu *changesMenu = m_moreMenu->addMenu(QStringLiteral("Changes"));
        add(changesMenu, QStringLiteral("Stage All Changes"), [this] { stageGroup(QStringLiteral("workingTree")); });
        add(changesMenu, QStringLiteral("Unstage All Changes"), [this] { unstageGroup(QStringLiteral("index")); });
        add(changesMenu, QStringLiteral("Discard All Changes"), [this] { cleanGroup(QStringLiteral("workingTree")); });
        add(changesMenu, QStringLiteral("Stage All Merge Changes"), [this] { stageGroup(QStringLiteral("merge")); });

        QMenu *pullPushMenu = m_moreMenu->addMenu(QStringLiteral("Pull, Push"));
        add(pullPushMenu, QStringLiteral("Pull"), [this] { pull(); });
        add(pullPushMenu, QStringLiteral("Push"), [this] { push(); });
        add(pullPushMenu, QStringLiteral("Sync"), [this] { sync(); });
        add(pullPushMenu, QStringLiteral("Publish Branch"), [this] { publishBranch(); });

        QMenu *fetchMenu = m_moreMenu->addMenu(QStringLiteral("Fetch"));
        add(fetchMenu, QStringLiteral("Fetch"), [this] { fetch(); });
        add(fetchMenu, QStringLiteral("Fetch (Prune)"), [this] { fetchPrune(); });
        add(fetchMenu, QStringLiteral("Fetch From All Remotes"), [this] { fetchAll(); });

        QMenu *branchMenu = m_moreMenu->addMenu(QStringLiteral("Branch"));
        add(branchMenu, QStringLiteral("Create Branch..."), [this] { createBranch(); });
        add(branchMenu, QStringLiteral("Checkout to Branch..."), [this] { checkoutBranch(); });
        add(branchMenu, QStringLiteral("Merge Branch..."), [this] { mergeBranch(); });
        add(branchMenu, QStringLiteral("Rebase Branch..."), [this] { rebaseBranch(); });
        add(branchMenu, QStringLiteral("Cherry-Pick Commit..."), [this] { cherryPick(); });

        QMenu *stashMenu = m_moreMenu->addMenu(QStringLiteral("Stash"));
        add(stashMenu, QStringLiteral("Stash Changes"), [this] { stashPush(false, false); });
        add(stashMenu, QStringLiteral("Stash Changes (Include Untracked)"), [this] { stashPush(true, false); });
        add(stashMenu, QStringLiteral("Stash Changes (Staged)"), [this] { stashPush(false, true); });
        stashMenu->addSeparator();
        add(stashMenu, QStringLiteral("Pop Stash..."), [this] { stashPop(); });
        add(stashMenu, QStringLiteral("Apply Stash..."), [this] { stashApply(); });
        add(stashMenu, QStringLiteral("Drop Stash..."), [this] { stashDrop(); });

        QMenu *tagMenu = m_moreMenu->addMenu(QStringLiteral("Tags"));
        add(tagMenu, QStringLiteral("Create Tag..."), [this] { createTag(); });

        m_moreMenu->addSeparator();
        QMenu *viewMenu = m_moreMenu->addMenu(QStringLiteral("View"));
        auto *group = new QActionGroup(viewMenu);
        QAction *listAction = viewMenu->addAction(QStringLiteral("View as List"));
        listAction->setCheckable(true);
        listAction->setChecked(m_viewMode != QStringLiteral("tree"));
        group->addAction(listAction);
        QObject::connect(listAction, &QAction::triggered, q, [this] { setViewMode(QStringLiteral("list")); });
        QAction *treeAction = viewMenu->addAction(QStringLiteral("View as Tree"));
        treeAction->setCheckable(true);
        treeAction->setChecked(m_viewMode == QStringLiteral("tree"));
        group->addAction(treeAction);
        QObject::connect(treeAction, &QAction::triggered, q, [this] { setViewMode(QStringLiteral("tree")); });
        viewMenu->addSeparator();
        add(viewMenu, QStringLiteral("Collapse All Groups"), [this] { setAllGroupsCollapsed(true); });
        add(viewMenu, QStringLiteral("Expand All Groups"), [this] { setAllGroupsCollapsed(false); });
        add(viewMenu, QStringLiteral("Refresh"), [this] { refresh(); });
    }

    void commitPrimary() {
        if (!m_isRepo) return;
        if (m_amend && m_amend->isChecked()) {
            doCommit(false, true, false, false, false);
            return;
        }
        if (!m_hasStaged && m_hasWorking) {
            QMessageBox box(QMessageBox::Question, QStringLiteral("Commit"),
                            QStringLiteral("There are no staged changes to commit.\n\n"
                                           "Would you like to stage all your changes and commit them directly?"),
                            QMessageBox::Yes | QMessageBox::No, q);
            if (box.exec() != QMessageBox::Yes) return;
            doCommit(true, false, false, false, false);
            return;
        }
        doCommit(false, false, false, false, false);
    }

    bool doCommit(bool stageAll, bool amend, bool signoff, bool noVerify, bool allowEmpty) {
        if (!m_isRepo) return false;
        const QString msg = m_message ? m_message->toPlainText().trimmed() : QString();
        if (msg.isEmpty() && !amend) {
            setStatus(QStringLiteral("Write a commit message first."));
            return false;
        }
        if (stageAll) {
            QString out;
            if (!runGitOk({QStringLiteral("add"), QStringLiteral("-A")}, &out)) {
                setStatus(out);
                return false;
            }
        }
        const bool hasStagedNow = m_hasStaged || stageAll;
        if (!hasStagedNow && !amend && !allowEmpty && !m_inMerge && !m_inRebase) {
            if (m_hasWorking) {
                setStatus(QStringLiteral("There are no staged changes to commit."));
            } else {
                setStatus(QStringLiteral("There are no changes to commit."));
            }
            return false;
        }
        QStringList args{QStringLiteral("commit")};
        if (amend) args << QStringLiteral("--amend");
        if (signoff) args << QStringLiteral("--signoff");
        if (noVerify) args << QStringLiteral("--no-verify");
        if (allowEmpty) args << QStringLiteral("--allow-empty");
        if (msg.isEmpty() && amend)
            args << QStringLiteral("--no-edit");
        else
            args << QStringLiteral("-m") << msg;
        const bool ok = runGitVisible(args, QStringLiteral("git commit"));
        if (ok) {
            if (m_message) m_message->clear();
            if (m_amend) m_amend->setChecked(false);
        }
        refresh();
        emit q->changed();
        return ok;
    }

    void undoCommit() {
        QString out;
        QString parents;
        if (!runGitOk({QStringLiteral("rev-list"), QStringLiteral("--parents"),
                       QStringLiteral("-n"), QStringLiteral("1"), QStringLiteral("HEAD")}, &parents)
            || parents.trimmed().isEmpty()) {
            setStatus(QStringLiteral("Can't undo because HEAD doesn't point to any commit."));
            return;
        }
        const QStringList fields = parents.trimmed().split(QLatin1Char(' '));
        if (fields.size() > 2) {
            if (!confirmDialog(QStringLiteral("Undo Merge Commit"),
                               QStringLiteral("The last commit was a merge commit. Are you sure you want to undo it?"),
                               QString(), QStringLiteral("Undo Merge Commit")))
                return;
        }
        QString message;
        runGitOk({QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%B")}, &message);
        bool ok = false;
        if (fields.size() > 1) {
            ok = runGitOk({QStringLiteral("reset"), QStringLiteral("--mixed"), QStringLiteral("HEAD~")}, &out);
        } else {
            ok = runGitOk({QStringLiteral("update-ref"), QStringLiteral("-d"), QStringLiteral("HEAD")}, &out);
            if (ok) {
                QString o2;
                runGitOk({QStringLiteral("rm"), QStringLiteral("-r"), QStringLiteral("--cached"),
                          QStringLiteral("-q"), QStringLiteral(".")}, &o2);
            }
        }
        if (ok && m_message) m_message->setPlainText(message.trimmed());
        refreshAfterMutation(ok, out);
    }

    void abortOperation(const QString &kind) {
        QString out;
        const bool ok = runGitOk({kind, QStringLiteral("--abort")}, &out);
        refreshAfterMutation(ok, out);
    }

    void fetch() {
        runGitVisible({QStringLiteral("fetch")}, QStringLiteral("git fetch"));
        refresh();
        emit q->changed();
    }

    void fetchPrune() {
        runGitVisible({QStringLiteral("fetch"), QStringLiteral("--prune")}, QStringLiteral("git fetch --prune"));
        refresh();
        emit q->changed();
    }

    void fetchAll() {
        runGitVisible({QStringLiteral("fetch"), QStringLiteral("--all")}, QStringLiteral("git fetch --all"));
        refresh();
        emit q->changed();
    }

    void pull() {
        runGitVisible({QStringLiteral("pull")}, QStringLiteral("git pull"));
        refresh();
        emit q->changed();
    }

    void push() {
        runGitVisible({QStringLiteral("push")}, QStringLiteral("git push"));
        refresh();
        emit q->changed();
    }

    void publishBranch() {
        if (m_branch.isEmpty() || m_branch == QStringLiteral("HEAD")) {
            setStatus(QStringLiteral("Cannot publish a detached HEAD."));
            return;
        }
        runGitVisible({QStringLiteral("push"), QStringLiteral("--set-upstream"),
                       QStringLiteral("origin"), m_branch},
                      QStringLiteral("git push --set-upstream"));
        refresh();
        emit q->changed();
    }

    void sync() {
        const bool pulled = runGitVisible({QStringLiteral("pull")}, QStringLiteral("git pull"));
        if (pulled)
            runGitVisible({QStringLiteral("push")}, QStringLiteral("git push"));
        refresh();
        emit q->changed();
    }

    QStringList localBranches() {
        QString out;
        runGitOk({QStringLiteral("branch"), QStringLiteral("--format=%(refname:short)")}, &out);
        QStringList result;
        for (const QString &line : out.split(QLatin1Char('\n'))) {
            const QString b = line.trimmed();
            if (!b.isEmpty()) result.append(b);
        }
        result.removeDuplicates();
        return result;
    }

    void createBranch() {
        bool ok = false;
        const QString name = QInputDialog::getText(q, QStringLiteral("Create Branch"),
                                                   QStringLiteral("Branch name:"), QLineEdit::Normal,
                                                   QString(), &ok).trimmed();
        if (!ok || name.isEmpty()) return;
        const bool done = runGitVisible({QStringLiteral("checkout"), QStringLiteral("-b"), name},
                                        QStringLiteral("git checkout -b"));
        refresh();
        emit q->changed();
        Q_UNUSED(done);
    }

    void checkoutBranch() {
        QStringList branches = localBranches();
        if (branches.isEmpty()) {
            setStatus(QStringLiteral("No branches to checkout."));
            return;
        }
        bool ok = false;
        const QString current = m_branch;
        int currentIndex = branches.indexOf(current);
        const QString branch = QInputDialog::getItem(q, QStringLiteral("Checkout to Branch"),
                                                     QStringLiteral("Select a branch:"), branches,
                                                     qMax(0, currentIndex), false, &ok);
        if (!ok || branch.isEmpty() || branch == current) return;
        runGitVisible({QStringLiteral("checkout"), branch}, QStringLiteral("git checkout"));
        refresh();
        emit q->changed();
    }

    void mergeBranch() {
        QStringList branches = localBranches();
        branches.removeAll(m_branch);
        if (branches.isEmpty()) {
            setStatus(QStringLiteral("No other branches to merge."));
            return;
        }
        bool ok = false;
        const QString branch = QInputDialog::getItem(q, QStringLiteral("Merge Branch"),
                                                     QStringLiteral("Select a branch to merge into '%1':").arg(m_branch),
                                                     branches, 0, false, &ok);
        if (!ok || branch.isEmpty()) return;
        runGitVisible({QStringLiteral("merge"), QStringLiteral("--no-edit"), branch},
                      QStringLiteral("git merge"));
        refresh();
        emit q->changed();
    }

    void rebaseBranch() {
        QStringList branches = localBranches();
        branches.removeAll(m_branch);
        if (branches.isEmpty()) {
            setStatus(QStringLiteral("No other branches to rebase onto."));
            return;
        }
        bool ok = false;
        const QString branch = QInputDialog::getItem(q, QStringLiteral("Rebase Branch"),
                                                     QStringLiteral("Select a branch to rebase '%1' onto:").arg(m_branch),
                                                     branches, 0, false, &ok);
        if (!ok || branch.isEmpty()) return;
        runGitVisible({QStringLiteral("rebase"), branch}, QStringLiteral("git rebase"));
        refresh();
        emit q->changed();
    }

    void cherryPick() {
        bool ok = false;
        const QString hash = QInputDialog::getText(q, QStringLiteral("Cherry-Pick Commit"),
                                                   QStringLiteral("Commit hash:"), QLineEdit::Normal,
                                                   QString(), &ok).trimmed();
        if (!ok || hash.isEmpty()) return;
        runGitVisible({QStringLiteral("cherry-pick"), hash}, QStringLiteral("git cherry-pick"));
        refresh();
        emit q->changed();
    }

    void createTag() {
        bool ok = false;
        const QString name = QInputDialog::getText(q, QStringLiteral("Create Tag"),
                                                   QStringLiteral("Tag name:"), QLineEdit::Normal,
                                                   QString(), &ok).trimmed();
        if (!ok || name.isEmpty()) return;
        QString out;
        const bool done = runGitOk({QStringLiteral("tag"), name}, &out);
        refreshAfterMutation(done, out);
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
        runGitVisible(args, QStringLiteral("git stash push"));
        refresh();
        emit q->changed();
    }

    QStringList stashes() {
        QString out;
        runGitOk({QStringLiteral("stash"), QStringLiteral("list"), QStringLiteral("--format=%gd|%s")}, &out);
        QStringList result;
        for (const QString &line : out.split(QLatin1Char('\n'))) {
            if (!line.trimmed().isEmpty()) result.append(line.trimmed());
        }
        return result;
    }

    QString pickStash(const QString &title) {
        const QStringList items = stashes();
        if (items.isEmpty()) {
            setStatus(QStringLiteral("There are no stashes."));
            return QString();
        }
        QStringList labels;
        for (const QString &item : items) labels.append(item);
        bool ok = false;
        const QString picked = QInputDialog::getItem(q, title, QStringLiteral("Select a stash:"),
                                                     labels, 0, false, &ok);
        if (!ok || picked.isEmpty()) return QString();
        return picked.section(QLatin1Char('|'), 0, 0);
    }

    void stashPop() {
        const QString ref = pickStash(QStringLiteral("Pop Stash"));
        if (ref.isEmpty()) return;
        runGitVisible({QStringLiteral("stash"), QStringLiteral("pop"), ref}, QStringLiteral("git stash pop"));
        refresh();
        emit q->changed();
    }

    void stashApply() {
        const QString ref = pickStash(QStringLiteral("Apply Stash"));
        if (ref.isEmpty()) return;
        runGitVisible({QStringLiteral("stash"), QStringLiteral("apply"), ref}, QStringLiteral("git stash apply"));
        refresh();
        emit q->changed();
    }

    void stashDrop() {
        const QString ref = pickStash(QStringLiteral("Drop Stash"));
        if (ref.isEmpty()) return;
        QString out;
        const bool ok = runGitOk({QStringLiteral("stash"), QStringLiteral("drop"), ref}, &out);
        refreshAfterMutation(ok, out);
    }
};

GitPanel::GitPanel(QWidget *parent) : QWidget(parent), d(new Impl(this)) {}

GitPanel::~GitPanel() = default;

void GitPanel::setRoot(const QString &path) {
    d->m_root = path;
}

void GitPanel::refresh() {
    d->refresh();
}

int GitPanel::changeCount() const {
    return d->m_lastCount < 0 ? 0 : d->m_lastCount;
}

bool GitPanel::isTreeMode() const {
    return d->m_viewMode == QStringLiteral("tree");
}

QString GitPanel::viewMode() const {
    return d->m_viewMode;
}

void GitPanel::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    refresh();
}
