#include "ui/chatwindow.h"

#include "core/paths.h"
#include "core/theme.h"
#include "ui/backdrop.h"
#include "ui/chatregistry.h"
#include "ui/chatview.h"
#include "ui/mainwindow.h"
#include "ui/splitarea.h"

#include <QCloseEvent>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPainter>
#include <QSaveFile>
#include <QSplitter>
#include <QTimer>
#include <QVBoxLayout>

namespace lazycoder {

namespace {
QString chatWindowsFile()
{
  return paths::userDataDir() + QStringLiteral("/chat-windows.json");
}
} // namespace

ChatWindow::ChatWindow(QWidget *parent) : QWidget(parent)
{
  setWindowFlags(Qt::Window);
  setAttribute(Qt::WA_DeleteOnClose, false);
  setAttribute(Qt::WA_StyledBackground, false);
  resize(900, 700);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);
  area_ = new SplitArea(this);
  area_->setMainArea(false);
  layout->addWidget(area_, 1);
  connect(&ThemeManager::instance(), &ThemeManager::changed, this, [this] { update(); });
}

ChatWindow::~ChatWindow() = default;

void ChatWindow::paintEvent(QPaintEvent *)
{
  QPainter p(this);
  if (backdrop::active()) {
    backdrop::paintWindow(this, p);
  } else {
    p.fillRect(rect(), ThemeManager::instance().theme().bgLayout);
  }
}

void ChatWindow::closeEvent(QCloseEvent *event)
{
  if (allowClose_) {
    event->accept();
    return;
  }
  event->ignore();
  emit closeRequested();
}

WindowManager::WindowManager(MainWindow *window, QObject *parent)
    : QObject(parent), mw_(window) {}

void WindowManager::attachMainArea(SplitArea *area)
{
  if (!area) return;
  // Rebuilding the main UI replaces only its own area; pop-out windows and
  // their tabs must stay registered so title/attention/close routing still
  // reaches them.
  QList<AreaOwner> kept;
  for (const AreaOwner &owner : areas_) {
    if (owner.popout && owner.area) kept.append(owner);
  }
  areas_ = kept;
  mainArea_ = area;
  areas_.prepend(AreaOwner{area, nullptr});
  wireArea(area, nullptr);
}

void WindowManager::attachPopoutArea(SplitArea *area, ChatWindow *popout)
{
  if (!area) return;
  areas_.append(AreaOwner{area, popout});
  wireArea(area, popout);
}

void WindowManager::wireArea(SplitArea *area, ChatWindow *popout)
{
  connect(area, &SplitArea::sessionFocused, this, [this, area](const QString &id) {
    if (id.isEmpty() || !mw_ || restoring_) return;
    materializeTab(area, id);
    mw_->onSessionFocused(id);
    saveState();
  });
  connect(area, &SplitArea::sessionClosed, this, [this, area, popout](const QString &id) {
    if (restoring_) return;
    mw_->onChatSessionClosed(id);
    finishEmptyPopout(area);
    saveState();
  });
  connect(area, &SplitArea::tearOffRequested, this,
          [this](const QString &id, const QPoint &pos) { tearOff(id, pos); });
  connect(area, &SplitArea::moveToMainRequested, this,
          [this](const QString &id) { moveToMain(id); });
  connect(area, &SplitArea::tabDropRequested, this,
          [this](const QString &id, SplitArea *targetArea, PaneGroup *targetGroup, int index) {
            moveDroppedTab(id, targetArea, targetGroup, index);
          });
  connect(area, &SplitArea::newTabRequested, this, [this] { mw_->newTask(); });
  connect(area, &SplitArea::closeTabShortcutRequested, this, [area] {
    const QString id = area->currentSessionId();
    if (!id.isEmpty()) area->closeTab(id);
  });
  connect(area, &SplitArea::nextTabRequested, this, [area] {
    const QStringList ids = area->sessionIds();
    if (ids.size() < 2) return;
    const int index = ids.indexOf(area->currentSessionId());
    area->focusSession(ids.at((index + 1) % ids.size()));
  });
  connect(area, &SplitArea::previousTabRequested, this, [area] {
    const QStringList ids = area->sessionIds();
    if (ids.size() < 2) return;
    const int index = ids.indexOf(area->currentSessionId());
    const int next = (index - 1 + ids.size()) % ids.size();
    area->focusSession(ids.at(next));
  });
  connect(area, &SplitArea::splitShortcutRequested, this, [area] {
    const QString id = area->currentSessionId();
    if (!id.isEmpty()) area->splitSession(id);
  });
  if (popout) {
    connect(popout, &ChatWindow::closeRequested, this, [this, popout] { closePopout(popout); });
  }
  // Save splitter drags when the area's user resizes panes? Layout is saved
  // on focus/close/quit; also snapshot on window close via closePopout.
}

