#include "ide/ui/TimelinePanel.h"
#include "ide/core/ChildEnv.h"
#include "core/theme.h"
#include "ide/ui/FileIcons.h"
#include "ide/ui/Icons.h"
#include "ide/ui/Theme.h"
#include "ide/ui/ThemeManager.h"
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QEnterEvent>
#include <QFileInfo>
#include <QFrame>
#include <QMap>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QVector>
#include <QSet>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>

namespace {

constexpr int kCommitRowHeight = 46;
constexpr int kFileRowHeight = 24;
constexpr int kLaneWidth = 12;
constexpr int kLaneStart = 8;
constexpr int kPageSize = 50;

enum HistoryRole {
    HRoleKind = Qt::UserRole,
    HRoleCommitIndex,
    HRoleCommitHash,
    HRoleParentHash,
    HRoleRelPath,
    HRoleOldRelPath,
    HRoleStatus,
    HRoleAbsPath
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

class TreeRowWidget : public QWidget {
public:
    explicit TreeRowWidget(int height, QWidget *parent = nullptr) : QWidget(parent) {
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

QColor contrastForeground(const QColor &bg) {
    return bg.lightness() > 150 ? QColor(20, 20, 20) : QColor(242, 242, 242);
}

QColor laneColor(int lane) {
    const ThemeManager &t = ThemeManager::instance();
    QVector<QColor> palette{
        t.color(ThemeKeys::accent),
        t.color(ThemeKeys::gitModified),
        t.color(ThemeKeys::gitAdded),
        t.color(ThemeKeys::gitRenamed),
        t.color(ThemeKeys::gitUntracked),
        t.color(ThemeKeys::gitConflict),
        t.color(ThemeKeys::information),
        t.color(ThemeKeys::warning)
    };
    if (palette.isEmpty()) return t.color(ThemeKeys::text);
    return desaturate(palette.at(lane % palette.size()));
}

struct GraphData {
    int nodeLane = 0;
    QVector<int> topLanes;
    QVector<int> bottomLanes;
    QVector<int> parentTargets;
    bool startsAtNode = false;
    bool isHead = false;
    int laneCount = 1;
};

class GraphCanvas : public QWidget {
public:
    explicit GraphCanvas(QWidget *parent = nullptr) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAutoFillBackground(false);
    }
    GraphData data;

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const qreal mid = height() / 2.0;
        auto laneX = [](int lane) { return qreal(kLaneStart + lane * kLaneWidth); };
        const QColor nodeColor = laneColor(data.nodeLane);

        for (int lane : data.topLanes) {
            if (lane == data.nodeLane && data.startsAtNode) continue;
            p.setPen(QPen(laneColor(lane), 2.0));
            p.drawLine(QPointF(laneX(lane), 0.0), QPointF(laneX(lane), mid));
        }
        for (int lane : data.bottomLanes) {
            p.setPen(QPen(laneColor(lane), 2.0));
            p.drawLine(QPointF(laneX(lane), mid), QPointF(laneX(lane), height()));
        }
        for (int target : data.parentTargets) {
            if (target == data.nodeLane) continue;
            const QColor c = laneColor(target);
            p.setPen(QPen(c, 2.0));
            QPainterPath path;
            const qreal nx = laneX(data.nodeLane);
            const qreal tx = laneX(target);
            path.moveTo(nx, mid);
            path.cubicTo(nx, mid + 12.0, tx, mid + 4.0, tx, mid + 16.0);
            path.lineTo(tx, height());
            p.drawPath(path);
        }
        p.setPen(Qt::NoPen);
        p.setBrush(nodeColor);
        p.drawEllipse(QPointF(laneX(data.nodeLane), mid), 4.0, 4.0);
        if (data.isHead) {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(ThemeManager::instance().color(ThemeKeys::accent), 1.5));
            p.drawEllipse(QPointF(laneX(data.nodeLane), mid), 6.5, 6.5);
        }
    }
};

struct RefBadge {
    QString text;
    QColor bg;
    QColor fg;
    QString tip;
};

QList<RefBadge> parseRefBadges(const QString &raw) {
    QList<RefBadge> badges;
    const ThemeManager &t = ThemeManager::instance();
    const QStringList parts = raw.split(QStringLiteral(", "), Qt::SkipEmptyParts);
    for (QString token : parts) {
        token = token.trimmed();
        if (token.isEmpty()) continue;
        RefBadge b;
        if (token.startsWith(QStringLiteral("HEAD -> "))) {
            b.text = token.mid(8).trimmed();
            b.bg = t.color(ThemeKeys::accent);
            b.fg = t.color(ThemeKeys::accentForeground);
            b.tip = token;
        } else if (token.startsWith(QStringLiteral("tag: "))) {
            b.text = token.mid(5).trimmed();
            b.bg = t.color(ThemeKeys::gitRenamed);
            b.fg = contrastForeground(b.bg);
            b.tip = QStringLiteral("Tag ") + b.text;
        } else if (token == QStringLiteral("HEAD")) {
            b.text = QStringLiteral("HEAD");
            b.bg = t.color(ThemeKeys::accent);
            b.fg = t.color(ThemeKeys::accentForeground);
            b.tip = QStringLiteral("HEAD");
        } else {
            b.text = token;
            b.bg = t.color(ThemeKeys::buttonBackground);
            b.fg = t.color(ThemeKeys::secondaryText);
            b.tip = token;
        }
        if (b.text.size() > 22) b.text = b.text.left(21) + QStringLiteral("\u2026");
        badges.append(b);
        if (badges.size() >= 4) break;
    }
    return badges;
}

struct HistoryFile {
    QString status;
    QString path;
    QString oldPath;
};

struct FolderNode {
    QString name;
    QString relPath;
    QList<FolderNode *> children;
    QList<int> fileIndices;
    QMap<QString, FolderNode *> byName;
};

QString statusWord(const QString &status) {
    const QChar c = status.isEmpty() ? QChar() : status.at(0);
    if (c == QLatin1Char('A')) return QStringLiteral("Added");
    if (c == QLatin1Char('M')) return QStringLiteral("Modified");
    if (c == QLatin1Char('D')) return QStringLiteral("Deleted");
    if (c == QLatin1Char('R')) return QStringLiteral("Renamed");
    if (c == QLatin1Char('C')) return QStringLiteral("Copied");
    if (c == QLatin1Char('T')) return QStringLiteral("Type Changed");
    if (c == QLatin1Char('U')) return QStringLiteral("Unmerged");
    return QStringLiteral("Changed");
}

QColor statusColor(const QString &status) {
    const ThemeManager &t = ThemeManager::instance();
    const QChar c = status.isEmpty() ? QChar() : status.at(0);
    QColor col;
    if (c == QLatin1Char('A')) col = t.color(ThemeKeys::gitAdded);
    else if (c == QLatin1Char('D')) col = t.color(ThemeKeys::gitDeleted);
    else if (c == QLatin1Char('R') || c == QLatin1Char('C')) col = t.color(ThemeKeys::gitRenamed);
    else if (c == QLatin1Char('U')) col = t.color(ThemeKeys::gitConflict);
    else col = t.color(ThemeKeys::gitModified);
    return desaturate(col);
}

} // namespace

