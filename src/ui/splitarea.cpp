#include "ui/splitarea.h"

#include "core/theme.h"
#include "ui/backdrop.h"
#include "ui/glasscontextmenu.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <QAbstractButton>
#include <QApplication>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFontMetrics>
#include <QShortcut>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QShowEvent>
#include <QSplitter>
#include <QTimer>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace lazycoder {

namespace {

class TabCloseButton : public QAbstractButton {
public:
  explicit TabCloseButton(QWidget *parent = nullptr) : QAbstractButton(parent)
  {
    setFixedSize(20, 20);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setToolTip(QStringLiteral("Close tab"));
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme &t = theme();
    const bool glass = backdrop::active();
    const bool hot = underMouse() || isDown();
    if (hot) {
      p.setPen(Qt::NoPen);
      p.setBrush(glass ? QColor(255, 255, 255, isDown() ? 42 : 28)
                       : (t.dark ? QColor(255, 255, 255, isDown() ? 36 : 24)
                                 : QColor(0, 0, 0, isDown() ? 24 : 15)));
      p.drawEllipse(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5));
    }
    const QColor fg = hot ? (glass ? QColor(255, 255, 255, 235) : t.textPrimary)
                          : (glass ? QColor(255, 255, 255, 150) : t.textMuted);
    paintIcon(p, QStringLiteral("x"), QRectF(5, 5, 10, 10), fg, 1.6);
  }
};

} // namespace

QString chatTabMimeType()
{
  return QStringLiteral("application/x-lazycoder-session");
}

// ------------------------------------------------------------------ ChatTabBar
ChatTabBar::ChatTabBar(QWidget *parent) : QTabBar(parent)
{
  setDrawBase(false);
  setExpanding(false);
  setElideMode(Qt::ElideRight);
  setTabsClosable(true);
  setMovable(false);
  setUsesScrollButtons(true);
  setAcceptDrops(true);
  setMouseTracking(true);
  setAttribute(Qt::WA_Hover);
  setFixedHeight(38);
  setFont(uiFont(12, QFont::Medium));
  setContextMenuPolicy(Qt::DefaultContextMenu);
  repaintOnThemeChange(this);
  connect(this, &QTabBar::currentChanged, this, [this](int index) {
    const QString id = sessionAt(index);
    if (!id.isEmpty()) emit sessionActivated(id);
    update();
  });
  connect(this, &QTabBar::tabCloseRequested, this, [this](int index) {
    const QString id = sessionAt(index);
    if (!id.isEmpty()) emit closeRequested(id);
  });
}

QSize ChatTabBar::tabSizeHint(int index) const
{
  QString text = tabText(index);
  if (text.startsWith(QStringLiteral("● "))) text = text.mid(2);
  const QFontMetrics fm(uiFont(12, QFont::Medium));
  const bool hasDot = attention_.contains(sessionAt(index));
  const int w = fm.horizontalAdvance(text) + (hasDot ? 14 : 0) + 46;
  return QSize(qBound(108, w, 240), 38);
}

QSize ChatTabBar::minimumTabSizeHint(int) const
{
  return QSize(96, 38);
}

void ChatTabBar::attachCloseButton(int index)
{
  if (index < 0 || index >= count()) return;
  auto *btn = new TabCloseButton(this);
  setTabButton(index, QTabBar::RightSide, btn);
  connect(btn, &QAbstractButton::clicked, this, [this, btn] {
    for (int i = 0; i < count(); ++i) {
      if (tabButton(i, QTabBar::RightSide) == btn) {
        emit tabCloseRequested(i);
        return;
      }
    }
  });
}

void ChatTabBar::tabInserted(int index)
{
  QTabBar::tabInserted(index);
  attachCloseButton(index);
}

void ChatTabBar::leaveEvent(QEvent *event)
{
  if (hoverIndex_ != -1) {
    hoverIndex_ = -1;
    update();
  }
  QTabBar::leaveEvent(event);
}

