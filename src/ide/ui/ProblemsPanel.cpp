#include "ide/ui/ProblemsPanel.h"

#include "core/theme.h"
#include "ide/ui/FileIcons.h"
#include "ide/ui/Icons.h"
#include "ide/ui/ThemeManager.h"

#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>

namespace {

constexpr int kRoleIsHeader = Qt::UserRole;
constexpr int kRoleDiagIndex = Qt::UserRole + 1;
constexpr int kRoleFilePath = Qt::UserRole + 2;
constexpr int kRoleDirLabel = Qt::UserRole + 3;
constexpr int kRoleErrCount = Qt::UserRole + 4;
constexpr int kRoleWarnCount = Qt::UserRole + 5;
constexpr int kRoleSeverity = Qt::UserRole + 6;
constexpr int kRoleMessage = Qt::UserRole + 7;
constexpr int kRoleSource = Qt::UserRole + 8;
constexpr int kRoleLocation = Qt::UserRole + 9;

class ProblemsDelegate : public QStyledItemDelegate {
public:
    explicit ProblemsDelegate(QObject *parent = nullptr) : QStyledItemDelegate(parent) {}

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    {
        return QSize(option.rect.width(), 24);
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        const ThemeManager &tm = ThemeManager::instance();
        const QRectF r = QRectF(option.rect);
        const bool isHeader = index.data(kRoleIsHeader).toBool();
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        const bool hovered = option.state.testFlag(QStyle::State_MouseOver);

        if (selected) {
            painter->fillRect(r, tm.color(ThemeKeys::treeSelected));
        } else if (hovered) {
            painter->fillRect(r, tm.color(ThemeKeys::treeHover));
        }

        const QFont baseFont = lazycoder::uiFont(11);
        qreal x = r.left() + 4;
        qreal rightEdge = r.right() - 10;

        if (isHeader) {
            const QString filePath = index.data(kRoleFilePath).toString();
            const QString fileName = QFileInfo(filePath).fileName();
            const QString dirLabel = index.data(kRoleDirLabel).toString();
            const int errCount = index.data(kRoleErrCount).toInt();
            const int warnCount = index.data(kRoleWarnCount).toInt();

            // Count badge pill (right aligned).
            const int total = errCount + warnCount;
            if (total > 0) {
                QFont badgeFont = lazycoder::uiFont(9.5, QFont::DemiBold);
                QFontMetrics bfm(badgeFont);
                const QString badgeText = QString::number(total);
                const qreal bw = qMax<qreal>(18.0, bfm.horizontalAdvance(badgeText) + 10.0);
                const QRectF badgeRect(rightEdge - bw, r.center().y() - 8.0, bw, 16.0);
                QColor badgeBg = errCount > 0 ? tm.color(ThemeKeys::error) : tm.color(ThemeKeys::warning);
                badgeBg.setAlpha(46);
                painter->setPen(Qt::NoPen);
                painter->setBrush(badgeBg);
                painter->drawRoundedRect(badgeRect, 8.0, 8.0);
                painter->setFont(badgeFont);
                painter->setPen(errCount > 0 ? tm.color(ThemeKeys::error) : tm.color(ThemeKeys::warning));
                painter->drawText(badgeRect, Qt::AlignCenter, badgeText);
                rightEdge = badgeRect.left() - 8.0;
            }

            // File icon.
            const QIcon icon = FileIcons::iconForFile(fileName);
            icon.paint(painter, QRect(int(x), int(r.center().y() - 7), 14, 14));
            x += 20;

            // Bold filename.
            QFont nameFont = lazycoder::uiFont(11, QFont::DemiBold);
            QFontMetrics nfm(nameFont);
            const qreal nameW = nfm.horizontalAdvance(fileName);
            painter->setFont(nameFont);
            painter->setPen(tm.color(ThemeKeys::text));
            painter->drawText(QRectF(x, r.top(), qMin(nameW + 2, qMax<qreal>(0, rightEdge - x)), r.height()),
                              Qt::AlignLeft | Qt::AlignVCenter, fileName);
            x += nameW + 8;

            // Muted relative folder path.
            if (!dirLabel.isEmpty() && x < rightEdge) {
                QFont pathFont = lazycoder::uiFont(10);
                QFontMetrics pfm(pathFont);
                const qreal avail = rightEdge - x;
                painter->setFont(pathFont);
                painter->setPen(tm.color(ThemeKeys::secondaryText));
                painter->drawText(QRectF(x, r.top(), avail, r.height()),
                                  Qt::AlignLeft | Qt::AlignVCenter,
                                  pfm.elidedText(dirLabel, Qt::ElideMiddle, int(avail)));
            }
        } else {
            const int sev = index.data(kRoleSeverity).toInt();
            const QString message = index.data(kRoleMessage).toString();
            const QString source = index.data(kRoleSource).toString();
            const QString loc = index.data(kRoleLocation).toString();

            // Severity icon (VS Code circles / triangle).
            const QRectF iconRect(x + 2, r.center().y() - 6.5, 13, 13);
            if (sev == 1) {
                const QColor red = tm.color(ThemeKeys::error);
                painter->setPen(QPen(red, 1.3));
                painter->setBrush(Qt::NoBrush);
                painter->drawEllipse(iconRect);
                const qreal d = 3.2;
                const QPointF c = iconRect.center();
                painter->drawLine(QPointF(c.x() - d, c.y() - d), QPointF(c.x() + d, c.y() + d));
                painter->drawLine(QPointF(c.x() + d, c.y() - d), QPointF(c.x() - d, c.y() + d));
            } else if (sev == 2) {
                const QColor amber = tm.color(ThemeKeys::warning);
                QPainterPath tri;
                tri.moveTo(iconRect.center().x(), iconRect.top() + 0.5);
                tri.lineTo(iconRect.right() - 0.5, iconRect.bottom() - 0.5);
                tri.lineTo(iconRect.left() + 0.5, iconRect.bottom() - 0.5);
                tri.closeSubpath();
                painter->setPen(QPen(amber, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter->setBrush(Qt::NoBrush);
                painter->drawPath(tri);
                painter->drawLine(QPointF(iconRect.center().x(), iconRect.top() + 4.5),
                                  QPointF(iconRect.center().x(), iconRect.bottom() - 4.0));
                painter->setBrush(amber);
                painter->drawEllipse(QPointF(iconRect.center().x(), iconRect.bottom() - 2.3), 0.7, 0.7);
            } else {
                const QColor blue = tm.color(ThemeKeys::information);
                painter->setPen(QPen(blue, 1.3));
                painter->setBrush(Qt::NoBrush);
                painter->drawEllipse(iconRect);
                painter->drawLine(QPointF(iconRect.center().x(), iconRect.center().y() - 0.8),
                                  QPointF(iconRect.center().x(), iconRect.bottom() - 2.6));
                painter->setBrush(blue);
                painter->drawEllipse(QPointF(iconRect.center().x(), iconRect.top() + 3.0), 0.7, 0.7);
            }
            x += 22;

            // Right-aligned [Ln, Col].
            if (!loc.isEmpty()) {
                QFont locFont = lazycoder::uiFont(10);
                QFontMetrics lfm(locFont);
                const qreal lw = lfm.horizontalAdvance(loc);
                painter->setFont(locFont);
                painter->setPen(tm.color(ThemeKeys::disabledText));
                painter->drawText(QRectF(rightEdge - lw, r.top(), lw, r.height()),
                                  Qt::AlignRight | Qt::AlignVCenter, loc);
                rightEdge -= lw + 10;
            }

            // Right-aligned muted source tag.
            QString srcText = source;
            qreal srcW = 0;
            if (!srcText.isEmpty() && rightEdge - x > 140) {
                QFont srcFont = lazycoder::uiFont(10);
                QFontMetrics sfm(srcFont);
                srcW = sfm.horizontalAdvance(srcText);
                if (srcW < (rightEdge - x) * 0.4) {
                    painter->setFont(srcFont);
                    painter->setPen(tm.color(ThemeKeys::secondaryText));
                    painter->drawText(QRectF(rightEdge - srcW, r.top(), srcW, r.height()),
                                      Qt::AlignRight | Qt::AlignVCenter, srcText);
                    rightEdge -= srcW + 10;
                }
            }

            // Primary message.
            const qreal avail = qMax<qreal>(40, rightEdge - x);
            painter->setFont(baseFont);
            painter->setPen(tm.color(ThemeKeys::text));
            QFontMetrics mfm(baseFont);
            painter->drawText(QRectF(x, r.top(), avail, r.height()),
                              Qt::AlignLeft | Qt::AlignVCenter,
                              mfm.elidedText(message, Qt::ElideRight, int(avail)));
        }

        painter->restore();
    }
};

} // namespace

ProblemsPanel::ProblemsPanel(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("problemsPanel"));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *toolbar = new QWidget(this);
    toolbar->setObjectName(QStringLiteral("problemsToolbar"));
    auto *hl = new QHBoxLayout(toolbar);
    hl->setContentsMargins(8, 4, 8, 4);
    hl->setSpacing(6);