struct TimelinePanel::Impl {
    struct Commit {
        QString hash;
        QString shortHash;
        QStringList parents;
        QString author;
        QString date;
        QString subject;
        QString refsRaw;
        int lane = 0;
        int laneCount = 1;
        QVector<int> topLanes;
        QVector<int> bottomLanes;
        QVector<int> parentTargets;
        bool startsAtNode = false;
        bool isHead = false;
        bool changesLoaded = false;
        QTreeWidgetItem *item = nullptr;
    };

    TimelinePanel *q = nullptr;
    QString m_root;
    QString m_gitRoot;
    QString m_viewMode = QStringLiteral("list");
    QVector<Commit> m_commits;
    QVector<HistoryFile> m_files;
    int m_loaded = kPageSize;
    int m_total = 0;
    int m_maxLanes = 1;
    bool m_loading = false;
    QString m_sheetForTheme;
    QString m_sheetCache;

    QWidget *m_header = nullptr;
    ElidedLabel *m_branchLabel = nullptr;
    QToolButton *m_refreshButton = nullptr;
    QToolButton *m_fetchButton = nullptr;
    QToolButton *m_pullButton = nullptr;
    QToolButton *m_pushButton = nullptr;
    QToolButton *m_viewModeButton = nullptr;
    QTreeWidget *m_tree = nullptr;
    QPushButton *m_loadMore = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_emptyLabel = nullptr;
    QPointer<TreeRowWidget> m_selectedRow;

    explicit Impl(TimelinePanel *owner) : q(owner) {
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
        s += QStringLiteral("#timelineView { background: transparent; }\n");
        s += QStringLiteral("#timelineView QLabel { color: %1; background: transparent; font-size: 12px; }\n")
                 .arg(N(ThemeKeys::text));
        s += QStringLiteral("#timelineView QLabel#historyBranchLabel { font-weight: 600; }\n");
        s += QStringLiteral("#timelineView QLabel#historyMeta { color: %1; font-size: 10px; }\n")
                 .arg(N(ThemeKeys::secondaryText));
        s += QStringLiteral("#timelineView QLabel#historySubject { font-weight: 600; }\n");
        s += QStringLiteral("#timelineView QLabel#historyEmpty { color: %1; font-size: 12px; padding: 20px; }\n")
                 .arg(N(ThemeKeys::secondaryText));
        s += QStringLiteral("#timelineView QLabel#historyStatus { color: %1; font-size: 11px; border-top: 1px solid %2; padding: 4px 10px; }\n")
                 .arg(N(ThemeKeys::secondaryText), N(ThemeKeys::divider));
        s += QStringLiteral("#timelineView QToolButton { border: 0; background: transparent; color: %1; padding: 2px; border-radius: 5px; }\n")
                 .arg(N(ThemeKeys::text));
        s += QStringLiteral("#timelineView QToolButton:hover { background: %1; }\n").arg(N(ThemeKeys::sidebarHover));
        s += QStringLiteral("#timelineView QToolButton#historyRowAction, #timelineView QToolButton#historyChevron { padding: 0; border: none; background: transparent; }\n");
        s += QStringLiteral("#timelineView QToolButton#historyRowAction:hover, #timelineView QToolButton#historyChevron:hover { background: %1; }\n")
                 .arg(N(ThemeKeys::sidebarHover));
        s += QStringLiteral("#timelineView QTreeWidget { background: transparent; border: 0; outline: 0; padding: 0; }\n");
        s += QStringLiteral("#timelineView QTreeWidget::item { border: 0; padding: 0; margin: 0; background: transparent; }\n");
        s += QStringLiteral("#timelineView QTreeWidget::item:selected, #timelineView QTreeWidget::item:hover { background: transparent; }\n");
        s += QStringLiteral("#timelineView QPushButton#historyLoadMore { background: transparent; border: 0; border-top: 1px solid %1; color: %2; padding: 6px 10px; text-align: left; font-size: 11px; }\n")
                 .arg(N(ThemeKeys::divider), N(ThemeKeys::accent));
        s += QStringLiteral("#timelineView QPushButton#historyLoadMore:hover { background: %1; }\n").arg(N(ThemeKeys::sidebarHover));
        m_sheetCache = s;
        m_sheetForTheme = key;
        return s;
    }