void ChatTabBar::paintEvent(QPaintEvent *)
{
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  const Theme &t = theme();
  const bool glass = backdrop::active();
  const bool light = !glass && !t.dark;

  // Transparent strip in custom glass mode so the wallpaper flows uninterrupted.
  if (!glass) p.fillRect(rect(), t.bgLayout);

  const int cur = currentIndex();
  const QFont activeFont = uiFont(12, QFont::DemiBold);
  const QFont normalFont = uiFont(12, QFont::Normal);

  for (int i = 0; i < count(); ++i) {
    const QRect raw = tabRect(i);
    if (raw.isEmpty() || raw.right() < 0 || raw.left() > width()) continue;
    const bool isActive = (i == cur);
    const bool isHovered = (i == hoverIndex_);
    const QRectF pill = QRectF(raw).adjusted(3.0, 5.0, -3.0, -5.0);
    constexpr qreal kRadius = 9.0;

    if (isActive) {
      p.setBrush(glass ? QColor(255, 255, 255, 28)
                       : (light ? QColor(0, 0, 0, 14) : QColor(255, 255, 255, 22)));
      p.setPen(QPen(glass ? QColor(255, 255, 255, 26)
                          : (light ? QColor(0, 0, 0, 14) : QColor(255, 255, 255, 20)),
                    1.0));
      p.drawRoundedRect(pill.adjusted(0.5, 0.5, -0.5, -0.5), kRadius, kRadius);
    } else if (isHovered) {
      p.setPen(Qt::NoPen);
      p.setBrush(glass ? QColor(255, 255, 255, 14)
                       : (light ? QColor(0, 0, 0, 8) : QColor(255, 255, 255, 12)));
      p.drawRoundedRect(pill, kRadius, kRadius);
    } else {
      p.setPen(Qt::NoPen);
      p.setBrush(glass ? QColor(255, 255, 255, 6)
                       : (light ? QColor(0, 0, 0, 4) : QColor(255, 255, 255, 6)));
      p.drawRoundedRect(pill, kRadius, kRadius);
    }

    const QString id = sessionAt(i);
    const bool hasDot = attention_.contains(id);
    qreal textLeft = pill.left() + 12.0;
    if (hasDot) {
      const QColor dotColor = glass ? backdrop::accent() : t.info;
      p.setPen(Qt::NoPen);
      p.setBrush(QColor(dotColor.red(), dotColor.green(), dotColor.blue(), 60));
      p.drawEllipse(QPointF(textLeft + 3.0, pill.center().y()), 5.0, 5.0);
      p.setBrush(dotColor);
      p.drawEllipse(QPointF(textLeft + 3.0, pill.center().y()), 2.6, 2.6);
      textLeft += 12.0;
    }

    QString label = tabText(i);
    if (label.startsWith(QStringLiteral("● "))) label = label.mid(2);
    const qreal textRight = pill.right() - 26.0;
    const QRectF textRect(textLeft, pill.top(), qMax<qreal>(8.0, textRight - textLeft), pill.height());
    const QFont &f = isActive ? activeFont : normalFont;
    p.setFont(f);
    p.setPen(glass ? QColor(255, 255, 255, isActive ? 235 : (isHovered ? 210 : 165))
                   : (isActive ? t.textPrimary : (isHovered ? t.textPrimary : t.textSecondary)));
    const QString elided = QFontMetrics(f).elidedText(label, Qt::ElideRight, int(textRect.width()));
    p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, elided);
  }
}

int ChatTabBar::indexOfSession(const QString &sessionId) const
{
  for (int i = 0; i < count(); ++i) {
    if (tabData(i).toString() == sessionId) return i;
  }
  return -1;
}

QString ChatTabBar::sessionAt(int index) const
{
  if (index < 0 || index >= count()) return QString();
  return tabData(index).toString();
}

void ChatTabBar::addSessionTab(const QString &sessionId, const QString &title)
{
  if (sessionId.isEmpty() || indexOfSession(sessionId) >= 0) return;
  const QString base = title.isEmpty() ? QStringLiteral("New task") : title;
  titles_.insert(sessionId, base);
  const int index = addTab(base);
  setTabData(index, sessionId);
  setTabToolTip(index, base);
  applyTabLabel(sessionId);
}

void ChatTabBar::removeSessionTab(const QString &sessionId)
{
  const int index = indexOfSession(sessionId);
  if (index >= 0) removeTab(index);
  titles_.remove(sessionId);
  attention_.remove(sessionId);
}