ChatWindow *WindowManager::createPopout(const QRect &geometry, bool show)
{
  auto *popout = new ChatWindow;
  popout->setWindowTitle(QStringLiteral("LazyCode"));
  popout->area()->setMainArea(false);
  if (geometry.isValid()) popout->setGeometry(geometry);
  attachPopoutArea(popout->area(), popout);
  if (show) popout->show();
  return popout;
}

SplitArea *WindowManager::areaContaining(const QString &sessionId) const
{
  for (const AreaOwner &owner : areas_) {
    if (owner.area && owner.area->groupForSession(sessionId)) return owner.area;
  }
  return nullptr;
}

ChatWindow *WindowManager::popoutForArea(SplitArea *area) const
{
  for (const AreaOwner &owner : areas_) {
    if (owner.area == area) return owner.popout;
  }
  return nullptr;
}

QList<ChatWindow *> WindowManager::popouts() const
{
  QList<ChatWindow *> out;
  for (const AreaOwner &owner : areas_) {
    if (owner.popout) out.append(owner.popout);
  }
  return out;
}

bool WindowManager::hasPopouts() const
{
  for (const AreaOwner &owner : areas_) if (owner.popout) return true;
  return false;
}

bool WindowManager::anyChatVisible() const
{
  for (const AreaOwner &owner : areas_) {
    if (owner.popout && owner.popout->isVisible()) return true;
  }
  return false;
}

void WindowManager::setSessionAttention(const QString &sessionId, bool attention)
{
  if (sessionId.isEmpty()) return;
  for (const AreaOwner &owner : areas_) {
    if (owner.area) owner.area->setSessionAttention(sessionId, attention);
  }
}

void WindowManager::setSessionTitle(const QString &sessionId, const QString &title)
{
  if (sessionId.isEmpty()) return;
  for (const AreaOwner &owner : areas_) {
    if (owner.area) owner.area->setTabTitle(sessionId, title);
  }
}

void WindowManager::finishEmptyPopout(SplitArea *area)
{
  ChatWindow *popout = popoutForArea(area);
  if (!popout && !(area && !mainArea_)) return;
  if (popout && area && area->sessionIds().isEmpty()) closePopout(popout);
}

void WindowManager::closeChartTabFromPopout(SplitArea *area, const QString &sessionId)
{
  if (!area) return;
  // Remove from the area and notify the same path as a user tab close.
  area->closeTab(sessionId);
}

void WindowManager::materializeTab(SplitArea *area, const QString &sessionId)
{
  if (!area || !mw_ || sessionId.isEmpty()) return;
  ChatView *view = mw_->ensureChatView(sessionId);
  if (!view) return;
  // Always replace: the area may still hold a lazy placeholder even when the
  // registry already created the view for an event.
  area->replaceSessionWidget(sessionId, view);
}