    QToolButton *addHeaderAction(QHBoxLayout *hl, const QString &iconName, const QString &tip,
                                 const QString &objectName, std::function<void()> fn) {
        auto *b = new QToolButton(m_header);
        b->setObjectName(objectName);
        b->setIcon(iconFor(iconName));
        b->setIconSize(QSize(15, 15));
        b->setToolTip(tip);
        b->setAutoRaise(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setFixedSize(24, 24);
        hl->addWidget(b);
        if (fn) QObject::connect(b, &QToolButton::clicked, q, [fn] { fn(); });
        return b;
    }

    void buildUi() {
        q->setObjectName(QStringLiteral("timelineView"));
        auto *l = new QVBoxLayout(q);
        l->setContentsMargins(0, 0, 0, 0);
        l->setSpacing(0);
        q->setStyleSheet(styleSheet());

        m_header = new QWidget(q);
        m_header->setObjectName(QStringLiteral("historyHeader"));
        auto *hl = new QHBoxLayout(m_header);
        hl->setContentsMargins(10, 6, 8, 4);
        hl->setSpacing(3);
        auto *branchIcon = new QLabel(m_header);
        branchIcon->setPixmap(iconFor(QStringLiteral("git")).pixmap(14, 14));
        hl->addWidget(branchIcon);
        m_branchLabel = new ElidedLabel(m_header);
        m_branchLabel->setObjectName(QStringLiteral("historyBranchLabel"));
        m_branchLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_branchLabel->setMinimumWidth(40);
        hl->addWidget(m_branchLabel, 1);
        m_refreshButton = addHeaderAction(hl, QStringLiteral("refresh"), QStringLiteral("Refresh History"),
                                          QStringLiteral("historyRefreshButton"), [this] { refresh(); });
        m_fetchButton = addHeaderAction(hl, QStringLiteral("download"), QStringLiteral("Fetch From All Remotes"),
                                        QStringLiteral("historyFetchButton"), [this] { fetchAll(); });
        m_pullButton = addHeaderAction(hl, QStringLiteral("arrow-down"), QStringLiteral("Pull"),
                                       QStringLiteral("historyPullButton"), [this] { pull(); });
        m_pushButton = addHeaderAction(hl, QStringLiteral("arrow-up"), QStringLiteral("Push"),
                                       QStringLiteral("historyPushButton"), [this] { push(); });
        m_viewModeButton = addHeaderAction(hl, QStringLiteral("folder"), QStringLiteral("View as Tree"),
                                           QStringLiteral("historyViewModeButton"), [this] { toggleViewMode(); });
        l->addWidget(m_header);

        m_tree = new QTreeWidget(q);
        m_tree->setObjectName(QStringLiteral("historyTree"));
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
                             auto *row = cur ? dynamic_cast<TreeRowWidget *>(m_tree->itemWidget(cur, 0)) : nullptr;
                             if (m_selectedRow && m_selectedRow != row) m_selectedRow->setSelected(false);
                             m_selectedRow = row;
                             if (row) row->setSelected(true);
                         });
        QObject::connect(m_tree, &QTreeWidget::itemExpanded, q, [this](QTreeWidgetItem *item) {
            const int kind = item->data(0, HRoleKind).toInt();
            if (kind == 0) {
                const int idx = item->data(0, HRoleCommitIndex).toInt();
                if (idx >= 0 && idx < m_commits.size()) loadChanges(idx);
                updateItemChevron(item);
            } else if (kind == 2) {
                updateItemChevron(item);
            }
        });
        QObject::connect(m_tree, &QTreeWidget::itemCollapsed, q, [this](QTreeWidgetItem *item) {
            if (item->data(0, HRoleKind).toInt() != 1) updateItemChevron(item);
        });
        l->addWidget(m_tree, 1);

        m_emptyLabel = new QLabel(q);
        m_emptyLabel->setObjectName(QStringLiteral("historyEmpty"));
        m_emptyLabel->setAlignment(Qt::AlignCenter);
        m_emptyLabel->setWordWrap(true);
        m_emptyLabel->hide();
        l->addWidget(m_emptyLabel, 1);

        m_loadMore = new QPushButton(QStringLiteral("Load More..."), q);
        m_loadMore->setObjectName(QStringLiteral("historyLoadMore"));
        m_loadMore->setCursor(Qt::PointingHandCursor);
        m_loadMore->hide();
        QObject::connect(m_loadMore, &QPushButton::clicked, q, [this] {
            m_loaded += kPageSize;
            refresh();
        });
        l->addWidget(m_loadMore);

        m_statusLabel = new QLabel(q);
        m_statusLabel->setObjectName(QStringLiteral("historyStatus"));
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

    void updateViewModeButton() {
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
        refresh();
    }

    void computeLanes() {
        QVector<QString> lanes;
        m_maxLanes = 1;
        for (Commit &c : m_commits) {
            int idx = lanes.indexOf(c.hash);
            bool starts = false;
            if (idx < 0) {
                idx = lanes.indexOf(QString());
                if (idx < 0) {
                    lanes.append(c.hash);
                    idx = lanes.size() - 1;
                } else {
                    lanes[idx] = c.hash;
                }
                starts = true;
            }
            c.lane = idx;
            c.startsAtNode = starts;
            c.topLanes.clear();
            for (int i = 0; i < lanes.size(); ++i)
                if (!lanes.at(i).isEmpty()) c.topLanes.append(i);
            lanes[idx] = QString();
            c.parentTargets.clear();
            for (int pi = 0; pi < c.parents.size(); ++pi) {
                const QString &p = c.parents.at(pi);
                if (p.isEmpty()) continue;
                int target = lanes.indexOf(p);
                if (target < 0) {
                    if (pi == 0) {
                        lanes[idx] = p;
                        target = idx;
                    } else {
                        int slot = -1;
                        for (int s = 0; s < lanes.size(); ++s) {
                            if (lanes.at(s).isEmpty() && s != idx) {
                                slot = s;
                                break;
                            }
                        }
                        if (slot < 0) {
                            lanes.append(p);
                            slot = lanes.size() - 1;
                        } else {
                            lanes[slot] = p;
                        }
                        target = slot;
                    }
                }
                c.parentTargets.append(target);
            }
            while (!lanes.isEmpty() && lanes.last().isEmpty()) lanes.removeLast();
            c.bottomLanes.clear();
            for (int i = 0; i < lanes.size(); ++i)
                if (!lanes.at(i).isEmpty()) c.bottomLanes.append(i);
            c.laneCount = qMax(lanes.size(), idx + 1);
            m_maxLanes = qMax(m_maxLanes, c.laneCount);
        }
    }