void ChatTabBar::setSessionTitle(const QString &sessionId, const QString &title)
{
  const QString base = title.isEmpty() ? QStringLiteral("New task") : title;
  titles_.insert(sessionId, base);
  const int index = indexOfSession(sessionId);
  if (index < 0) return;
  setTabText(index, base);
  setTabToolTip(index, base);
  applyTabLabel(sessionId);
}

void ChatTabBar::setSessionAttention(const QString &sessionId, bool attention)
{
  if (attention) attention_.insert(sessionId);
  else attention_.remove(sessionId);
  applyTabLabel(sessionId);
}

void ChatTabBar::applyTabLabel(const QString &sessionId)
{
  const int index = indexOfSession(sessionId);
  if (index < 0) return;
  const QString base = titles_.value(sessionId, QStringLiteral("New task"));
  setTabText(index, attention_.contains(sessionId) ? QStringLiteral("● ") + base : base);
}

void ChatTabBar::contextMenuEvent(QContextMenuEvent *event)
{
  const int index = tabAt(event->pos());
  const QString id = sessionAt(index);
  if (id.isEmpty()) {
    event->ignore();
    return;
  }
  QVector<GlassMenuItem> items;
  items.append(GlassMenuItem{QStringLiteral("Split right"), {}, {},
                             [this, id] { emit splitRequested(id); }});
  items.append(GlassMenuItem{QStringLiteral("Move to new window"), {}, {},
                             [this, id] { emit tearOffRequested(id); }});
  if (!isMainArea_) {
    items.append(GlassMenuItem{QStringLiteral("Move to main window"), {}, {},
                               [this, id] { emit moveToMainRequested(id); }});
  }
  items.append(GlassMenuItem::separator());
  items.append(GlassMenuItem{QStringLiteral("Close"), {}, {},
                             [this, id] { emit closeRequested(id); }});
  items.append(GlassMenuItem{QStringLiteral("Close others"), {}, {},
                             [this, id] { emit closeOthersRequested(id); }});
  showGlassMenu(this, items, event->globalPos(), QStringLiteral("Tab actions"));
  event->accept();
}

void ChatTabBar::mousePressEvent(QMouseEvent *event)
{
  if (event->button() == Qt::LeftButton) {
    pressPos_ = event->pos();
    pressIndex_ = tabAt(event->pos());
    dragging_ = false;
  }
  QTabBar::mousePressEvent(event);
}

void ChatTabBar::mouseMoveEvent(QMouseEvent *event)
{
  const int hovered = tabAt(event->pos());
  if (hovered != hoverIndex_) {
    hoverIndex_ = hovered;
    update();
  }
  if ((event->buttons() & Qt::LeftButton) && pressIndex_ >= 0 && !dragging_
      && (event->pos() - pressPos_).manhattanLength() >= QApplication::startDragDistance()) {
    const QString id = sessionAt(pressIndex_);
    if (!id.isEmpty()) {
      dragging_ = true;
      auto *drag = new QDrag(this);
      auto *mime = new QMimeData;
      mime->setData(chatTabMimeType(), id.toUtf8());
      drag->setMimeData(mime);
      const QRect rect = tabRect(pressIndex_);
      QPixmap pix(rect.size());
      pix.fill(Qt::transparent);
      render(&pix, QPoint(), QRegion(rect));
      drag->setPixmap(pix);
      drag->setHotSpot(event->pos() - rect.topLeft());
      const Qt::DropAction action = drag->exec(Qt::MoveAction, Qt::MoveAction);
      const bool accepted = action == Qt::MoveAction;
      const QPoint global = QCursor::pos();
      dragging_ = false;
      pressIndex_ = -1;
      emit dragFinished(id, global, accepted);
      // A drag that ended on empty space (no bar accepted it) is a tear-off
      // request. The window manager decides whether the point is outside.
      return;
    }
  }
  QTabBar::mouseMoveEvent(event);
}

void ChatTabBar::dragEnterEvent(QDragEnterEvent *event)
{
  if (event->mimeData()->hasFormat(chatTabMimeType())) event->acceptProposedAction();
  else event->ignore();
}