    m_summary = new QLabel(QStringLiteral("No problems detected"), toolbar);
    m_summary->setObjectName(QStringLiteral("problemsSummary"));
    m_summary->setFont(lazycoder::uiFont(10, QFont::Medium));
    hl->addWidget(m_summary);

    hl->addStretch(1);

    m_filter = new QLineEdit(toolbar);
    m_filter->setObjectName(QStringLiteral("problemsFilter"));
    m_filter->setPlaceholderText(QStringLiteral("Filter problems…"));
    m_filter->setClearButtonEnabled(true);
    m_filter->setMaximumWidth(210);
    hl->addWidget(m_filter);

    m_fixBtn = new QToolButton(toolbar);
    m_fixBtn->setObjectName(QStringLiteral("problemsFixWithAgentButton"));
    m_fixBtn->setIcon(iconFor(QStringLiteral("sparkles")));
    m_fixBtn->setIconSize(QSize(13, 13));
    m_fixBtn->setText(QStringLiteral("Fix with Agent"));
    m_fixBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_fixBtn->setToolTip(QStringLiteral("Send all problems with full context to the AI chat to fix them"));
    m_fixBtn->setCursor(Qt::PointingHandCursor);
    m_fixBtn->setEnabled(false);
    hl->addWidget(m_fixBtn);

