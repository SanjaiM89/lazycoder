#include "ide/ui/PointerCursorFilter.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QHeaderView>
#include <QLabel>
#include <QListView>
#include <QMenu>
#include <QMenuBar>
#include <QScrollBar>
#include <QSlider>
#include <QSpinBox>
#include <QTabBar>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>
#include <QWidget>

bool PointerCursorFilter::eventFilter(QObject *watched, QEvent *event) {
    // Re-entrancy guard: applyTo() walks children, which posts ChildAdded
    // events that would re-enter this filter and recurse without bound. That
    // spun the GUI thread at 100% and the window never mapped.
    if (m_applying) return QObject::eventFilter(watched, event);
    switch (event->type()) {
    case QEvent::ChildAdded:
    case QEvent::Polish: {
        // O(1) per event: descendants get their own ChildAdded events.
        // Walking the whole subtree here made startup O(n^2) and pinned the
        // GUI thread, so the window never mapped.
        if (auto *w = qobject_cast<QWidget *>(watched)) applyToOne(w);
        break;
    }
    case QEvent::Enter: {
        if (auto *w = qobject_cast<QWidget *>(watched)) applyToOne(w);
        break;
    }
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}

bool PointerCursorFilter::isClickable(const QObject *o) {
    // Order matters: the cheap qobject_cast checks first. The property() call
    // below is expensive (it walks the meta-object and compares strings), and
    // running it for every ChildAdded event during list population pinned the
    // GUI thread at ~98% so the window never mapped.
    if (qobject_cast<const QAbstractButton *>(o)) return true;
    if (qobject_cast<const QCheckBox *>(o)) return true;
    if (qobject_cast<const QTabBar *>(o)) return true;
    if (qobject_cast<const QToolBar *>(o)) return true;
    if (qobject_cast<const QMenuBar *>(o)) return true;
    if (qobject_cast<const QMenu *>(o)) return true;
    if (qobject_cast<const QSlider *>(o)) return true;
    if (qobject_cast<const QComboBox *>(o)) return true;
    if (qobject_cast<const QSpinBox *>(o)) return true;
    if (qobject_cast<const QListView *>(o)) return true;
    if (qobject_cast<const QTreeView *>(o)) return true;
    // Only our own widgets set this. property() is expensive and is called for
    // every widget during layout, so it must stay off the hot path.
    if (const auto *w = qobject_cast<const QWidget *>(o))
        if (w->testAttribute(Qt::WA_Hover) && w->property("clickable").toBool()) return true;
    return false;
}

void PointerCursorFilter::applyToOne(QWidget *w) {
    if (!w) return;
    if (isClickable(w) && w->cursor().shape() == Qt::ArrowCursor)
        w->setCursor(Qt::PointingHandCursor);
    // In Qt, QAbstractItemView subclasses (QListView, QListWidget, QTreeView,
    // QTableView) display the viewport's cursor over items, not the outer view's.
    if (auto *view = qobject_cast<QAbstractItemView *>(w)) {
        if (view->viewport() && view->viewport()->cursor().shape() == Qt::ArrowCursor)
            view->viewport()->setCursor(Qt::PointingHandCursor);
    }
    if (auto *combo = qobject_cast<QComboBox *>(w)) {
        if (combo->view() && combo->view()->viewport()
            && combo->view()->viewport()->cursor().shape() == Qt::ArrowCursor) {
            combo->view()->viewport()->setCursor(Qt::PointingHandCursor);
        }
    }
    if (auto *tab = qobject_cast<QTabBar *>(w)) {
        if (tab->cursor().shape() == Qt::ArrowCursor)
            tab->setCursor(Qt::PointingHandCursor);
    }
}

void PointerCursorFilter::applyTo(QWidget *w) {
    // One-shot seeding of an already-built tree (used at install time).
    if (!w) return;
    applyToOne(w);
    const auto kids = w->children();
    for (QObject *child : kids)
        if (auto *cw = qobject_cast<QWidget *>(child)) applyTo(cw);
}

void installPointerCursorFilter(QApplication *app) {
    static PointerCursorFilter *filter = nullptr;
    if (filter || !app) return;
    filter = new PointerCursorFilter(app);
    app->installEventFilter(filter);
    // Seed the already-built widget tree.
    for (QWidget *w : app->topLevelWidgets()) filter->applyTo(w);
}