void ChatTabBar::dragMoveEvent(QDragMoveEvent *event)
{
  if (event->mimeData()->hasFormat(chatTabMimeType())) event->acceptProposedAction();
  else event->ignore();
}

void ChatTabBar::dropEvent(QDropEvent *event)
{
  if (!event->mimeData()->hasFormat(chatTabMimeType())) {
    event->ignore();
    return;
  }
  const QString id = QString::fromUtf8(event->mimeData()->data(chatTabMimeType()));
  if (id.isEmpty()) {
    event->ignore();
    return;
  }
  int index = tabAt(event->position().toPoint());
  if (index < 0) index = count();
  emit tabDropped(id, index);
  event->acceptProposedAction();
}

// ------------------------------------------------------------------- PaneGroup
PaneGroup::PaneGroup(QWidget *parent) : QWidget(parent)
{
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  tabs_ = new ChatTabBar(this);
  stack_ = new QStackedWidget(this);
  layout->addWidget(tabs_);
  layout->addWidget(stack_, 1);

  connect(tabs_, &QTabBar::currentChanged, this, [this](int index) {
    const QString id = tabs_->sessionAt(index);
    if (id.isEmpty()) {
      emit currentSessionChanged(QString());
      return;
    }
    if (QWidget *widget = widgetFor(id)) stack_->setCurrentWidget(widget);
    emit currentSessionChanged(id);
    emit tabActivated(id);
  });
  connect(tabs_, &ChatTabBar::sessionActivated, this, [this](const QString &id) {
    if (id != currentSessionId()) setCurrentSession(id);
  });
  connect(tabs_, &ChatTabBar::closeRequested, this, &PaneGroup::tabCloseRequested);
  connect(tabs_, &ChatTabBar::splitRequested, this, &PaneGroup::splitRequested);
  connect(tabs_, &ChatTabBar::tearOffRequested, this, &PaneGroup::tearOffRequested);
  connect(tabs_, &ChatTabBar::moveToMainRequested, this, &PaneGroup::moveToMainRequested);
  connect(tabs_, &ChatTabBar::closeOthersRequested, this, &PaneGroup::closeOthersRequested);
  connect(tabs_, &ChatTabBar::tabDropped, this, &PaneGroup::tabDropped);
  connect(tabs_, &ChatTabBar::dragFinished, this, &PaneGroup::dragFinished);
}

QStringList PaneGroup::sessionIds() const
{
  QStringList out;
  out.reserve(tabs_->count());
  for (int i = 0; i < tabs_->count(); ++i) out.append(tabs_->sessionAt(i));
  return out;
}

QString PaneGroup::currentSessionId() const
{
  return tabs_->sessionAt(tabs_->currentIndex());
}

int PaneGroup::count() const
{
  return tabs_->count();
}

int PaneGroup::indexOfSession(const QString &sessionId) const
{
  return tabs_->indexOfSession(sessionId);
}

QWidget *PaneGroup::widgetFor(const QString &sessionId) const
{
  if (sessionId.isEmpty()) return nullptr;
  for (int i = 0; i < stack_->count(); ++i) {
    QWidget *w = stack_->widget(i);
    if (w && w->property("lazycoderSessionId").toString() == sessionId) return w;
  }
  return nullptr;
}

QWidget *PaneGroup::currentWidget() const
{
  return stack_->currentWidget();
}

bool PaneGroup::addTab(const QString &sessionId, const QString &title, QWidget *widget,
                       bool makeCurrent)
{
  if (sessionId.isEmpty() || !widget) return false;
  if (indexOfSession(sessionId) >= 0) {
    if (makeCurrent) setCurrentSession(sessionId);
    return false;
  }
  widget->setProperty("lazycoderSessionId", sessionId);
  if (widget->parentWidget() != stack_) {
    widget->setParent(nullptr);
    stack_->addWidget(widget);
  }
  stack_->setCurrentWidget(widget);
  tabs_->addSessionTab(sessionId, title);
  const int index = tabs_->indexOfSession(sessionId);
  if (makeCurrent || tabs_->currentIndex() < 0) {
    tabs_->setCurrentIndex(index);
    tabs_->blockSignals(true); // we emit explicitly below
    tabs_->setCurrentIndex(index);
    tabs_->blockSignals(false);
    stack_->setCurrentWidget(widget);
    emit currentSessionChanged(sessionId);
    emit tabActivated(sessionId);
  }
  return true;
}

