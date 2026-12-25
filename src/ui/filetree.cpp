#include "filetree.h"
#include "ui/glass_surfaces.h"

#include "ui/widgets.h"
#include <QFocusEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>

#include <utility>

namespace lazycoder {

// ---------------------------------------------------------------- icons (Lucide, 24x24 grid)

static QPainterPath chevronPath()
{
    QPainterPath p;
    p.moveTo(9, 18);
    p.lineTo(15, 12);
    p.lineTo(9, 6);
    return p;
}

static QPainterPath folderPath()
{
    QPainterPath p;
    p.moveTo(20, 20);
    p.quadTo(22, 20, 22, 18);
    p.lineTo(22, 8);
    p.quadTo(22, 6, 20, 6);
    p.lineTo(12.1, 6);
    p.quadTo(11, 6, 10.41, 5.1);
    p.lineTo(9.6, 3.9);
    p.quadTo(9, 3, 7.93, 3);
    p.lineTo(4, 3);
    p.quadTo(2, 3, 2, 5);
    p.lineTo(2, 18);
    p.quadTo(2, 20, 4, 20);
    p.closeSubpath();
    return p;
}

static QPainterPath filePath()
{
    QPainterPath p;
    p.moveTo(15, 2);
    p.lineTo(6, 2);
    p.quadTo(4, 2, 4, 4);
    p.lineTo(4, 20);
    p.quadTo(4, 22, 6, 22);
    p.lineTo(18, 22);
    p.quadTo(20, 22, 20, 20);
    p.lineTo(20, 7);
    p.closeSubpath();
    p.moveTo(14, 2);
    p.lineTo(14, 6);
    p.quadTo(14, 8, 16, 8);
    p.lineTo(20, 8);
    return p;
}

static void drawIcon(QPainter &painter, const QPainterPath &path,
                     const QPointF &topLeft, const QColor &color, qreal angle = 0)
{
    constexpr qreal size = 14;
    painter.save();
    painter.translate(topLeft + QPointF(size / 2, size / 2));
    painter.rotate(angle);
    painter.scale(size / 24, size / 24);
    painter.translate(-12, -12);
    painter.setPen(QPen(color, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(path);
    painter.restore();
}

// ---------------------------------------------------------------- row

FileTreeRow::FileTreeRow(const QString &name, bool isFolder, QWidget *parent)
    : QAbstractButton(parent), m_folder(isFolder)
{
    setText(name);
    setAccessibleName(name);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setFixedHeight(28);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    QFont f = font();
    f.setPixelSize(13);
    setFont(f);

    m_spin.setDuration(150);
    m_spin.setEasingCurve(QEasingCurve::InOutCubic);
    connect(&m_spin, &QVariantAnimation::valueChanged, this,
            [this](const QVariant &v) {
                m_angle = v.toReal();
                update();
            });
}

void FileTreeRow::setOpen(bool open, bool animate)
{
    const qreal target = open ? 90 : 0;
    m_spin.stop();
    if (animate) {
        m_spin.setStartValue(m_angle);
        m_spin.setEndValue(target);
        m_spin.start();
    } else {
        m_angle = target;
        update();
    }
}

void FileTreeRow::setSelected(bool selected)
{
    m_selected = selected;
    update();
}

void FileTreeRow::setChanged(bool changed)
{
    m_changed = changed;
    update();
}

void FileTreeRow::setIconColor(const QColor &color)
{
    m_iconColor = color;
    update();
}

QSize FileTreeRow::sizeHint() const
{
    const int icons = m_folder ? 36 : 18;
    return {20 + icons + fontMetrics().horizontalAdvance(text()), 28};
}

void FileTreeRow::paintEvent(QPaintEvent *)
{
    const auto &t = theme();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (isDown())
        p.translate(0, 1);

    const QRectF box = QRectF(rect()).adjusted(1, 1, -1, -1);
    QColor fill = Qt::transparent;
    if (m_selected)
        fill = t.bgActive;
    else if (underMouse())
        fill = t.bgHover;

    // macOS-style tree rows keep their normal theme palette until a custom
    // wallpaper is active; then selected/hover rows use the shared control wash.
    if (m_selected || underMouse()) {
      if (backdrop::surface(this, p, box, 8, backdrop::Level::Control)) fill = Qt::transparent;
    }
    p.setPen(m_keyboardFocus ? QPen(t.focusRing.isValid() ? t.focusRing : t.primary, 2) : QPen(Qt::NoPen));
    p.setBrush(fill);
    p.drawRoundedRect(box, 8, 8);

    qreal x = 10;
    const qreal iconY = (height() - 14) / 2.0;
    const QColor iconColor = m_iconColor.isValid() ? m_iconColor : t.textSecondary;
    if (m_folder) {
        drawIcon(p, chevronPath(), {x, iconY}, t.textPrimary, m_angle);
        x += 18;
        drawIcon(p, folderPath(), {x, iconY}, iconColor);
    } else {
        drawIcon(p, filePath(), {x, iconY}, iconColor);
    }
    x += 18;

    const QRectF textRect(x, 0, width() - x - 10, height());
    p.setPen(m_selected ? t.textPrimary : t.textSecondary);
    p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
               fontMetrics().elidedText(text(), Qt::ElideRight, int(textRect.width())));

    if (m_changed) {
        const qreal dotSize = 6;
        const qreal dx = width() - 8 - dotSize;
        const qreal dy = (height() - dotSize) / 2.0;
        p.setPen(Qt::NoPen);
        p.setBrush(t.accent);
        p.drawEllipse(QRectF(dx, dy, dotSize, dotSize));
    }
}

void FileTreeRow::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
        click();
    else
        QAbstractButton::keyPressEvent(event);
}

void FileTreeRow::focusInEvent(QFocusEvent *event)
{
    m_keyboardFocus = event->reason() == Qt::TabFocusReason
                      || event->reason() == Qt::BacktabFocusReason;
    QAbstractButton::focusInEvent(event);
}

void FileTreeRow::focusOutEvent(QFocusEvent *event)
{
    m_keyboardFocus = false;
    QAbstractButton::focusOutEvent(event);
}

// ---------------------------------------------------------------- tree

FileTree::FileTree(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 8, 0, 8);
    layout->setSpacing(0);
    m_rootLayout = layout;
}

