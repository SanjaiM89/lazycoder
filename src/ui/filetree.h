#pragma once

#include <QAbstractButton>
#include <QColor>
#include <QPainterPath>
#include <QString>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <QWidget>

#include <functional>
#include <memory>
#include <string>
#include <vector>

// ---------------------------------------------------------------- data

namespace lazycoder {

struct FileNode {
    enum class Type { File, Folder };
    Type type = Type::File;
    QString name;
    QString path;
    std::vector<FileNode> children;
    bool loaded = true;   // false => children are fetched lazily
    bool changed = false; // show the "changed file" dot
};

// A collapsible file/folder tree in the style of the sidebar file explorer.
// Uses std::function callbacks (no Q_OBJECT) so it stays header-only friendly
// and matches the rest of the sidebar's signal-free helpers.
class FileTree;

class FileTreeRow : public QAbstractButton {
public:
    FileTreeRow(const QString &name, bool isFolder, QWidget *parent = nullptr);

    void setOpen(bool open, bool animate);
    void setSelected(bool selected);
    void setChanged(bool changed);
    void setIconColor(const QColor &color);

    bool isFolder() const { return m_folder; }
    QString path() const { return m_path; }
    void setPath(const QString &p) { m_path = p; }

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    bool m_folder = false;
    bool m_selected = false;
    bool m_keyboardFocus = false;
    bool m_changed = false;
    qreal m_angle = 0;
    QString m_path;
    QColor m_iconColor;
    QVariantAnimation m_spin;
};

class FileTree : public QWidget {
public:
    explicit FileTree(QWidget *parent = nullptr);

    // Callbacks (set before populating).
    std::function<void(const QString &path)> onFileActivated;
    std::function<void(const QString &path)> onFolderToggled;
    // Called the first time a lazy folder is expanded; should populate
    // children via addFile/addFolder and then mark the folder loaded.
    std::function<void(const QString &path, FileTree *tree, FileTreeRow *row)> onFolderExpand;
    std::function<void(const QString &path, bool isDir, const QPoint &globalPos)> onContextMenu;

    // Build the tree. `nodes` is the top-level list.
    void setNodes(const std::vector<FileNode> &nodes, const QString &selected = QString());

    // Helpers for lazy population.
    FileTreeRow *addFile(FileTreeRow *parentRow, const QString &name, const QString &path);
    FileTreeRow *addFolder(FileTreeRow *parentRow, const QString &name, const QString &path,
                           bool lazy = false, bool changed = false);

    void clear();
    void select(const QString &path);
    QString selectedPath() const { return m_selected; }
    bool isEmpty() const { return m_rows.isEmpty(); }
    const QHash<QString, FileTreeRow *> &rows() const { return m_rows; }

    // Flat rebuild for search results.
    void setFlatEntries(const std::vector<FileNode> &entries);

private:
    void addNode(const FileNode &node, QWidget *container, int depth);
    FileTreeRow *findRow(const QString &path) const;
    QWidget *containerFor(FileTreeRow *row) const;

    QHash<QString, FileTreeRow *> m_rows;
    QHash<FileTreeRow *, QWidget *> m_containers;
    QString m_selected;
    QVBoxLayout *m_rootLayout = nullptr;
};
} // namespace lazycoder