bool WindowManager::tearOff(const QString &sessionId, const QPoint &globalPos)
{
  if (sessionId.isEmpty() || !mw_) return false;
  SplitArea *source = areaContaining(sessionId);
  ChatView *view = mw_->registry_ ? mw_->registry_->viewFor(sessionId) : nullptr;
  if (!source || !view) return false;
  QWidget *widget = source->detachTab(sessionId);
  if (!widget) return false;
  ChatWindow *popout = createPopout();
  QPoint pos = globalPos;
  if (pos.isNull()) pos = QCursor::pos() - QPoint(120, 24);
  popout->move(pos);
  popout->area()->openTab(sessionId, view->taskTitle() ? view->taskTitle()->text() : QStringLiteral("Task"),
                          widget, popout->area()->groupAt(0), true);
  popout->setWindowTitle(QStringLiteral("LazyCode — %1")
                             .arg(view->taskTitle() ? view->taskTitle()->text() : QStringLiteral("Task")));
  popout->show();
  popout->raise();
  popout->activateWindow();
  if (view) mw_->applyFocusedChatView(view);
  // The source window may now be empty; a main area keeps its blank pane,
  // a popout closes.
  finishEmptyPopout(source);
  saveState();
  return true;
}

bool WindowManager::moveToMain(const QString &sessionId)
{
  if (!mainArea_ || !mw_) return false;
  SplitArea *source = areaContaining(sessionId);
  if (!source || source == mainArea_) {
    if (source) return focusSession(sessionId);
    return false;
  }
  ChatView *view = mw_->registry_ ? mw_->registry_->viewFor(sessionId) : nullptr;
  QWidget *widget = source->detachTab(sessionId);
  if (!widget) return false;
  mainArea_->openTab(sessionId, view && view->taskTitle() ? view->taskTitle()->text() : QStringLiteral("Task"),
                     widget, mainArea_->groupAt(0), true);
  finishEmptyPopout(source);
  if (view) mw_->applyFocusedChatView(view);
  mw_->raise();
  mw_->activateWindow();
  saveState();
  return true;
}

bool WindowManager::moveDroppedTab(const QString &sessionId, SplitArea *targetArea,
                                   PaneGroup *targetGroup, int index)
{
  if (!mw_ || !targetArea) return false;
  SplitArea *source = areaContaining(sessionId);
  if (!source) return false;
  ChatView *view = mw_->registry_ ? mw_->registry_->viewFor(sessionId) : nullptr;
  QWidget *widget = source->detachTab(sessionId);
  if (!widget) return false;
  if (!targetGroup || !targetArea->groups().contains(targetGroup))
    targetGroup = targetArea->groupAt(0);
  const QString title = view && view->taskTitle() ? view->taskTitle()->text() : QStringLiteral("Task");
  if (targetGroup && targetGroup->indexOfSession(sessionId) < 0) {
    targetGroup->addTab(sessionId, title, widget, true);
    const int current = targetGroup->tabBar()->indexOfSession(sessionId);
    if (index >= 0 && index <= targetGroup->count() - 1 && current >= 0 && index != current)
      targetGroup->tabBar()->moveTab(current, index);
    targetArea->focusSession(sessionId);
  }
  finishEmptyPopout(source);
  if (view && targetArea == mainArea_) mw_->applyFocusedChatView(view);
  saveState();
  return true;
}

bool WindowManager::focusSession(const QString &sessionId)
{
  SplitArea *area = areaContaining(sessionId);
  if (!area) return false;
  area->focusSession(sessionId);
  ChatWindow *popout = popoutForArea(area);
  if (popout) {
    if (popout->isMinimized()) popout->showNormal();
    popout->show();
    popout->raise();
    popout->activateWindow();
  }
  return true;
}

bool WindowManager::closeSessionEverywhere(const QString &sessionId)
{
  SplitArea *area = areaContaining(sessionId);
  if (!area) return false;
  if (popoutForArea(area)) {
    closeChartTabFromPopout(area, sessionId);
  } else {
    area->closeTab(sessionId);
  }
  return true;
}