QWidget *PaneGroup::removeTab(const QString &sessionId)
{
  const int index = tabs_->indexOfSession(sessionId);
  if (index < 0) return nullptr;
  QWidget *widget = widgetFor(sessionId);
  const bool wasCurrent = currentSessionId() == sessionId;
  tabs_->blockSignals(true);
  tabs_->removeSessionTab(sessionId);
  tabs_->blockSignals(false);
  if (widget) {
    stack_->removeWidget(widget);
    widget->setParent(nullptr);
    widget->hide();
  }
  if (wasCurrent) {
    const int next = qMin(index, tabs_->count() - 1);
    if (next >= 0 && tabs_->count() > 0) {
      tabs_->setCurrentIndex(next);
      const QString newId = tabs_->sessionAt(next);
      if (QWidget *w = widgetFor(newId)) stack_->setCurrentWidget(w);
      emit currentSessionChanged(newId);
      emit tabActivated(newId);
    } else {
      emit currentSessionChanged(QString());
    }
  }
  return widget;
}

void PaneGroup::replaceSessionWidget(const QString &sessionId, QWidget *widget)
{
  if (!widget || indexOfSession(sessionId) < 0) return;
  QWidget *old = widgetFor(sessionId);
  if (old == widget) return;
  const bool wasCurrent = stack_->currentWidget() == old;
  widget->setProperty("lazycoderSessionId", sessionId);
  if (widget->parentWidget() != stack_) {
    widget->setParent(nullptr);
    stack_->addWidget(widget);
  }
  if (wasCurrent) stack_->setCurrentWidget(widget);
  if (old) {
    stack_->removeWidget(old);
    old->setParent(nullptr);
    old->deleteLater();
  }
}

bool PaneGroup::setCurrentSession(const QString &sessionId)
{
  const int index = tabs_->indexOfSession(sessionId);
  if (index < 0) return false;
  if (tabs_->currentIndex() != index) tabs_->setCurrentIndex(index);
  if (QWidget *w = widgetFor(sessionId)) stack_->setCurrentWidget(w);
  return true;
}

void PaneGroup::setTitle(const QString &sessionId, const QString &title)
{
  tabs_->setSessionTitle(sessionId, title);
}

// ------------------------------------------------------------------- SplitArea
SplitArea::SplitArea(QWidget *parent) : QWidget(parent)
{
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  splitter_ = new QSplitter(Qt::Horizontal, this);
  splitter_->setChildrenCollapsible(false);
  splitter_->setHandleWidth(5);
  layout->addWidget(splitter_, 1);
  setFocusPolicy(Qt::StrongFocus);
  createPane(0);
  maxPanes_ = 3;

  // Chat-only shortcuts scoped to this area/window: no cross-window
  // ambiguity, and they only fire while focus is inside a chat pane.
  const auto addShortcut = [this](const QString &sequence, void (SplitArea::*signal)()) {
    auto *shortcut = new QShortcut(QKeySequence(sequence), this);
    shortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(shortcut, &QShortcut::activated, this, signal);
  };
  addShortcut(QStringLiteral("Ctrl+T"), &SplitArea::newTabRequested);
  addShortcut(QStringLiteral("Ctrl+W"), &SplitArea::closeTabShortcutRequested);
  addShortcut(QStringLiteral("Ctrl+Tab"), &SplitArea::nextTabRequested);
  addShortcut(QStringLiteral("Ctrl+Shift+Tab"), &SplitArea::previousTabRequested);
  addShortcut(QStringLiteral("Ctrl+\\"), &SplitArea::splitShortcutRequested);
}

int SplitArea::maxPanesForWidth(int width)
{
  return qBound(1, width / 420, 3);
}