    auto *refreshBtn = new QToolButton(toolbar);
    refreshBtn->setObjectName(QStringLiteral("panelToolbarButton"));
    refreshBtn->setIcon(iconFor(QStringLiteral("refresh")));
    refreshBtn->setToolTip(QStringLiteral("Re-analyze active file"));
    refreshBtn->setCursor(Qt::PointingHandCursor);
    refreshBtn->setAutoRaise(true);
    hl->addWidget(refreshBtn);

    auto *clearBtn = new QToolButton(toolbar);
    clearBtn->setObjectName(QStringLiteral("panelToolbarButton"));
    clearBtn->setIcon(iconFor(QStringLiteral("trash")));
    clearBtn->setToolTip(QStringLiteral("Clear all problems"));
    clearBtn->setCursor(Qt::PointingHandCursor);
    clearBtn->setAutoRaise(true);
    hl->addWidget(clearBtn);

    root->addWidget(toolbar);

    m_tree = new QTreeWidget(this);
    m_tree->setObjectName(QStringLiteral("problemsTree"));
    m_tree->setHeaderHidden(true);
    m_tree->setFrameShape(QFrame::NoFrame);
    m_tree->setRootIsDecorated(true);
    m_tree->setIndentation(14);
    m_tree->setUniformRowHeights(true);
    m_tree->setAnimated(false);
    m_tree->setMouseTracking(true);
    m_tree->setItemDelegate(new ProblemsDelegate(m_tree));
    m_tree->setCursor(Qt::PointingHandCursor);
    m_tree->viewport()->setCursor(Qt::PointingHandCursor);
    root->addWidget(m_tree, 1);