void FileTree::clear()
{
    m_rows.clear();
    m_containers.clear();
    m_selected.clear();
    while (m_rootLayout->count() > 0) {
        QLayoutItem *item = m_rootLayout->takeAt(0);
        if (QWidget *w = item->widget()) w->deleteLater();
        delete item;
    }
}

void FileTree::setNodes(const std::vector<FileNode> &nodes, const QString &selected)
{
    clear();
    for (const FileNode &node : nodes)
        addNode(node, this, 0);
    select(selected);
}

void FileTree::addNode(const FileNode &node, QWidget *container, int /*depth*/)
{
    const bool isFolder = node.type == FileNode::Type::Folder;
    auto *row = new FileTreeRow(node.name, isFolder, this);
    row->setPath(node.path);
    if (node.changed) row->setChanged(true);
    // Insert before the stretch.
    int idx = m_rootLayout->count() - 1;
    if (idx < 0) idx = 0;
    if (container != this) {
        // container is a folder's content widget; find its layout.
    }
    QVBoxLayout *targetLayout = nullptr;
    if (container == this) {
        targetLayout = m_rootLayout;
    } else {
        // container should be a content widget with a QVBoxLayout
        targetLayout = qobject_cast<QVBoxLayout *>(container->layout());
        if (!targetLayout) {
            targetLayout = new QVBoxLayout(container);
            targetLayout->setContentsMargins(16, 0, 0, 0);
            targetLayout->setSpacing(0);
        }
    }
    // remove trailing stretch if present
    if (targetLayout->count() > 0) {
        QLayoutItem *last = targetLayout->itemAt(targetLayout->count() - 1);
        if (last && !last->widget() && !last->layout())
            targetLayout->removeItem(last);
    }
    targetLayout->addWidget(row);

    m_rows.insert(node.path, row);

    row->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(row, &QWidget::customContextMenuRequested, this, [this, row, path = node.path, isFolder](const QPoint &pos) {
        if (onContextMenu) onContextMenu(path, isFolder, row->mapToGlobal(pos));
    });

    if (!isFolder) {
        connect(row, &QAbstractButton::clicked, this, [this, path = node.path] {
            select(path);
            if (onFileActivated) onFileActivated(path);
        });
        return;
    }

    // folder
    auto *content = new QWidget(this);
    content->setVisible(false);
    auto *inner = new QVBoxLayout(content);
    inner->setContentsMargins(0, 0, 0, 0);
    inner->setSpacing(0);
    m_containers.insert(row, content);

    // insert content widget after the row
    int rowIdx = targetLayout->indexOf(row);
    targetLayout->insertWidget(rowIdx + 1, content);

    row->setCheckable(true);
    const bool hasChildren = !node.children.empty() || !node.loaded;
    if (hasChildren) {
        row->setChecked(true);
        row->setOpen(true, false);
    } else {
        row->setChecked(false);
        row->setOpen(false, false);
    }

    if (!node.loaded) {
        // lazy: populate on first expand
        row->setChecked(false);
        row->setOpen(false, false);
        content->setVisible(false);
    } else {
        for (const FileNode &child : node.children)
            addNode(child, content, 0);
        content->setVisible(row->isChecked());
    }

    connect(row, &QAbstractButton::toggled, this, [this, row, content, path = node.path](bool open) {
        if (open && !m_containers.value(row)->property("loaded").toBool()) {
            // lazy populate
            if (onFolderExpand) onFolderExpand(path, this, row);
            m_containers.value(row)->setProperty("loaded", true);
        }
        content->setVisible(open);
        row->setOpen(open, true);
        if (onFolderToggled) onFolderToggled(path);
    });
}

FileTreeRow *FileTree::addFile(FileTreeRow *parentRow, const QString &name, const QString &path)
{
    FileNode n;
    n.type = FileNode::Type::File;
    n.name = name;
    n.path = path;
    n.loaded = true;
    QWidget *container = parentRow ? m_containers.value(parentRow) : this;
    if (!container) container = this;
    addNode(n, container, 0);
    return m_rows.value(path);
}

FileTreeRow *FileTree::addFolder(FileTreeRow *parentRow, const QString &name, const QString &path,
                                 bool lazy, bool changed)
{
    FileNode n;
    n.type = FileNode::Type::Folder;
    n.name = name;
    n.path = path;
    n.loaded = !lazy;
    n.changed = changed;
    QWidget *container = parentRow ? m_containers.value(parentRow) : this;
    if (!container) container = this;
    addNode(n, container, 0);
    return m_rows.value(path);
}

void FileTree::select(const QString &path)
{
    if (FileTreeRow *old = m_rows.value(m_selected))
        old->setSelected(false);
    m_selected = path;
    if (FileTreeRow *row = m_rows.value(path))
        row->setSelected(true);
    if (onFileActivated)
        {} // selection alone doesn't activate
}

FileTreeRow *FileTree::findRow(const QString &path) const
{
    return m_rows.value(path);
}

QWidget *FileTree::containerFor(FileTreeRow *row) const
{
    return m_containers.value(row);
}

void FileTree::setFlatEntries(const std::vector<FileNode> &entries)
{
    clear();
    for (const FileNode &node : entries)
        addNode(node, this, 0);
}
} // namespace lazycoder