void SplitArea::setResponsive(bool responsive)
{
  responsive_ = responsive;
  // Never collapse restored panes against a hidden/not-yet-laid-out width;
  // check again once the current layout pass has settled. resizeEvent()
  // keeps enforcing the limit after real geometry changes.
  if (!responsive_ || !isVisible()) return;
  QTimer::singleShot(0, this, [this] {
    if (responsive_ && isVisible() && width() > 0) setMaxPanesForWidth(width());
  });
}

void SplitArea::setMaxPanes(int limit)
{
  maxPanes_ = qBound(1, limit, 3);
  applyMaxPanes();
}

void SplitArea::setMaxPanesForWidth(int width)
{
  maxPanes_ = maxPanesForWidth(qMax(0, width));
  applyMaxPanes();
}

void SplitArea::setMainArea(bool main)
{
  mainArea_ = main;
  for (PaneGroup *group : groups_) group->tabBar()->setIsMainArea(main);
}

int SplitArea::paneCount() const
{
  return groups_.size();
}

QVector<PaneGroup *> SplitArea::groups() const
{
  return groups_;
}

PaneGroup *SplitArea::groupAt(int index) const
{
  return index >= 0 && index < groups_.size() ? groups_.at(index) : nullptr;
}

PaneGroup *SplitArea::groupForSession(const QString &sessionId) const
{
  if (sessionId.isEmpty()) return nullptr;
  for (PaneGroup *group : groups_) {
    if (group->indexOfSession(sessionId) >= 0) return group;
  }
  return nullptr;
}

QStringList SplitArea::sessionIds() const
{
  QStringList out;
  for (PaneGroup *group : groups_) out.append(group->sessionIds());
  return out;
}

QString SplitArea::currentSessionId() const
{
  if (!currentSessionId_.isEmpty() && groupForSession(currentSessionId_)) return currentSessionId_;
  for (PaneGroup *group : groups_) {
    if (QWidget *w = group->currentWidget()) {
      const QString id = w->property("lazycoderSessionId").toString();
      if (!id.isEmpty()) return id;
    }
  }
  return QString();
}

QWidget *SplitArea::widgetForSession(const QString &sessionId) const
{
  PaneGroup *group = groupForSession(sessionId);
  return group ? group->widgetFor(sessionId) : nullptr;
}

PaneGroup *SplitArea::createPane(int insertAt)
{
  auto *group = new PaneGroup(splitter_);
  group->tabBar()->setIsMainArea(mainArea_);
  if (insertAt < 0 || insertAt > groups_.size()) insertAt = groups_.size();
  groups_.insert(insertAt, group);
  splitter_->insertWidget(insertAt, group);
  relinkGroup(group);
  return group;
}

void SplitArea::removePane(PaneGroup *group)
{
  if (!group || groups_.size() <= 1) return;
  const int index = groups_.indexOf(group);
  if (index < 0) return;
  groups_.removeAt(index);
  group->hide();
  group->deleteLater();
  emit paneCountChanged(groups_.size());
}

void SplitArea::relinkGroup(PaneGroup *group)
{
  connect(group, &PaneGroup::tabActivated, this, [this, group](const QString &id) {
    if (id.isEmpty()) return;
    currentSessionId_ = id;
    emit sessionFocused(id);
  });
  connect(group, &PaneGroup::tabCloseRequested, this, [this](const QString &id) {
    closeTab(id);
  });
  connect(group, &PaneGroup::splitRequested, this, [this](const QString &id) {
    splitSession(id);
  });
  connect(group, &PaneGroup::tearOffRequested, this, [this](const QString &id) {
    emit tearOffRequested(id, QCursor::pos());
  });
  connect(group, &PaneGroup::moveToMainRequested, this, [this](const QString &id) {
    if (mainArea_) moveSessionToMain(id);
    else emit moveToMainRequested(id);
  });
  connect(group, &PaneGroup::closeOthersRequested, this, [this](const QString &keep) {
    PaneGroup *owner = groupForSession(keep);
    if (!owner) return;
    const QStringList ids = sessionIds();
    for (const QString &id : ids) {
      if (id != keep) closeTab(id);
    }
    focusSession(keep);
  });
  connect(group, &PaneGroup::tabDropped, this, [this, group](const QString &id, int index) {
    handleDrop(group, id, index);
  });
  connect(group, &PaneGroup::dragFinished, this,
          [this](const QString &id, const QPoint &pos, bool accepted) {
            if (accepted) return;
            // Only tear off when released outside this area's window rect.
            if (!rect().contains(mapFromGlobal(pos)))
              emit tearOffRequested(id, pos);
          });
}