    auto applyStyle = [this, toolbar] {
        const ThemeManager &t = ThemeManager::instance();
        toolbar->setStyleSheet(QStringLiteral(
            "QWidget#problemsToolbar { background:%1; border-bottom:1px solid %2; }")
            .arg(t.cssColor(ThemeKeys::sidebarBackground), t.cssColor(ThemeKeys::divider)));
        m_summary->setStyleSheet(QStringLiteral("color:%1; background:transparent;")
                                     .arg(t.cssColor(ThemeKeys::secondaryText)));
        QColor accentBg = t.color(ThemeKeys::accent);
        accentBg.setAlpha(38);
        const QString accentBgCss = QStringLiteral("rgba(%1,%2,%3,%4)")
                                        .arg(accentBg.red()).arg(accentBg.green())
                                        .arg(accentBg.blue()).arg(accentBg.alpha());
        m_fixBtn->setStyleSheet(QStringLiteral(
            "QToolButton#problemsFixWithAgentButton {"
            "  background:%1; color:%2; border:1px solid %3; border-radius:4px;"
            "  padding:3px 8px; font-size:11px; font-weight:500; }"
            "QToolButton#problemsFixWithAgentButton:hover:enabled { background:%4; color:%5; border-color:%4; }"
            "QToolButton#problemsFixWithAgentButton:disabled { background:transparent; color:%6; border-color:%7; }")
            .arg(accentBgCss,
                 t.cssColor(ThemeKeys::accent),
                 t.cssColor(ThemeKeys::accent),
                 t.cssColor(ThemeKeys::accent),
                 t.cssColor(ThemeKeys::buttonForeground),
                 t.cssColor(ThemeKeys::disabledText),
                 t.cssColor(ThemeKeys::divider)));
        m_tree->setStyleSheet(QStringLiteral(
            "QTreeWidget#problemsTree { background:%1; border:none; outline:0; padding:2px 0; }"
            "QTreeWidget#problemsTree::item { height:24px; border:none; }"
            "QTreeWidget#problemsTree::branch:hover { background:%2; }")
            .arg(t.cssColor(ThemeKeys::editorBackground),
                 t.cssColor(ThemeKeys::treeHover)));
    };
    applyStyle();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [applyStyle](const QString &) { applyStyle(); });

    auto openItem = [this](QTreeWidgetItem *it, int) {
        if (!it) return;
        if (it->data(0, kRoleIsHeader).toBool()) {
            it->setExpanded(!it->isExpanded());
            return;
        }
        const int i = it->data(0, kRoleDiagIndex).toInt();
        if (i >= 0 && i < m_items.size()) {
            const auto &d = m_items[i];
            emit openDiagnostic(d.file, d.line, d.column);
        }
    };
    connect(m_tree, &QTreeWidget::itemClicked, this, openItem);
    connect(m_tree, &QTreeWidget::itemActivated, this, openItem);
    connect(m_filter, &QLineEdit::textChanged, this, [this](const QString &) { rebuild(); });
    connect(m_fixBtn, &QToolButton::clicked, this, [this] {
        if (!m_items.isEmpty()) emit fixAllWithAgentRequested(m_items);
    });
    connect(refreshBtn, &QToolButton::clicked, this, &ProblemsPanel::reanalyzeRequested);
    connect(clearBtn, &QToolButton::clicked, this, &ProblemsPanel::clearAll);
}

void ProblemsPanel::setWorkspaceRoot(const QString &root)
{
    m_workspaceRoot = QDir::cleanPath(root);
    rebuild();
}

void ProblemsPanel::push(const Diagnostic &d)
{
    m_items.append(d);
    rebuild();
}

void ProblemsPanel::setFileDiagnostics(const QString &file, const QList<Diagnostic> &diags)
{
    for (int i = m_items.size() - 1; i >= 0; --i) {
        if (m_items[i].file == file) m_items.removeAt(i);
    }
    m_items.append(diags);
    rebuild();
}

void ProblemsPanel::clearFile(const QString &file)
{
    bool changed = false;
    for (int i = m_items.size() - 1; i >= 0; --i) {
        if (m_items[i].file == file) {
            m_items.removeAt(i);
            changed = true;
        }
    }
    if (changed) rebuild();
}