void WindowManager::closePopout(ChatWindow *popout)
{
  if (!popout) return;
  SplitArea *area = popout->area();
  for (int i = 0; i < areas_.size(); ++i) {
    if (areas_.at(i).popout == popout) {
      areas_.removeAt(i);
      break;
    }
  }
  const bool wasRestoring = restoring_;
  restoring_ = true; // do not recursively save while tearing the window down
  if (area) {
    const QStringList ids = area->sessionIds();
    for (const QString &id : ids) {
      if (!area->groupForSession(id)) continue;
      QWidget *widget = area->detachTab(id);
      ChatView *view = mw_ && mw_->registry_ ? mw_->registry_->viewFor(id) : nullptr;
      if (view && mw_->registry_) mw_->registry_->unregisterView(view);
      if (widget) widget->deleteLater();
      if (mw_) mw_->onChatSessionClosed(id);
    }
  }
  restoring_ = wasRestoring;
  popout->setAllowClose(true);
  popout->close();
  popout->deleteLater();
  // Returning from a closed pop-out: bring the main window's current chat
  // back into focus when the closed pop-out owned the active session.
  if (!restoring_ && mainArea_ && mw_ && mw_->activeSessionId_.isEmpty()) {
    const QString mainCurrent = mainArea_->currentSessionId();
    if (!mainCurrent.isEmpty()) mainArea_->focusSession(mainCurrent);
  }
  if (!restoring_) saveState();
}

QJsonObject WindowManager::areaState(SplitArea *area) const
{
  QJsonObject out;
  QJsonArray panes;
  for (PaneGroup *group : area->groups()) {
    QJsonObject pane;
    QJsonArray tabs;
    for (const QString &id : group->sessionIds()) tabs.append(id);
    pane[QStringLiteral("tabs")] = tabs;
    pane[QStringLiteral("current")] = group->currentSessionId();
    panes.append(pane);
  }
  out[QStringLiteral("panes")] = panes;
  QJsonArray sizes;
  if (auto *splitter = area->findChild<QSplitter *>()) {
    for (int size : splitter->sizes()) sizes.append(size);
  }
  out[QStringLiteral("sizes")] = sizes;
  return out;
}

QJsonObject WindowManager::snapshotMainArea() const
{
  return mainArea_ ? areaState(mainArea_) : QJsonObject();
}

void WindowManager::restoreMainArea(const QJsonObject &object, bool focusCurrent)
{
  if (!mainArea_ || object.isEmpty()) return;
  const bool wasRestoring = restoring_;
  restoring_ = true;
  restoreArea(mainArea_, object);
  restoring_ = wasRestoring;
  if (focusCurrent) {
    PaneGroup *group = mainArea_->groupAt(0);
    if (group && !group->currentSessionId().isEmpty())
      mainArea_->focusSession(group->currentSessionId());
  }
}

void WindowManager::saveState()
{
  if (restoring_ || !mw_) return;
  QJsonObject root;
  if (mainArea_) root[QStringLiteral("main")] = areaState(mainArea_);
  QJsonArray popouts;
  for (const AreaOwner &owner : areas_) {
    if (!owner.popout || !owner.area) continue;
    QJsonObject object = areaState(owner.area);
    const QRect g = owner.popout->geometry();
    object[QStringLiteral("x")] = g.x();
    object[QStringLiteral("y")] = g.y();
    object[QStringLiteral("w")] = g.width();
    object[QStringLiteral("h")] = g.height();
    popouts.append(object);
  }
  root[QStringLiteral("popouts")] = popouts;
  QSaveFile file(chatWindowsFile());
  if (!file.open(QIODevice::WriteOnly)) return;
  file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
  file.commit();
}