void SplitArea::handleDrop(PaneGroup *target, const QString &sessionId, int index)
{
  if (!target) return;
  target->setFocus();
  // If the drag came from another SplitArea, WindowManager handles it via
  // the global move callback; local moves happen immediately.
  if (groupForSession(sessionId)) {
    moveTab(sessionId, target, index);
  } else {
    emit tabDropRequested(sessionId, this, target, index);
  }
}

void SplitArea::applyMaxPanes()
{
  mergeIntoPaneCount(maxPanes_);
}

void SplitArea::mergeIntoPaneCount(int limit)
{
  limit = qBound(1, limit, 3);
  while (groups_.size() > limit) {
    PaneGroup *last = groups_.last();
    if (!last) break;
    PaneGroup *first = groups_.first();
    const QStringList ids = last->sessionIds();
    for (const QString &id : ids) {
      const int idx = last->tabBar()->indexOfSession(id);
      const QString title = idx >= 0 ? last->tabBar()->tabText(idx) : QString();
      QWidget *widget = last->removeTab(id);
      if (widget) first->addTab(id, title, widget, false);
    }
    removePane(last);
  }
}

void SplitArea::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
  if (responsive_ && isVisible()) setMaxPanesForWidth(width());
}

void SplitArea::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
  if (!pendingSizes_.isEmpty()) {
    if (pendingSizes_.size() == groups_.size() && width() > 0) {
      QList<int> list;
      for (int value : pendingSizes_) list.append(value);
      splitter_->setSizes(list);
    }
    pendingSizes_.clear();
  }
  if (responsive_) {
    QTimer::singleShot(0, this, [this] {
      if (responsive_ && isVisible() && width() > 0) setMaxPanesForWidth(width());
    });
  }
}

void SplitArea::keyPressEvent(QKeyEvent *event)
{
  if (event->matches(QKeySequence::New) || (event->modifiers() & Qt::ControlModifier && event->key() == Qt::Key_T)) {
    emit newTabRequested();
    event->accept();
    return;
  }
  if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_W) {
    emit closeTabShortcutRequested();
    event->accept();
    return;
  }
  if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_Backslash) {
    emit splitShortcutRequested();
    event->accept();
    return;
  }
  if (event->matches(QKeySequence::NextChild)) {
    emit nextTabRequested();
    event->accept();
    return;
  }
  QWidget::keyPressEvent(event);
}

bool SplitArea::openTab(const QString &sessionId, const QString &title, QWidget *widget,
                        PaneGroup *preferred, bool makeCurrent)
{
  if (sessionId.isEmpty() || !widget) return false;
  PaneGroup *existing = groupForSession(sessionId);
  if (existing) {
    existing->setTitle(sessionId, title);
    if (makeCurrent) focusSession(sessionId);
    return false;
  }
  PaneGroup *target = preferred && groups_.contains(preferred) ? preferred
      : (groups_.isEmpty() ? createPane(0) : groups_.first());
  if (!target) target = createPane(0);
  if (!target->addTab(sessionId, title, widget, makeCurrent)) return false;
  if (makeCurrent) {
    focusSession(sessionId);
  }
  return true;
}

void SplitArea::setTabTitle(const QString &sessionId, const QString &title)
{
  if (PaneGroup *group = groupForSession(sessionId)) group->setTitle(sessionId, title);
}

void SplitArea::setSessionAttention(const QString &sessionId, bool attention)
{
  if (PaneGroup *group = groupForSession(sessionId))
    group->tabBar()->setSessionAttention(sessionId, attention);
}

void SplitArea::clearSessionAttention(const QString &sessionId)
{
  setSessionAttention(sessionId, false);
}

void SplitArea::replaceSessionWidget(const QString &sessionId, QWidget *widget)
{
  if (PaneGroup *group = groupForSession(sessionId))
    group->replaceSessionWidget(sessionId, widget);
}

