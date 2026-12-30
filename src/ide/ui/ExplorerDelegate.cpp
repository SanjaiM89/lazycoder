#include "ide/ui/ExplorerDelegate.h"
#include "ide/ui/Theme.h"
#include "ide/ui/ThemeManager.h"
#include "ide/ui/GitStatus.h"
#include "ide/ui/Theme.h"
#include <QDir>
#include <QFileSystemModel>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QTreeView>

ExplorerDelegate::ExplorerDelegate(QTreeView *view) : QStyledItemDelegate(view), m_view(view) {}

void ExplorerDelegate::setGitStatus(const QMap<QString, QString> &files,
                                    const QSet<QString> &dirtyDirs) {
    m_gitFiles = files;
    m_gitDirs = dirtyDirs;
    if (m_view && m_view->viewport()) m_view->viewport()->update();
}

void ExplorerDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                             const QModelIndex &index) const {
    QStyleOptionViewItem opt(option);
    QString badge;
    QColor badgeColor;
    if (index.column() == 0 && (!m_gitFiles.isEmpty() || !m_gitDirs.isEmpty())) {
        const QString path = QDir::cleanPath(index.data(QFileSystemModel::FilePathRole).toString());
        if (!path.isEmpty()) {
            const QString code = m_gitFiles.value(path);
            if (!code.isEmpty()) {
                const QChar b = GitStatus::badgeFor(code);
                if (b.isNull()) {
                    // Ignored (.gitignore): dim the name, no badge.
                    opt.palette.setColor(QPalette::Text, ThemeManager::instance().color(ThemeKeys::disabledText));
                } else {
                    badge = QString(b);
                    badgeColor = GitStatus::badgeColor(code, isMonoTheme());
                }
            } else if (m_gitDirs.contains(path)) {
                // Folder with changes beneath: tinted name, no letter.
                opt.palette.setColor(QPalette::Text, isMonoTheme()
                    ? QColor(0xE8, 0xE8, 0xE8) : ThemeManager::instance().color(ThemeKeys::gitModified));
            }
        }
    }
    QStyledItemDelegate::paint(painter, opt, index);
    if (!m_view || index.column() != 0) return;
    if (!badge.isEmpty() && badgeColor.isValid()) {
        // Right-aligned status letter, VS Code style.
        QFont f = painter->font();
        f.setBold(true);
        f.setPointSize(qMax(8, f.pointSize() - 1));
        painter->save();
        painter->setFont(f);
        painter->setPen(badgeColor);
        const QRect r = opt.rect.adjusted(0, 0, -8, 0);
        painter->drawText(r, Qt::AlignRight | Qt::AlignVCenter, badge);
        painter->restore();
    }
    const QString target = m_view->property("dropHighlightPath").toString();
    if (target.isEmpty()) return;
    const QString path = index.data(QFileSystemModel::FilePathRole).toString();
    if (path.isEmpty() || QDir::cleanPath(path) != QDir::cleanPath(target)) return;
    // VS Code drop-zone: translucent accent fill + bright rounded border so the
    // hovered folder reads clearly as the move target while a drag is running.
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    const QRectF r = QRectF(option.rect).adjusted(2.0, 1.0, -2.0, -1.0);
    QPainterPath zone;
    zone.addRoundedRect(r, 4.0, 4.0);
    QColor drop = ThemeManager::instance().color(ThemeKeys::accent);
    drop.setAlpha(60);
    QColor dropBorder = ThemeManager::instance().color(ThemeKeys::accent);
    dropBorder.setAlpha(230);
    painter->fillPath(zone, desaturate(drop));
    painter->setPen(QPen(desaturate(dropBorder), 1.0));
    painter->drawPath(zone);
    painter->restore();
}

void ExplorerDelegate::updateEditorGeometry(QWidget *editor, const QStyleOptionViewItem &option,
                                            const QModelIndex &index) const {
    Q_UNUSED(index);
    QRect r = option.rect;
    // Expand to the visible width so long names are never hidden behind the
    // column edge; keep a small right margin.
    const int viewportWidth = m_view ? m_view->viewport()->width() : r.width();
    r.setWidth(qMax(r.width(), viewportWidth - r.x() - 8));
    editor->setGeometry(r);
}

void ExplorerDelegate::setEditorData(QWidget *editor, const QModelIndex &index) const {
    QStyledItemDelegate::setEditorData(editor, index);
    // Select the stem only (keep the extension), like VS Code rename.
    if (auto *edit = qobject_cast<QLineEdit *>(editor)) {
        const QString text = edit->text();
        const int dot = text.lastIndexOf(QLatin1Char('.'));
        if (dot > 0) edit->setSelection(0, dot);
    }
}