void ProblemsPanel::rebuild()
{
    std::stable_sort(m_items.begin(), m_items.end(), [](const Diagnostic &a, const Diagnostic &b) {
        if (a.file != b.file) return a.file < b.file;
        const int sa = a.severity.toInt();
        const int sb = b.severity.toInt();
        if (sa != sb) return sa < sb;
        if (a.line != b.line) return a.line < b.line;
        return a.column < b.column;
    });

    m_tree->clear();
    const QString needle = m_filter ? m_filter->text().trimmed().toLower() : QString();
    int errors = 0, warnings = 0, infos = 0;

    QString currentFile;
    QTreeWidgetItem *groupItem = nullptr;
    int groupErrors = 0;
    int groupWarnings = 0;

    auto flushGroup = [&] {
        if (!groupItem) return;
        groupItem->setData(0, kRoleErrCount, groupErrors);
        groupItem->setData(0, kRoleWarnCount, groupWarnings);
        groupItem->setExpanded(true);
        groupItem = nullptr;
        groupErrors = 0;
        groupWarnings = 0;
    };

    for (int i = 0; i < m_items.size(); ++i) {
        const auto &d = m_items[i];
        const int sev = d.severity.toInt();
        if (sev == 1) ++errors;
        else if (sev == 2) ++warnings;
        else ++infos;

        if (!needle.isEmpty()) {
            const QString hay = QStringLiteral("%1 %2 %3 %4:%5")
                                    .arg(d.message, d.file, d.source)
                                    .arg(d.line)
                                    .arg(d.column)
                                    .toLower();
            if (!hay.contains(needle)) continue;
        }

        if (d.file != currentFile) {
            flushGroup();
            currentFile = d.file;
            QString relDir = QFileInfo(d.file).path();
            if (!m_workspaceRoot.isEmpty()) {
                const QString rel = QDir(m_workspaceRoot).relativeFilePath(relDir);
                if (!rel.startsWith(QStringLiteral("..")))
                    relDir = (rel == QStringLiteral(".")) ? QString() : rel;
            }
            groupItem = new QTreeWidgetItem(m_tree);
            groupItem->setData(0, kRoleIsHeader, true);
            groupItem->setData(0, kRoleFilePath, d.file);
            groupItem->setData(0, kRoleDirLabel, relDir);
            groupItem->setToolTip(0, d.file);
        }

        if (sev == 1) ++groupErrors;
        else if (sev == 2) ++groupWarnings;

        auto *child = new QTreeWidgetItem(groupItem);
        child->setData(0, kRoleIsHeader, false);
        child->setData(0, kRoleDiagIndex, i);
        child->setData(0, kRoleSeverity, sev);
        child->setData(0, kRoleMessage, d.message);
        child->setData(0, kRoleSource, d.source);
        child->setData(0, kRoleLocation, QStringLiteral("[%1, %2]").arg(d.line).arg(d.column));
        child->setToolTip(0, QStringLiteral("%1:%2:%3\n%4")
                                 .arg(d.file)
                                 .arg(d.line)
                                 .arg(d.column)
                                 .arg(d.message));
    }
    flushGroup();

    if (m_fixBtn) m_fixBtn->setEnabled(!m_items.isEmpty());

    if (m_summary) {
        if (m_items.isEmpty()) {
            m_summary->setText(QStringLiteral("No problems detected"));
        } else {
            QStringList parts;
            if (errors > 0) parts << QStringLiteral("%1 error%2").arg(errors).arg(errors == 1 ? QString() : QStringLiteral("s"));
            if (warnings > 0) parts << QStringLiteral("%1 warning%2").arg(warnings).arg(warnings == 1 ? QString() : QStringLiteral("s"));
            if (infos > 0) parts << QStringLiteral("%1 info").arg(infos);
            m_summary->setText(parts.join(QStringLiteral(" · ")));
        }
    }
    emit countChanged(m_items.size());
}

void ProblemsPanel::clearAll()
{
    m_items.clear();
    m_tree->clear();
    if (m_fixBtn) m_fixBtn->setEnabled(false);
    if (m_summary) m_summary->setText(QStringLiteral("No problems detected"));
    emit countChanged(0);
}

bool ProblemsPanel::hasErrors(const QString &file) const
{
    for (const auto &d : m_items) {
        if (d.file == file && d.severity == QStringLiteral("1")) return true;
    }
    return false;
}

int ProblemsPanel::errorCount() const
{
    int n = 0;
    for (const auto &d : m_items)
        if (d.severity == QStringLiteral("1")) ++n;
    return n;
}

int ProblemsPanel::warningCount() const
{
    int n = 0;
    for (const auto &d : m_items)
        if (d.severity == QStringLiteral("2")) ++n;
    return n;
}