QWidget *SplitArea::detachTab(const QString &sessionId)
{
  PaneGroup *group = groupForSession(sessionId);
  if (!group) return nullptr;
  QWidget *widget = group->removeTab(sessionId);
  if (currentSessionId_ == sessionId) currentSessionId_.clear();
  if (group->isEmpty() && groups_.size() > 1) removePane(group);
  return widget;
}

bool SplitArea::closeTab(const QString &sessionId)
{
  PaneGroup *group = groupForSession(sessionId);
  if (!group) return false;
  QWidget *widget = group->removeTab(sessionId);
  if (group->isEmpty() && groups_.size() > 1) removePane(group);
  if (currentSessionId_ == sessionId) currentSessionId_.clear();
  emit sessionClosed(sessionId);
  if (widget) widget->deleteLater();
  return true;
}

bool SplitArea::focusSession(const QString &sessionId)
{
  PaneGroup *group = groupForSession(sessionId);
  if (!group) return false;
  group->setCurrentSession(sessionId);
  group->stack()->setCurrentWidget(group->widgetFor(sessionId));
  currentSessionId_ = sessionId;
  emit sessionFocused(sessionId);
  return true;
}

bool SplitArea::splitSession(const QString &sessionId)
{
  PaneGroup *source = groupForSession(sessionId);
  if (!source || groups_.size() >= maxPanes_) return false;
  const int sourceIndex = groups_.indexOf(source);
  PaneGroup *target = createPane(sourceIndex + 1);
  QString title;
  const int idx = source->tabBar()->indexOfSession(sessionId);
  if (idx >= 0) title = source->tabBar()->tabText(idx);
  QWidget *widget = source->removeTab(sessionId);
  if (!widget) return false;
  target->addTab(sessionId, title, widget, true);
  currentSessionId_ = sessionId;
  emit sessionFocused(sessionId);
  emit paneCountChanged(groups_.size());
  return true;
}

bool SplitArea::moveTab(const QString &sessionId, PaneGroup *target, int index)
{
  PaneGroup *source = groupForSession(sessionId);
  if (!source || !target || !groups_.contains(target)) return false;
  if (source == target && (index < 0 || index == source->indexOfSession(sessionId))) {
    focusSession(sessionId);
    return true;
  }
  QString title;
  const int idx = source->tabBar()->indexOfSession(sessionId);
  if (idx >= 0) title = source->tabBar()->tabText(idx);
  QWidget *widget = source->removeTab(sessionId);
  if (!widget) return false;
  const bool validIndex = index >= 0 && index <= target->count();
  target->addTab(sessionId, title, widget, true);
  if (validIndex) {
    // Order target tabs by moving the tab bar entry to the drop index.
    const int current = target->tabBar()->indexOfSession(sessionId);
    if (current >= 0 && index != current) target->tabBar()->moveTab(current, index);
  }
  if (source->isEmpty() && groups_.size() > 1) removePane(source);
  currentSessionId_ = sessionId;
  emit sessionFocused(sessionId);
  return true;
}

PaneGroup *SplitArea::appendPane()
{
  if (groups_.size() >= 3) return groups_.last();
  PaneGroup *group = createPane(groups_.size());
  emit paneCountChanged(groups_.size());
  return group;
}

QVector<int> SplitArea::paneSizes() const
{
  return splitter_->sizes();
}

void SplitArea::setPaneSizes(const QVector<int> &sizes)
{
  if (sizes.size() != groups_.size()) return;
  // Before the first real layout a QSplitter cannot apply ratios reliably;
  // remember them and apply in showEvent() once the width is known.
  if (!isVisible() || width() <= 0) {
    pendingSizes_ = sizes;
    return;
  }
  pendingSizes_.clear();
  QList<int> list;
  for (int value : sizes) list.append(value);
  splitter_->setSizes(list);
}

bool SplitArea::moveSessionToMain(const QString &sessionId)
{
  if (!mainArea_) return false;
  PaneGroup *group = groupForSession(sessionId);
  if (!group) return false;
  if (groups_.size() <= 1) return focusSession(sessionId);
  // "Move to main window" inside the main window's own strip simply brings
  // the tab into its first pane.
  return moveTab(sessionId, groups_.first());
}

} // namespace lazycoder