void WindowManager::restoreArea(SplitArea *area, const QJsonObject &object)
{
  if (!area || !mw_) return;
  const QJsonArray panes = object.value(QStringLiteral("panes")).toArray();
  if (panes.isEmpty()) return;
  // Restore while non-responsive: transient/zero widths before layout must
  // not collapse the saved panes. Sizing + responsiveness are applied once
  // the event loop has laid the area out (or in showEvent for hidden areas).
  area->setResponsive(false);
  bool usedFirstPane = false;
  for (int i = 0; i < panes.size() && i < 3; ++i) {
    const QJsonObject pane = panes.at(i).toObject();
    const QString savedCurrent = pane.value(QStringLiteral("current")).toString();
    const QJsonArray tabs = pane.value(QStringLiteral("tabs")).toArray();
    QStringList surviving;
    for (const QJsonValue &value : tabs) {
      const QString id = value.toString();
      if (id.isEmpty() || surviving.contains(id)) continue;
      if (!mw_->store_->find(id)) continue; // skip deleted sessions
      surviving.append(id);
    }
    if (surviving.isEmpty()) continue;
    // If the saved current tab was deleted, fall back to the first survivor
    // and materialize it so the restored pane is never left on a placeholder.
    const QString current = surviving.contains(savedCurrent) ? savedCurrent : surviving.first();
    PaneGroup *group = nullptr;
    if (!usedFirstPane) {
      group = area->groupAt(0);
      usedFirstPane = true;
    } else {
      group = area->appendPane();
    }
    if (!group) continue;
    for (const QString &id : surviving) {
      const Session *session = mw_->store_->find(id);
      if (!session) continue;
      const bool isCurrent = id == current;
      QWidget *page = nullptr;
      if (isCurrent) {
        page = mw_->ensureChatView(id);
      } else {
        // Hidden restored tabs are lazy placeholders; their ChatView (and
        // transcript) is built the first time the tab is actually shown.
        page = new QWidget(group);
        page->setProperty("lazycoderPlaceholder", true);
      }
      if (!page) continue;
      area->openTab(id, session->title, page, group, isCurrent);
    }
    if (group->indexOfSession(current) >= 0) group->setCurrentSession(current);
  }
  QJsonArray sizes = object.value(QStringLiteral("sizes")).toArray();
  QVector<int> out;
  for (const QJsonValue &v : sizes) out.append(v.toInt());
  QPointer<SplitArea> guard(area);
  QTimer::singleShot(0, area, [guard, out]() {
    SplitArea *target = guard.data();
    if (!target) return;
    if (out.size() == target->paneCount() && target->width() > 0) target->setPaneSizes(out);
    target->setResponsive(true);
  });
}

ChatWindow *WindowManager::restorePopout(const QJsonObject &object)
{
  QRect geometry(object.value(QStringLiteral("x")).toInt(60),
                 object.value(QStringLiteral("y")).toInt(60),
                 qMax(420, object.value(QStringLiteral("w")).toInt(900)),
                 qMax(320, object.value(QStringLiteral("h")).toInt(700)));
  ChatWindow *popout = createPopout(geometry, false);
  restoreArea(popout->area(), object);
  if (!popout->area()->sessionIds().isEmpty()) {
    popout->show();
    return popout;
  }
  closePopout(popout);
  return nullptr;
}

void WindowManager::restoreState()
{
  if (!mw_ || !mainArea_) return;
  QFile file(chatWindowsFile());
  if (!file.open(QIODevice::ReadOnly)) return;
  const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
  restoring_ = true;
  const QJsonObject mainObj = root.value(QStringLiteral("main")).toObject();
  restoreArea(mainArea_, mainObj);
  for (const QJsonValue &value : root.value(QStringLiteral("popouts")).toArray())
    restorePopout(value.toObject());
  restoring_ = false;
  PaneGroup *mainGroup = mainArea_->groupAt(0);
  if (mainGroup) {
    const QString current = mainGroup->currentSessionId();
    if (!current.isEmpty()) mainArea_->focusSession(current);
  }
}

} // namespace lazycoder