    void parseCommits(const QString &logOutput) {
        m_commits.clear();
        const QChar recordSep(0x1e);
        const QChar fieldSep(0x1f);
        const QStringList records = logOutput.split(recordSep, Qt::SkipEmptyParts);
        for (const QString &rawRecord : records) {
            QString rec = rawRecord;
            while (rec.startsWith(QLatin1Char('\n')) || rec.startsWith(QLatin1Char('\r'))) rec.remove(0, 1);
            while (rec.endsWith(QLatin1Char('\n')) || rec.endsWith(QLatin1Char('\r'))) rec.chop(1);
            if (rec.isEmpty()) continue;
            const QStringList f = rec.split(fieldSep);
            if (f.size() < 7) continue;
            Commit c;
            c.hash = f.at(0).trimmed();
            if (c.hash.isEmpty()) continue;
            const QStringList parentList = f.at(1).trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
            c.parents = parentList;
            c.shortHash = f.at(2).trimmed();
            c.author = f.at(3).trimmed();
            c.date = f.at(4).trimmed();
            c.subject = f.at(5).trimmed();
            c.refsRaw = f.at(6).trimmed();
            c.isHead = c.refsRaw.contains(QStringLiteral("HEAD"));
            m_commits.append(c);
        }
        computeLanes();
    }

    int visibleCommitRows(QTreeWidgetItem *item) const {
        if (!item) return 0;
        int rows = 1;
        if (item->isExpanded()) {
            for (int i = 0; i < item->childCount(); ++i)
                rows += visibleChildRows(item->child(i));
        }
        return rows;
    }

    int visibleChildRows(QTreeWidgetItem *item) const {
        if (!item) return 0;
        int rows = 1;
        if (item->isExpanded()) {
            for (int i = 0; i < item->childCount(); ++i)
                rows += visibleChildRows(item->child(i));
        }
        return rows;
    }

    void updateItemChevron(QTreeWidgetItem *item) {
        if (!item) return;
        QWidget *row = m_tree->itemWidget(item, 0);
        if (!row) return;
        if (auto *b = row->findChild<QToolButton *>(QStringLiteral("historyChevron")))
            b->setIcon(iconFor(item->isExpanded() ? QStringLiteral("chevron-down")
                                                   : QStringLiteral("chevron-right")));
        if (auto *icon = row->findChild<QLabel *>(QStringLiteral("historyFolderIcon")))
            icon->setPixmap(FileIcons::folderIcon(item->isExpanded()).pixmap(15, 15));
    }

    void selectRow(TreeRowWidget *row, QTreeWidgetItem *item) {
        if (m_selectedRow && m_selectedRow != row) m_selectedRow->setSelected(false);
        m_selectedRow = row;
        if (row) row->setSelected(true);
        if (item) m_tree->setCurrentItem(item);
    }

