#pragma once
#include <QMap>
#include <QSet>
#include <QStyledItemDelegate>

class QTreeView;
class QPainter;

// Explorer rename delegate: the stock editor is clipped to the (often narrow)
// tree column, hiding most of the filename. This editor spans the viewport
// width instead, and pre-selects the name stem (extension excluded),
// VS Code rename behavior.
class ExplorerDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    explicit ExplorerDelegate(QTreeView *view);
    void updateEditorGeometry(QWidget *editor, const QStyleOptionViewItem &option,
                              const QModelIndex &index) const override;
    void setEditorData(QWidget *editor, const QModelIndex &index) const override;
    // Absolute path -> porcelain XY code, plus dirty folder paths. Empty map
    // disables decorations (non-repos).
    void setGitStatus(const QMap<QString, QString> &files, const QSet<QString> &dirtyDirs);
    // Paints the drop-target highlight (translucent accent fill + rounded
    // border) on the row currently under a dragged explorer item. The target
    // path lives on the view as the "dropHighlightPath" dynamic property.
    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override;

private:
    QTreeView *m_view;
    QMap<QString, QString> m_gitFiles;
    QSet<QString> m_gitDirs;
};