    QToolButton *makeRowAction(QWidget *parent, const QString &iconName, const QString &tip,
                               std::function<void()> fn) {
        auto *b = new QToolButton(parent);
        b->setObjectName(QStringLiteral("historyRowAction"));
        b->setIcon(iconFor(iconName));
        b->setIconSize(QSize(12, 12));
        b->setToolTip(tip);
        b->setAutoRaise(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setFixedSize(20, 20);
        b->setFocusPolicy(Qt::NoFocus);
        if (fn) QObject::connect(b, &QToolButton::clicked, q, [fn] { fn(); });
        return b;
    }

    TreeRowWidget *makeCommitRow(int index, QTreeWidgetItem *item) {
        const Commit &c = m_commits.at(index);
        auto *row = new TreeRowWidget(kCommitRowHeight, m_tree);
        auto *hl = new QHBoxLayout(row);
        hl->setContentsMargins(4, 0, 6, 0);
        hl->setSpacing(4);

        auto *chev = new QToolButton(row);
        chev->setObjectName(QStringLiteral("historyChevron"));
        chev->setIcon(iconFor(QStringLiteral("chevron-right")));
        chev->setIconSize(QSize(12, 12));
        chev->setAutoRaise(true);
        chev->setCursor(Qt::PointingHandCursor);
        chev->setFixedSize(16, 20);
        chev->setFocusPolicy(Qt::NoFocus);
        chev->setToolTip(QStringLiteral("View Changes"));
        QObject::connect(chev, &QToolButton::clicked, q, [item] {
            item->setExpanded(!item->isExpanded());
        });
        hl->addWidget(chev);

        auto *graph = new GraphCanvas(row);
        GraphData gd;
        gd.nodeLane = c.lane;
        gd.topLanes = c.topLanes;
        gd.bottomLanes = c.bottomLanes;
        gd.parentTargets = c.parentTargets;
        gd.startsAtNode = c.startsAtNode;
        gd.isHead = c.isHead;
        gd.laneCount = c.laneCount;
        graph->data = gd;
        const int graphWidth = qMax(28, m_maxLanes * kLaneWidth + kLaneStart + 8);
        graph->setFixedSize(graphWidth, kCommitRowHeight);
        hl->addWidget(graph);

        auto *textCol = new QVBoxLayout;
        textCol->setContentsMargins(0, 4, 0, 4);
        textCol->setSpacing(1);
        auto *topRow = new QHBoxLayout;
        topRow->setContentsMargins(0, 0, 0, 0);
        topRow->setSpacing(4);

        auto *subject = new ElidedLabel(row);
        subject->setObjectName(QStringLiteral("historySubject"));
        subject->setText(c.subject);
        subject->setToolTip(c.subject + QLatin1Char('\n') + c.author + QStringLiteral(" \u2022 ")
                            + c.date + QLatin1Char('\n') + c.shortHash);
        subject->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        subject->setMinimumWidth(30);
        subject->elideMode = Qt::ElideRight;
        subject->color = ThemeManager::instance().color(ThemeKeys::text);
        QFont sf = subject->font();
        sf.setPixelSize(12);
        sf.setBold(true);
        subject->setFont(sf);
        subject->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        topRow->addWidget(subject, 1);

        const QList<RefBadge> badges = parseRefBadges(c.refsRaw);

        const QString hash = c.hash;
        const QString parent = c.parents.isEmpty() ? QString() : c.parents.first();
        topRow->addWidget(makeRowAction(row, QStringLiteral("diff"), QStringLiteral("View Changes"),
                                        [item] { item->setExpanded(!item->isExpanded()); }));
        topRow->addWidget(makeRowAction(row, QStringLiteral("git-branch"), QStringLiteral("Checkout Commit (Detached)"),
                                        [this, hash] { checkoutCommit(hash); }));
        auto *more = makeRowAction(row, QStringLiteral("more"), QStringLiteral("More Actions..."), {});
        auto *menu = new QMenu(more);
        QObject::connect(menu, &QMenu::aboutToShow, q, [this, menu, hash, parent] {
            menu->clear();
            auto add = [this, menu](const QString &text, std::function<void()> fn) {
                QAction *a = menu->addAction(text);
                QObject::connect(a, &QAction::triggered, q, [fn] { fn(); });
                return a;
            };
            add(QStringLiteral("Checkout Commit (Detached)"), [this, hash] { checkoutCommit(hash); });
            add(QStringLiteral("Create Branch..."), [this, hash] { createBranchFrom(hash); });
            add(QStringLiteral("Create Tag..."), [this, hash] { createTagAt(hash); });
            add(QStringLiteral("Cherry-Pick Commit"), [this, hash] { cherryPick(hash); });
            menu->addSeparator();
            add(QStringLiteral("Copy Commit ID"), [hash] { QApplication::clipboard()->setText(hash); });
            add(QStringLiteral("Copy Commit Message"), [this, hash] { copyCommitMessage(hash); });
            menu->addSeparator();
            add(QStringLiteral("Refresh"), [this] { refresh(); });
        });
        more->setMenu(menu);
        more->setPopupMode(QToolButton::InstantPopup);
        topRow->addWidget(more);
        textCol->addLayout(topRow);

        auto *bottomRow = new QHBoxLayout;
        bottomRow->setContentsMargins(0, 0, 0, 0);
        bottomRow->setSpacing(4);
        auto *meta = new ElidedLabel(row);
        meta->setObjectName(QStringLiteral("historyMeta"));
        meta->setText(c.shortHash + QStringLiteral(" \u2022 ") + c.author + QStringLiteral(" \u2022 ") + c.date);
        meta->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        meta->setMinimumWidth(20);
        meta->elideMode = Qt::ElideRight;
        meta->color = ThemeManager::instance().color(ThemeKeys::secondaryText);
        QFont mf = meta->font();
        mf.setPixelSize(10);
        meta->setFont(mf);
        meta->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        bottomRow->addWidget(meta, 1);
        for (const RefBadge &b : badges) {
            auto *badge = new QLabel(b.text, row);
            badge->setToolTip(b.tip);
            badge->setStyleSheet(QStringLiteral("background: %1; color: %2; border-radius: 7px; padding: 0 5px; font-size: 9px; font-weight: 600;")
                                     .arg(b.bg.name(), b.fg.name()));
            badge->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
            badge->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            bottomRow->addWidget(badge);
        }
        textCol->addLayout(bottomRow);
        hl->addLayout(textCol, 1);

        row->onClick = [this, row, item] { selectRow(row, item); };
        row->onDoubleClick = [item] { item->setExpanded(!item->isExpanded()); };
        row->onContext = [this, row, item, index](const QPoint &globalPos) {
            selectRow(row, item);
            showCommitMenu(index, globalPos);
        };
        return row;
    }

    void addCommitItem(int index) {
        const Commit &c = m_commits.at(index);
        auto *item = new QTreeWidgetItem(m_tree);
        item->setData(0, HRoleKind, 0);
        item->setData(0, HRoleCommitIndex, index);
        item->setData(0, HRoleCommitHash, c.hash);
        item->setSizeHint(0, QSize(0, kCommitRowHeight));
        auto *row = makeCommitRow(index, item);
        m_tree->setItemWidget(item, 0, row);
        m_commits[index].item = item;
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

    void sortNode(FolderNode *node, const QVector<HistoryFile> &files) {
        std::sort(node->children.begin(), node->children.end(),
                  [](FolderNode *a, FolderNode *b) {
                      return QString::localeAwareCompare(a->name, b->name) < 0;
                  });
        std::sort(node->fileIndices.begin(), node->fileIndices.end(),
                  [&files](int a, int b) {
                      const QString na = QFileInfo(files.at(a).path).fileName();
                      const QString nb = QFileInfo(files.at(b).path).fileName();
                      const int cmp = QString::localeAwareCompare(na, nb);
                      if (cmp != 0) return cmp < 0;
                      return QString::localeAwareCompare(files.at(a).path, files.at(b).path) < 0;
                  });
        for (FolderNode *c : node->children) sortNode(c, files);
    }

    void freeNode(FolderNode *node) {
        for (FolderNode *c : node->children) freeNode(c);
        delete node;
    }

    TreeRowWidget *makeFileRow(QTreeWidgetItem *item, const HistoryFile &file, int depth,
                               bool showPath, const QString &commitHash, const QString &parentHash) {
        auto *row = new TreeRowWidget(kFileRowHeight, m_tree);
        auto *hl = new QHBoxLayout(row);
        hl->setContentsMargins(8 + depth * 14, 0, 6, 0);
        hl->setSpacing(5);
        auto *icon = new QLabel(row);
        icon->setObjectName(QStringLiteral("historyFileIcon"));
        icon->setPixmap(FileIcons::iconForFile(QFileInfo(file.path).fileName()).pixmap(15, 15));
        icon->setFixedSize(15, 15);
        icon->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(icon);
        auto *name = new ElidedLabel(row);
        name->setObjectName(QStringLiteral("historyFileName"));
        name->setText(QFileInfo(file.path).fileName());
        name->setToolTip(file.path);
        name->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        name->setMinimumWidth(20);
        name->elideMode = Qt::ElideMiddle;
        name->color = ThemeManager::instance().color(ThemeKeys::treeForeground);
        name->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(name);
        if (showPath) {
            const QString dir = QFileInfo(file.path).path();
            auto *dirLabel = new ElidedLabel(row);
            dirLabel->setObjectName(QStringLiteral("historyFilePath"));
            dirLabel->setText(dir == QStringLiteral(".") ? QString() : dir);
            dirLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
            dirLabel->setMinimumWidth(0);
            dirLabel->elideMode = Qt::ElideLeft;
            dirLabel->color = ThemeManager::instance().color(ThemeKeys::secondaryText);
            dirLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            hl->addWidget(dirLabel, 1);
        } else {
            hl->addStretch(1);
        }
        const QString letter = file.status.left(1).toUpper();
        auto *badge = new QLabel(letter.isEmpty() ? QStringLiteral("\u00b7") : letter, row);
        badge->setFixedWidth(16);
        badge->setAlignment(Qt::AlignCenter);
        QFont bf = badge->font();
        bf.setBold(true);
        bf.setPixelSize(10);
        badge->setFont(bf);
        badge->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(statusColor(file.status).name()));
        badge->setToolTip(statusWord(file.status));
        badge->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(badge);
        const QString rel = file.path;
        const QString abs = QDir::cleanPath(gitDir() + QLatin1Char('/') + rel);
        row->onClick = [this, row, item, commitHash, parentHash, rel] {
            selectRow(row, item);
            emit q->commitDiffRequested(commitHash, parentHash, rel);
        };
        row->onDoubleClick = [this, row, item, commitHash, parentHash, rel] {
            selectRow(row, item);
            emit q->commitDiffRequested(commitHash, parentHash, rel);
        };
        row->onContext = [this, row, item, commitHash, parentHash, rel, abs](const QPoint &globalPos) {
            selectRow(row, item);
            QMenu menu(q);
            auto add = [this, &menu](const QString &text, std::function<void()> fn) {
                QAction *a = menu.addAction(text);
                QObject::connect(a, &QAction::triggered, q, [fn] { fn(); });
                return a;
            };
            add(QStringLiteral("Open Changes"), [this, commitHash, parentHash, rel] {
                emit q->commitDiffRequested(commitHash, parentHash, rel);
            });
            add(QStringLiteral("Copy Path"), [abs] { QApplication::clipboard()->setText(abs); });
            add(QStringLiteral("Copy Relative Path"), [rel] { QApplication::clipboard()->setText(rel); });
            menu.exec(globalPos);
        };
        return row;
    }

    TreeRowWidget *makeFolderRow(QTreeWidgetItem *item, const QString &name, int depth) {
        auto *row = new TreeRowWidget(kFileRowHeight, m_tree);
        auto *hl = new QHBoxLayout(row);
        hl->setContentsMargins(8 + depth * 14, 0, 6, 0);
        hl->setSpacing(4);
        auto *chev = new QToolButton(row);
        chev->setObjectName(QStringLiteral("historyChevron"));
        chev->setIcon(iconFor(item->isExpanded() ? QStringLiteral("chevron-down")
                                                 : QStringLiteral("chevron-right")));
        chev->setIconSize(QSize(11, 11));
        chev->setAutoRaise(true);
        chev->setFixedSize(15, 18);
        chev->setFocusPolicy(Qt::NoFocus);
        QObject::connect(chev, &QToolButton::clicked, q, [item] {
            item->setExpanded(!item->isExpanded());
        });
        hl->addWidget(chev);
        auto *icon = new QLabel(row);
        icon->setObjectName(QStringLiteral("historyFolderIcon"));
        icon->setPixmap(FileIcons::folderIcon(item->isExpanded()).pixmap(15, 15));
        icon->setFixedSize(15, 15);
        icon->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(icon);
        auto *label = new ElidedLabel(row);
        label->setObjectName(QStringLiteral("historyFolderName"));
        label->setText(name);
        label->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        label->setMinimumWidth(20);
        label->elideMode = Qt::ElideMiddle;
        label->color = ThemeManager::instance().color(ThemeKeys::treeForeground);
        label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hl->addWidget(label, 1);
        row->onClick = [this, row, item] { selectRow(row, item); };
        row->onDoubleClick = [item] { item->setExpanded(!item->isExpanded()); };
        row->onContext = [this, row, item](const QPoint &) { selectRow(row, item); };
        return row;
    }

    void addFileItem(QTreeWidgetItem *parent, const HistoryFile &file, int depth, bool showPath,
                     const QString &commitHash, const QString &parentHash) {
        auto *item = new QTreeWidgetItem(parent);
        item->setData(0, HRoleKind, 1);
        item->setData(0, HRoleCommitHash, commitHash);
        item->setData(0, HRoleParentHash, parentHash);
        item->setData(0, HRoleRelPath, file.path);
        item->setData(0, HRoleOldRelPath, file.oldPath);
        item->setData(0, HRoleStatus, file.status);
        item->setSizeHint(0, QSize(0, kFileRowHeight));
        auto *row = makeFileRow(item, file, depth, showPath, commitHash, parentHash);
        m_tree->setItemWidget(item, 0, row);
    }

    void loadChanges(int index) {
        if (index < 0 || index >= m_commits.size()) return;
        Commit &c = m_commits[index];
        if (c.changesLoaded || !c.item) return;
        c.changesLoaded = true;
        QString out;
        QStringList args;
        const QString parent = c.parents.isEmpty() ? QString() : c.parents.first();
        if (!parent.isEmpty()) {
            args = {QStringLiteral("diff"), QStringLiteral("--name-status"), QStringLiteral("-M"),
                    QStringLiteral("--find-renames"), parent, c.hash};
        } else {
            args = {QStringLiteral("diff-tree"), QStringLiteral("--root"), QStringLiteral("--no-commit-id"),
                    QStringLiteral("--name-status"), QStringLiteral("-r"), QStringLiteral("-M"), c.hash};
        }
        runGit(args, &out, 30000);
        QVector<HistoryFile> files;
        for (const QString &rawLine : out.split(QLatin1Char('\n'))) {
            const QString line = rawLine.trimmed();
            if (line.isEmpty()) continue;
            const QStringList fields = line.split(QLatin1Char('\t'));
            if (fields.size() < 2) continue;
            HistoryFile f;
            f.status = fields.at(0).trimmed();
            if ((f.status.startsWith(QLatin1Char('R')) || f.status.startsWith(QLatin1Char('C')))
                && fields.size() >= 3) {
                f.oldPath = fields.at(1).trimmed();
                f.path = fields.at(2).trimmed();
            } else {
                f.path = fields.at(1).trimmed();
            }
            if (f.path.isEmpty()) continue;
            files.append(f);
        }
        QTreeWidgetItem *commitItem = c.item;
        while (commitItem->childCount() > 0) delete commitItem->takeChild(0);
        if (files.isEmpty()) {
            auto *item = new QTreeWidgetItem(commitItem);
            item->setData(0, HRoleKind, 3);
            item->setSizeHint(0, QSize(0, kFileRowHeight));
            auto *row = new TreeRowWidget(kFileRowHeight, m_tree);
            auto *hl = new QHBoxLayout(row);
            hl->setContentsMargins(28, 0, 6, 0);
            auto *label = new QLabel(QStringLiteral("No changed files"), row);
            label->setObjectName(QStringLiteral("historyMeta"));
            label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            hl->addWidget(label);
            hl->addStretch(1);
            m_tree->setItemWidget(item, 0, row);
            updateItemChevron(commitItem);
            return;
        }
        if (m_viewMode == QStringLiteral("list")) {
            for (const HistoryFile &f : files)
                addFileItem(commitItem, f, 0, true, c.hash, parent);
            updateItemChevron(commitItem);
            return;
        }
        FolderNode *root = new FolderNode;
        for (int i = 0; i < files.size(); ++i) {
            const QStringList parts = files.at(i).path.split(QLatin1Char('/'));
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
            node->fileIndices.append(i);
        }
        compressNode(root);
        sortNode(root, files);
        QSignalBlocker blocker(m_tree);
        std::function<void(FolderNode *, QTreeWidgetItem *, int)> addNode =
            [&](FolderNode *node, QTreeWidgetItem *parentItem, int depth) {
                for (FolderNode *folder : node->children) {
                    auto *folderItem = new QTreeWidgetItem(parentItem);
                    folderItem->setData(0, HRoleKind, 2);
                    folderItem->setData(0, HRoleRelPath, folder->relPath);
                    folderItem->setSizeHint(0, QSize(0, kFileRowHeight));
                    folderItem->setExpanded(true);
                    auto *row = makeFolderRow(folderItem, folder->name, depth);
                    m_tree->setItemWidget(folderItem, 0, row);
                    addNode(folder, folderItem, depth + 1);
                }
                for (int fi : node->fileIndices)
                    addFileItem(parentItem, files.at(fi), depth, false, c.hash, parent);
            };
        addNode(root, commitItem, 0);
        freeNode(root);
        updateItemChevron(commitItem);
    }

    void showCommitMenu(int index, const QPoint &globalPos) {
        if (index < 0 || index >= m_commits.size()) return;
        const Commit c = m_commits.at(index);
        QMenu menu(q);
        auto add = [this, &menu](const QString &iconName, const QString &text, std::function<void()> fn) {
            QAction *a = menu.addAction(iconName.isEmpty() ? QIcon() : iconFor(iconName), text);
            QObject::connect(a, &QAction::triggered, q, [fn] { fn(); });
            return a;
        };
        add(QStringLiteral("diff"), QStringLiteral("View Changes"), [c] {
            if (c.item) c.item->setExpanded(!c.item->isExpanded());
        });
        menu.addSeparator();
        add(QStringLiteral("git-branch"), QStringLiteral("Checkout Commit (Detached)"),
            [this, hash = c.hash] { checkoutCommit(hash); });
        add(QStringLiteral("git-branch"), QStringLiteral("Create Branch..."),
            [this, hash = c.hash] { createBranchFrom(hash); });
        add(QStringLiteral("file-plus"), QStringLiteral("Create Tag..."),
            [this, hash = c.hash] { createTagAt(hash); });
        add(QStringLiteral("history"), QStringLiteral("Cherry-Pick Commit"),
            [this, hash = c.hash] { cherryPick(hash); });
        menu.addSeparator();
        add(QStringLiteral("copy"), QStringLiteral("Copy Commit ID"),
            [hash = c.hash] { QApplication::clipboard()->setText(hash); });
        add(QStringLiteral("copy"), QStringLiteral("Copy Commit Message"),
            [this, hash = c.hash] { copyCommitMessage(hash); });
        menu.addSeparator();
        add(QStringLiteral("refresh"), QStringLiteral("Refresh"), [this] { refresh(); });
        menu.exec(globalPos);
    }

    void showContextMenu(const QPoint &pos) {
        QTreeWidgetItem *item = m_tree->itemAt(pos);
        if (!item) return;
        m_tree->setCurrentItem(item);
        const QPoint globalPos = m_tree->viewport()->mapToGlobal(pos);
        const int kind = item->data(0, HRoleKind).toInt();
        if (kind == 0) {
            showCommitMenu(item->data(0, HRoleCommitIndex).toInt(), globalPos);
        } else if (kind == 1) {
            const QString commitHash = item->data(0, HRoleCommitHash).toString();
            const QString parentHash = item->data(0, HRoleParentHash).toString();
            const QString rel = item->data(0, HRoleRelPath).toString();
            const QString abs = QDir::cleanPath(gitDir() + QLatin1Char('/') + rel);
            QMenu menu(q);
            auto add = [this, &menu](const QString &text, std::function<void()> fn) {
                QAction *a = menu.addAction(text);
                QObject::connect(a, &QAction::triggered, q, [fn] { fn(); });
                return a;
            };
            add(QStringLiteral("Open Changes"), [this, commitHash, parentHash, rel] {
                emit q->commitDiffRequested(commitHash, parentHash, rel);
            });
            add(QStringLiteral("Copy Path"), [abs] { QApplication::clipboard()->setText(abs); });
            add(QStringLiteral("Copy Relative Path"), [rel] { QApplication::clipboard()->setText(rel); });
            menu.exec(globalPos);
        }
    }

    void copyCommitMessage(const QString &hash) {
        QString out;
        if (runGit({QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%B"), hash}, &out))
            QApplication::clipboard()->setText(out.trimmed());
    }

    bool runAction(const QStringList &args, const QString &label) {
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

    void checkoutCommit(const QString &hash) {
        runAction({QStringLiteral("checkout"), QStringLiteral("--detach"), hash},
                  QStringLiteral("Checkout commit"));
    }

    void createBranchFrom(const QString &hash) {
        bool ok = false;
        const QString name = QInputDialog::getText(q, QStringLiteral("Create Branch"),
                                                   QStringLiteral("Branch name:"), QLineEdit::Normal,
                                                   QString(), &ok).trimmed();
        if (!ok || name.isEmpty()) return;
        runAction({QStringLiteral("checkout"), QStringLiteral("-b"), name, hash},
                  QStringLiteral("Create branch"));
    }

    void createTagAt(const QString &hash) {
        bool ok = false;
        const QString name = QInputDialog::getText(q, QStringLiteral("Create Tag"),
                                                   QStringLiteral("Tag name:"), QLineEdit::Normal,
                                                   QString(), &ok).trimmed();
        if (!ok || name.isEmpty()) return;
        runAction({QStringLiteral("tag"), name, hash}, QStringLiteral("Create tag"));
    }

    void cherryPick(const QString &hash) {
        runAction({QStringLiteral("cherry-pick"), hash}, QStringLiteral("Cherry-pick"));
    }

    void fetchAll() {
        runAction({QStringLiteral("fetch"), QStringLiteral("--all")}, QStringLiteral("Fetch"));
    }

    void pull() {
        runAction({QStringLiteral("pull")}, QStringLiteral("Pull"));
    }

    void push() {
        runAction({QStringLiteral("push")}, QStringLiteral("Push"));
    }

    void refresh() {
        if (m_root.isEmpty()) {
            m_commits.clear();
            m_tree->clear();
            m_tree->hide();
            m_emptyLabel->setText(QStringLiteral("Open a folder to view Git history."));
            m_emptyLabel->show();
            m_loadMore->hide();
            m_branchLabel->setText(QStringLiteral("\u2014"));
            setStatus(QString());
            return;
        }
        if (!resolveRoot()) {
            m_commits.clear();
            m_tree->clear();
            m_tree->hide();
            m_emptyLabel->setText(QStringLiteral("The folder currently open doesn't have a Git repository."));
            m_emptyLabel->show();
            m_loadMore->hide();
            m_branchLabel->setText(QStringLiteral("\u2014"));
            setStatus(QString());
            return;
        }
        QSet<QString> expanded;
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
            QTreeWidgetItem *it = m_tree->topLevelItem(i);
            if (it->isExpanded()) expanded.insert(it->data(0, HRoleCommitHash).toString());
        }
        m_emptyLabel->hide();
        m_tree->show();
        QString branch;
        if (runGit({QStringLiteral("rev-parse"), QStringLiteral("--abbrev-ref"), QStringLiteral("HEAD")}, &branch)
            && !branch.trimmed().isEmpty())
            m_branchLabel->setText(branch.trimmed());
        else
            m_branchLabel->setText(QStringLiteral("HEAD"));
        QString countOut;
        if (runGit({QStringLiteral("rev-list"), QStringLiteral("--exclude=refs/stash"),
                    QStringLiteral("--all"), QStringLiteral("--count")}, &countOut))
            m_total = countOut.trimmed().toInt();
        else
            m_total = 0;
        m_loaded = qMax(kPageSize, m_loaded);
        if (m_loaded > m_total && m_total > 0) m_loaded = m_total;
        QString logOut;
        const bool ok = runGit({QStringLiteral("log"), QStringLiteral("--exclude=refs/stash"),
                                QStringLiteral("--all"), QStringLiteral("--topo-order"),
                                QStringLiteral("--date=short"),
                                QStringLiteral("--pretty=format:%H%x1f%P%x1f%h%x1f%an%x1f%ad%x1f%s%x1f%D%x1e"),
                                QStringLiteral("-n"), QString::number(m_loaded)}, &logOut, 30000);
        if (!ok) {
            m_commits.clear();
            m_tree->clear();
            m_emptyLabel->setText(logOut.trimmed().isEmpty() ? QStringLiteral("No commit history.") : logOut);
            m_emptyLabel->show();
            m_tree->hide();
            m_loadMore->hide();
            setStatus(QString());
            return;
        }
        parseCommits(logOut);
        if (m_commits.isEmpty()) {
            m_tree->clear();
            m_tree->hide();
            m_emptyLabel->setText(QStringLiteral("No commit history yet."));
            m_emptyLabel->show();
            m_loadMore->hide();
            return;
        }
        m_tree->setUpdatesEnabled(false);
        m_selectedRow = nullptr;
        m_tree->clear();
        for (int i = 0; i < m_commits.size(); ++i) addCommitItem(i);
        m_tree->setUpdatesEnabled(true);
        updateViewModeButton();
        for (int i = 0; i < m_commits.size(); ++i) {
            if (expanded.contains(m_commits.at(i).hash) && m_commits.at(i).item) {
                m_commits[i].item->setExpanded(true);
                loadChanges(i);
            }
        }
        const bool more = m_total > m_commits.size();
        m_loadMore->setVisible(more);
        if (more) m_loadMore->setText(QStringLiteral("Load More... (%1 remaining)").arg(m_total - m_commits.size()));
        setStatus(QString());
    }
};

TimelinePanel::TimelinePanel(QWidget *parent) : QWidget(parent), d(new Impl(this)) {}

TimelinePanel::~TimelinePanel() = default;

void TimelinePanel::setRoot(const QString &path) {
    if (d->m_root == path) return;
    d->m_root = path;
    d->m_loaded = kPageSize;
    d->m_commits.clear();
    d->m_tree->clear();
}

void TimelinePanel::refresh() {
    d->refresh();
}

bool TimelinePanel::isTreeMode() const {
    return d->m_viewMode == QStringLiteral("tree");
}

QString TimelinePanel::graphLineHtml(const QString &line, bool mono) {
    const QString dot = mono ? QStringLiteral("#f2f2f2")
                             : ThemeManager::instance().color(ThemeKeys::accent).name();
    const QString wire = mono ? QStringLiteral("#8a8a8a")
                              : ThemeManager::instance().color(ThemeKeys::secondaryText).name();
    QString html;
    int i = 0;
    while (i < line.size()) {
        const QChar ch = line.at(i);
        if (ch == QLatin1Char('*')) {
            html += QStringLiteral("<span style='color:%1'>*</span>").arg(dot);
            ++i;
        } else if (ch == QLatin1Char('|') || ch == QLatin1Char('/') || ch == QLatin1Char('\\')) {
            html += QStringLiteral("<span style='color:%1'>%2</span>").arg(wire, QString(ch));
            ++i;
        } else if (ch == QLatin1Char(' ')) {
            html += QLatin1Char(' ');
            ++i;
        } else {
            html += line.mid(i).toHtmlEscaped();
            break;
        }
    }
    return html;
}

void TimelinePanel::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    refresh();
}
