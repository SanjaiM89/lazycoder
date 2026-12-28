#include "ui/sidebar.h"
#include "ui/filetree.h"
#include "ui/glasscontextmenu.h"

#include <QtTest>

#include <QAbstractButton>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <climits>
#include <QSettings>
#include <QCoreApplication>
#include <QDateTime>
#include <QScrollArea>
#include <QScrollBar>
#include <QEnterEvent>

using namespace lazycoder;

namespace {

int visibleRowsWithTooltip(Sidebar &sidebar, const QString &tooltip)
{
  int count = 0;
  for (QAbstractButton *button : sidebar.findChildren<QAbstractButton *>()) {
    if (button->toolTip() == tooltip && button->isVisibleTo(&sidebar)) ++count;
  }
  return count;
}

QLineEdit *searchFieldWithPlaceholder(Sidebar &sidebar, const QString &placeholder)
{
  for (QLineEdit *edit : sidebar.findChildren<QLineEdit *>()) {
    if (edit->placeholderText().contains(placeholder)) return edit;
  }
  return nullptr;
}

QWidget *rowWidgetForId(Sidebar &sidebar, const QString &id)
{
  for (QWidget *widget : sidebar.findChildren<QWidget *>()) {
    const QVariant value = widget->property("sessionId");
    if (value.isValid() && value.toString() == id) return widget;
  }
  return nullptr;
}

QWidget *groupHeadFor(Sidebar &sidebar, const QString &key)
{
  for (QWidget *widget : sidebar.findChildren<QWidget *>()) {
    const QVariant value = widget->property("groupKey");
    if (value.isValid() && value.toString() == key) return widget;
  }
  return nullptr;
}

// Project rows paint their own name; tests find them by the title property.
QWidget *groupHeadByTitle(Sidebar &sidebar, const QString &title)
{
  for (QWidget *widget : sidebar.findChildren<QWidget *>()) {
    if (!widget->property("groupKey").isValid()) continue;
    if (widget->property("projectTitle").toString() == title) return widget;
  }
  return nullptr;
}

// Clicks a project row on its name, left of the hover actions.
bool clickGroup(Sidebar &sidebar, const QString &title)
{
  QWidget *head = groupHeadByTitle(sidebar, title);
  if (!head) return false;
  QTest::mouseClick(head, Qt::LeftButton, Qt::NoModifier, QPoint(60, head->height() / 2));
  return true;
}

QWidget *widgetNamed(Sidebar &sidebar, const char *name)
{
  return sidebar.findChild<QWidget *>(QString::fromLatin1(name));
}

int visibleChatRows(Sidebar &sidebar)
{
  int count = 0;
  for (QWidget *widget : sidebar.findChildren<QWidget *>()) {
    if (widget->property("sessionId").isValid() && widget->isVisibleTo(&sidebar)) ++count;
  }
  return count;
}

// Runs a glass menu item owned by the sidebar (options menu), if present.
bool invokeSidebarMenuItem(Sidebar &sidebar, const QString &label)
{
  const QList<ContextMenu *> menus = sidebar.findChildren<ContextMenu *>();
  for (int m = menus.size() - 1; m >= 0; --m) {
    for (const GlassMenuItem &item : menus.at(m)->items()) {
      if (item.label == label && item.onSelect) {
        auto run = item.onSelect;
        run();
        return true;
      }
    }
  }
  return false;
}

bool sidebarMenuHasItem(Sidebar &sidebar, const QString &label)
{
  for (ContextMenu *menu : sidebar.findChildren<ContextMenu *>())
    for (const GlassMenuItem &item : menu->items())
      if (item.label == label) return true;
  return false;
}

class SidebarSettingsGuard {
public:
  SidebarSettingsGuard()
  {
    QSettings settings;
    for (const QString &key : keys()) old_.insert(key, settings.value(key));
    for (const QString &key : keys()) settings.remove(key);
    settings.sync();
  }
  ~SidebarSettingsGuard()
  {
    QSettings settings;
    for (auto it = old_.constBegin(); it != old_.constEnd(); ++it) {
      if (it.value().isValid()) settings.setValue(it.key(), it.value());
      else settings.remove(it.key());
    }
    settings.sync();
  }
private:
  static QStringList keys()
  {
    return {QStringLiteral("sidebar/projectExpansion"), QStringLiteral("sidebar/projectOrder"),
            QStringLiteral("sidebar/pinnedProjects")};
  }
  QHash<QString, QVariant> old_;
};

} // namespace

class TestSidebar : public QObject {
  Q_OBJECT
private slots:
  void widthFollowsHarnessBounds()
  {
    // ZCode frame geometry: 264px default and minimum, 420px maximum.
    Sidebar sidebar;
    sidebar.setWidth(100);
    QCOMPARE(sidebar.width(), 264);
    sidebar.setWidth(1000);
    QCOMPARE(sidebar.width(), 420);
    sidebar.setWidth(300);
    QCOMPARE(sidebar.width(), 300);
    sidebar.setWidth(280);
    QCOMPARE(sidebar.width(), 280);
  }

  void chatSearchMatchesTitleAndContent()
  {
    Sidebar sidebar;
    sidebar.resize(300, 700);
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));

    TaskSummary alpha;
    alpha.id = QStringLiteral("a");
    alpha.title = QStringLiteral("Alpha task");
    alpha.workspace = QStringLiteral("/tmp/alpha");
    alpha.searchText = QStringLiteral("alpha task\nneedle in the transcript");
    TaskSummary beta;
    beta.id = QStringLiteral("b");
    beta.title = QStringLiteral("Beta task");
    beta.workspace = QStringLiteral("/tmp/beta");
    beta.searchText = QStringLiteral("beta task");
    sidebar.setTasks({alpha, beta});
    QCoreApplication::processEvents();

    QLineEdit *search = searchFieldWithPlaceholder(sidebar, QStringLiteral("Search chats"));
    QVERIFY(search);

    // Title match: project folders expand while searching, so the matching
    // chat is visible even though its group is collapsed by default.
    search->setText(QStringLiteral("alpha"));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(visibleRowsWithTooltip(sidebar, QStringLiteral("Alpha task")), 1);
    QCOMPARE(visibleRowsWithTooltip(sidebar, QStringLiteral("Beta task")), 0);
    const QPixmap shot = sidebar.grab();
    QVERIFY(!shot.isNull());
    shot.save(QStringLiteral("/tmp/opencode/sidebar-chat-search.png"));

    // Content match: "needle" appears only in Alpha's transcript, not in any title.
    search->setText(QStringLiteral("needle"));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(visibleRowsWithTooltip(sidebar, QStringLiteral("Alpha task")), 1);
    QCOMPARE(visibleRowsWithTooltip(sidebar, QStringLiteral("Beta task")), 0);

    // A query matching nothing shows the empty-result line.
    search->setText(QStringLiteral("no such chat"));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    bool sawNoResults = false;
    for (QLabel *label : sidebar.findChildren<QLabel *>()) {
      if (label->text() == QStringLiteral("No matching chats") && label->isVisibleTo(&sidebar))
        sawNoResults = true;
    }
    QVERIFY(sawNoResults);

    search->setText(QStringLiteral("beta"));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(visibleRowsWithTooltip(sidebar, QStringLiteral("Beta task")), 1);
  }

  void workspaceSearchListsMatchingFiles()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("src/nested")));
    const auto write = [&dir](const QString &relative) {
      QFile file(dir.path() + QLatin1Char('/') + relative);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("x");
      file.close();
    };
    write(QStringLiteral("src/needle.cpp"));
    write(QStringLiteral("src/nested/other.txt"));
    write(QStringLiteral("README.md"));

    Sidebar sidebar;
    sidebar.resize(300, 700);
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    sidebar.setWorkspace(dir.path());

    QLineEdit *search = searchFieldWithPlaceholder(sidebar, QStringLiteral("Search project files"));
    QVERIFY(search);
    search->setText(QStringLiteral("needle"));
    QTest::qWait(300); // 160ms debounce + walk
    FileTree *tree = nullptr;
    for (QWidget *w : sidebar.findChildren<QWidget *>()) if (auto *t = dynamic_cast<FileTree *>(w)) { tree = t; break; }
    QVERIFY(tree);
    QCOMPARE(tree->rows().size(), 1);
    bool foundNeedle = false;
    for (auto *row : tree->rows()) {
      if (row && row->text().endsWith(QStringLiteral("needle.cpp"))) foundNeedle = true;
    }
    QVERIFY(foundNeedle);

    search->clear();
    QTest::qWait(300);
    QVERIFY(tree->rows().size() >= 1); // the normal workspace tree is back
  }

  void addWorkspaceActionEmitsRequest()
  {
    Sidebar sidebar;
    QSignalSpy spy(&sidebar, &Sidebar::projectAddRequested);
    QAbstractButton *add = nullptr;
    for (QAbstractButton *button : sidebar.findChildren<QAbstractButton *>()) {
      if (button->toolTip() == QStringLiteral("Add workspace folder")) add = button;
    }
    QVERIFY(add);
    add->click();
    QCOMPARE(spy.count(), 1);
  }

  void teamProjectsGroupByIdWithPmFirst()
  {
    Sidebar sidebar;
    sidebar.resize(300, 700);
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));

    const QString folder = QStringLiteral("/tmp/shared-team-folder");
    const auto makeTask = [&folder](const QString &id, const QString &title,
                                    const QString &projectId, const QString &projectTitle,
                                    const QString &roleId) {
      TaskSummary task;
      task.id = id;
      task.title = title;
      task.workspace = folder;
      task.teamProjectId = projectId;
      task.projectTitle = projectTitle;
      task.teamRoleId = roleId;
      return task;
    };
    const TaskSummary alphaJunior = makeTask(QStringLiteral("a-j"), QStringLiteral("Alpha Junior"),
                                             QStringLiteral("team-a"), QStringLiteral("Alpha Team"),
                                             QStringLiteral("junior-a"));
    const TaskSummary alphaPm = makeTask(QStringLiteral("a-pm"), QStringLiteral("Alpha PM"),
                                         QStringLiteral("team-a"), QStringLiteral("Alpha Team"),
                                         QStringLiteral("pm"));
    const TaskSummary betaJunior = makeTask(QStringLiteral("b-j"), QStringLiteral("Beta Junior"),
                                            QStringLiteral("team-b"), QStringLiteral("Beta Team"),
                                            QStringLiteral("junior-b"));
    const TaskSummary betaPm = makeTask(QStringLiteral("b-pm"), QStringLiteral("Beta PM"),
                                        QStringLiteral("team-b"), QStringLiteral("Beta Team"),
                                        QStringLiteral("pm"));
    // Juniors come first in store order; the PM must still render first.
    sidebar.setTasks({alphaJunior, alphaPm, betaJunior, betaPm});
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    // Neither team PM is auto-pinned.
    auto *pinnedHost = sidebar.findChild<QWidget *>(QStringLiteral("pinnedHost"));
    QVERIFY(pinnedHost);
    QVERIFY(pinnedHost->isHidden() || pinnedHost->layout()->count() == 0);

    // Two teams in the same folder stay separate groups (by project id),
    // each a project row titled with the team name.
    QVERIFY(groupHeadByTitle(sidebar, QStringLiteral("Alpha Team")));
    QVERIFY(groupHeadByTitle(sidebar, QStringLiteral("Beta Team")));

    QSignalSpy teamSpy(&sidebar, &Sidebar::teamProjectClicked);
    QVERIFY(clickGroup(sidebar, QStringLiteral("Alpha Team")));
    QCOMPARE(teamSpy.last().at(0).toString(), QStringLiteral("team-a"));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(clickGroup(sidebar, QStringLiteral("Beta Team")));
    QCOMPARE(teamSpy.last().at(0).toString(), QStringLiteral("team-b"));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    QHash<QString, QWidget *> rows;
    for (QWidget *widget : sidebar.findChildren<QWidget *>()) {
      const QVariant id = widget->property("sessionId");
      if (id.isValid()) rows.insert(id.toString(), widget);
    }
    QVERIFY(rows.contains(QStringLiteral("a-pm")));
    QVERIFY(rows.contains(QStringLiteral("a-j")));
    QVERIFY(rows.contains(QStringLiteral("b-pm")));
    QVERIFY(rows.contains(QStringLiteral("b-j")));
    QVERIFY(rows.value(QStringLiteral("a-pm"))->property("isPm").toBool());
    QVERIFY(rows.value(QStringLiteral("b-pm"))->property("isPm").toBool());
    const int alphaPmY = rows.value(QStringLiteral("a-pm"))->mapTo(&sidebar, QPoint(0, 0)).y();
    const int alphaJuniorY = rows.value(QStringLiteral("a-j"))->mapTo(&sidebar, QPoint(0, 0)).y();
    const int betaPmY = rows.value(QStringLiteral("b-pm"))->mapTo(&sidebar, QPoint(0, 0)).y();
    const int betaJuniorY = rows.value(QStringLiteral("b-j"))->mapTo(&sidebar, QPoint(0, 0)).y();
    QVERIFY2(alphaPmY < alphaJuniorY, qPrintable(QStringLiteral("%1 >= %2").arg(alphaPmY).arg(alphaJuniorY)));
    QVERIFY2(betaPmY < betaJuniorY, qPrintable(QStringLiteral("%1 >= %2").arg(betaPmY).arg(betaJuniorY)));

    // A user-pinned PM chat still lands in Pinned (explicit pin only).
    TaskSummary pinnedAlphaPm = alphaPm;
    pinnedAlphaPm.pinned = true;
    sidebar.setTasks({alphaJunior, pinnedAlphaPm, betaJunior, betaPm});
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    pinnedHost = sidebar.findChild<QWidget *>(QStringLiteral("pinnedHost"));
    QVERIFY(pinnedHost);
    QCOMPARE(pinnedHost->layout()->count(), 1);
  }

  void projectPinPersistsAndSortsFirst()
  {
    QSettings settings;
    const QVariant oldOrder = settings.value(QStringLiteral("sidebar/projectOrder"));
    const QVariant oldPinned = settings.value(QStringLiteral("sidebar/pinnedProjects"));
    settings.setValue(QStringLiteral("sidebar/projectOrder"),
                      QStringList{QStringLiteral("/tmp/p1"), QStringLiteral("/tmp/p2"),
                                  QStringLiteral("/tmp/p3")});
    settings.remove(QStringLiteral("sidebar/pinnedProjects"));
    settings.sync();

    const auto makeTask = [](const QString &id, const QString &workspace) {
      TaskSummary t;
      t.id = id;
      t.title = id;
      t.workspace = workspace;
      return t;
    };
    const QVector<TaskSummary> tasks{makeTask(QStringLiteral("one"), QStringLiteral("/tmp/p1")),
                                     makeTask(QStringLiteral("two"), QStringLiteral("/tmp/p2")),
                                     makeTask(QStringLiteral("three"), QStringLiteral("/tmp/p3"))};
    {
      Sidebar sidebar;
      sidebar.resize(300, 700);
      sidebar.show();
      QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
      sidebar.setTasks(tasks);
      QCoreApplication::processEvents();
      QVERIFY(!sidebar.isProjectPinned(QStringLiteral("/tmp/p2")));
      sidebar.setProjectPinned(QStringLiteral("/tmp/p2"), true);
      QVERIFY(sidebar.isProjectPinned(QStringLiteral("/tmp/p2")));
      QCoreApplication::processEvents();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      int pinnedIcons = 0;
      for (QWidget *w : sidebar.findChildren<QWidget *>()) {
        if (w->objectName() == QStringLiteral("projectPinIcon") && w->isVisibleTo(&sidebar)) ++pinnedIcons;
      }
      QCOMPARE(pinnedIcons, 1);
    }
    // Fresh Sidebar restores the pin and keeps the pinned project on top.
    {
      Sidebar sidebar;
      sidebar.resize(300, 700);
      sidebar.show();
      QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
      sidebar.setTasks(tasks);
      QCoreApplication::processEvents();
      QVERIFY(sidebar.isProjectPinned(QStringLiteral("/tmp/p2")));
      const auto groupY = [&sidebar](const QString &title) {
        QWidget *head = groupHeadByTitle(sidebar, title);
        return head ? head->mapTo(&sidebar, QPoint(0, 0)).y() : INT_MAX;
      };
      QVERIFY(groupY(QStringLiteral("p2")) < groupY(QStringLiteral("p1")));
      sidebar.setProjectPinned(QStringLiteral("/tmp/p2"), false);
      QVERIFY(!sidebar.isProjectPinned(QStringLiteral("/tmp/p2")));
    }

    if (oldOrder.isValid()) settings.setValue(QStringLiteral("sidebar/projectOrder"), oldOrder);
    else settings.remove(QStringLiteral("sidebar/projectOrder"));
    if (oldPinned.isValid()) settings.setValue(QStringLiteral("sidebar/pinnedProjects"), oldPinned);
    else settings.remove(QStringLiteral("sidebar/pinnedProjects"));
    settings.sync();
  }

  void flatRowsShowMoreAndRename()
  {
    SidebarSettingsGuard guard;
    Sidebar sidebar;
    sidebar.resize(320, 760);
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    const QString workspace = QStringLiteral("/tmp/phase4-dates");
    sidebar.setWorkspace(workspace);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 day = 24LL * 60 * 60 * 1000LL;
    QVector<TaskSummary> tasks;
    for (int i = 0; i < 4; ++i) {
      TaskSummary t;
      t.id = QStringLiteral("d%1").arg(i);
      t.title = QStringLiteral("understand this project %1").arg(i);
      t.workspace = workspace;
      t.updatedAt = now - i * 60000LL;
      if (i == 0) t.preview = QStringLiteral("Latest assistant reply snippet");
      tasks.append(t);
    }
    TaskSummary yesterday;
    yesterday.id = QStringLiteral("d4");
    yesterday.title = QStringLiteral("Yesterday chat");
    yesterday.workspace = workspace;
    yesterday.updatedAt = now - day;
    tasks.append(yesterday);
    TaskSummary earlier;
    earlier.id = QStringLiteral("d5");
    earlier.title = QStringLiteral("Earlier chat");
    earlier.workspace = workspace;
    earlier.updatedAt = now - 4 * day;
    tasks.append(earlier);

    sidebar.setTasks(tasks);
    sidebar.setActiveTask(QStringLiteral("d0"));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    // ZCode task list: flat rows, no date bucket labels.
    QVERIFY(rowWidgetForId(sidebar, QStringLiteral("d0")));
    QVERIFY(sidebar.findChildren<QLabel *>(QStringLiteral("dateBucketLabel")).isEmpty());

    // Every row is one 34px line (32px pill + 1px of air); the selected row
    // no longer grows for a preview second line.
    QWidget *activeRow = rowWidgetForId(sidebar, QStringLiteral("d0"));
    QWidget *otherRow = rowWidgetForId(sidebar, QStringLiteral("d1"));
    QVERIFY(activeRow && otherRow);
    QCOMPARE(activeRow->height(), 34);
    QCOMPARE(otherRow->height(), 34);
    QVERIFY(activeRow->property("hasPreview").toBool());
    QVERIFY(otherRow->property("hasPreview").toBool() == false);

    // 5 shown, then Show more reveals the sixth chat.
    QPushButton *showMore = sidebar.findChild<QPushButton *>(QStringLiteral("showMoreChats"));
    QVERIFY(showMore);
    QVERIFY(showMore->isVisibleTo(&sidebar));
    showMore->click();
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(rowWidgetForId(sidebar, QStringLiteral("d5")));
    QVERIFY(rowWidgetForId(sidebar, QStringLiteral("d5"))->isVisibleTo(&sidebar));
    QVERIFY(!sidebar.findChild<QPushButton *>(QStringLiteral("showMoreChats")) ||
            !sidebar.findChild<QPushButton *>(QStringLiteral("showMoreChats"))->isVisibleTo(&sidebar));

    // Inline rename via F2 on the selected row.
    QSignalSpy renameSpy(&sidebar, &Sidebar::taskRenamed);
    sidebar.setFocus();
    QTest::keyClick(&sidebar, Qt::Key_F2);
    QCoreApplication::processEvents();
    QLineEdit *edit = sidebar.findChild<QLineEdit *>(QStringLiteral("taskRenameEdit"));
    QVERIFY(edit);
    QVERIFY(edit->isVisible());
    edit->setText(QStringLiteral("Renamed chat"));
    QTest::keyClick(edit, Qt::Key_Return);
    QCoreApplication::processEvents();
    QCOMPARE(renameSpy.count(), 1);
    QCOMPARE(renameSpy.first().at(0).toString(), QStringLiteral("d0"));
    QCOMPARE(renameSpy.first().at(1).toString(), QStringLiteral("Renamed chat"));
  }

  void rowWidgetsReusedByIdAcrossStateChanges()
  {
    SidebarSettingsGuard guard;
    Sidebar sidebar;
    sidebar.resize(320, 760);
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    const QString workspace = QStringLiteral("/tmp/phase4-reuse");
    sidebar.setWorkspace(workspace);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    TaskSummary a;
    a.id = QStringLiteral("a");
    a.title = QStringLiteral("A");
    a.workspace = workspace;
    a.updatedAt = now;
    TaskSummary b;
    b.id = QStringLiteral("b");
    b.title = QStringLiteral("B");
    b.workspace = workspace;
    b.updatedAt = now - 5000;
    sidebar.setTasks({a, b});
    sidebar.setActiveTask(QStringLiteral("a"));
    QCoreApplication::processEvents();
    QWidget *rowA = rowWidgetForId(sidebar, QStringLiteral("a"));
    QWidget *rowB = rowWidgetForId(sidebar, QStringLiteral("b"));
    QVERIFY(rowA && rowB);

    // Title + preview change: updated in place without rebuilding rows.
    TaskSummary aChanged = a;
    aChanged.title = QStringLiteral("A renamed");
    aChanged.preview = QStringLiteral("reply preview");
    sidebar.setTasks({aChanged, b});
    QCoreApplication::processEvents();
    QCOMPARE(rowWidgetForId(sidebar, QStringLiteral("a")), rowA);
    QCOMPARE(rowWidgetForId(sidebar, QStringLiteral("b")), rowB);
    QCOMPARE(rowA->toolTip(), QStringLiteral("A renamed"));
    QCOMPARE(rowA->height(), 34);

    // Running change rebuilds structure but reuses the same row widget.
    aChanged.running = true;
    sidebar.setTasks({aChanged, b});
    QCoreApplication::processEvents();
    QCOMPARE(rowWidgetForId(sidebar, QStringLiteral("a")), rowA);
    QCOMPARE(rowA->property("taskStatus").toString(), QStringLiteral("running"));

    // Unpin/stop running, then pin: row moves into Pinned but stays the same widget.
    aChanged.running = false;
    sidebar.setTasks({aChanged, b});
    QCoreApplication::processEvents();
    QCOMPARE(rowWidgetForId(sidebar, QStringLiteral("a")), rowA);
    aChanged.pinned = true;
    sidebar.setTasks({aChanged, b});
    QCoreApplication::processEvents();
    QCOMPARE(rowWidgetForId(sidebar, QStringLiteral("a")), rowA);
    QWidget *pinnedHost = sidebar.findChild<QWidget *>(QStringLiteral("pinnedHost"));
    QVERIFY(pinnedHost && pinnedHost->isAncestorOf(rowA));

    // Reorder (new timestamps) keeps row widgets by id.
    aChanged.updatedAt = now - 10000;
    b.updatedAt = now + 1000;
    sidebar.setTasks({aChanged, b});
    QCoreApplication::processEvents();
    QCOMPARE(rowWidgetForId(sidebar, QStringLiteral("a")), rowA);
    QCOMPARE(rowWidgetForId(sidebar, QStringLiteral("b")), rowB);
  }

  void sectionsAbovePinnedReachableNoDuplicates()
  {
    SidebarSettingsGuard guard;
    Sidebar sidebar;
    sidebar.resize(320, 900);
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    const QString workspace = QStringLiteral("/tmp/phase4-sections");
    sidebar.setWorkspace(workspace);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QVector<TaskSummary> tasks;
    auto addTask = [&](const QString &id, int offsetMs) {
      TaskSummary t;
      t.id = id;
      t.title = id;
      t.workspace = workspace;
      t.updatedAt = now - offsetMs;
      tasks.append(t);
      return t;
    };
    TaskSummary running = addTask(QStringLiteral("run"), 1000);
    running.running = true;
    tasks.last() = running;
    TaskSummary approval = addTask(QStringLiteral("appr"), 2000);
    approval.needsApproval = true;
    tasks.last() = approval;
    TaskSummary answer = addTask(QStringLiteral("ans"), 3000);
    answer.needsAnswer = true;
    tasks.last() = answer;
    TaskSummary failed = addTask(QStringLiteral("fail"), 4000);
    failed.failed = true;
    tasks.last() = failed;
    TaskSummary plain = addTask(QStringLiteral("plain"), 5000);
    tasks.last() = plain;
    for (int i = 0; i < 8; ++i) {
      TaskSummary pinned = addTask(QStringLiteral("pin%1").arg(i), 6000 + i * 100);
      pinned.pinned = true;
      tasks.last() = pinned;
    }

    sidebar.setTasks(tasks);
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    QWidget *needsHead = sidebar.findChild<QWidget *>(QStringLiteral("needsYouHead"));
    QWidget *needsHost = sidebar.findChild<QWidget *>(QStringLiteral("needsYouHost"));
    QWidget *runHead = sidebar.findChild<QWidget *>(QStringLiteral("runningHead"));
    QWidget *runHost = sidebar.findChild<QWidget *>(QStringLiteral("runningHost"));
    QWidget *pinnedHost = sidebar.findChild<QWidget *>(QStringLiteral("pinnedHost"));
    QVERIFY(needsHead && needsHost && runHead && runHost && pinnedHost);
    // The current project opens expanded, so its actionable/running chats
    // render under the project row instead of duplicate inbox sections.
    QVERIFY(!needsHead->isVisibleTo(&sidebar));
    QVERIFY(!runHead->isVisibleTo(&sidebar));
    QCOMPARE(pinnedHost->layout()->count(), 8); // all pinned chats reachable

    // Each session id is rendered exactly once across sections/pinned/projects.
    QHash<QString, int> occurrences;
    for (QWidget *widget : sidebar.findChildren<QWidget *>()) {
      const QVariant id = widget->property("sessionId");
      if (id.isValid()) occurrences[id.toString()]++;
    }
    QCOMPARE(occurrences.value(QStringLiteral("run")), 1);
    QCOMPARE(occurrences.value(QStringLiteral("appr")), 1);
    QCOMPARE(occurrences.value(QStringLiteral("ans")), 1);
    QCOMPARE(occurrences.value(QStringLiteral("fail")), 1);
    for (int i = 0; i < 8; ++i)
      QCOMPARE(occurrences.value(QStringLiteral("pin%1").arg(i)), 1);
    QCOMPARE(occurrences.value(QStringLiteral("plain")), 1);

    // Sections hide again when nothing is running / needs attention.
    sidebar.setTasks({plain});
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(!needsHead->isVisibleTo(&sidebar));
    QVERIFY(!runHead->isVisibleTo(&sidebar));
    QVERIFY(!pinnedHost->isVisibleTo(&sidebar));
  }

  void expansionDefaultsPersistChoices()
  {
    SidebarSettingsGuard guard;
    const QString workspace = QStringLiteral("/tmp/phase4-expand");
    TaskSummary task;
    task.id = QStringLiteral("exp1");
    task.title = QStringLiteral("Open me");
    task.workspace = workspace;
    task.updatedAt = QDateTime::currentMSecsSinceEpoch();
    const QVector<TaskSummary> tasks{task};

    {
      Sidebar sidebar;
      sidebar.resize(320, 700);
      sidebar.show();
      QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
      sidebar.setWorkspace(workspace);
      sidebar.setTasks(tasks);
      sidebar.setActiveTask(QStringLiteral("exp1"));
      QCoreApplication::processEvents();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      // Current project + active chat open by default.
      QWidget *row = rowWidgetForId(sidebar, QStringLiteral("exp1"));
      QVERIFY(row && row->isVisibleTo(&sidebar));

      // Collapse and persist the choice.
      QWidget *head = groupHeadFor(sidebar, workspace);
      QVERIFY(head);
      QTest::mouseClick(head, Qt::LeftButton, Qt::NoModifier, head->rect().center());
      QCoreApplication::processEvents();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      QVERIFY(rowWidgetForId(sidebar, QStringLiteral("exp1")) == nullptr ||
              !rowWidgetForId(sidebar, QStringLiteral("exp1"))->isVisibleTo(&sidebar));
    }
    {
      Sidebar sidebar;
      sidebar.resize(320, 700);
      sidebar.show();
      QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
      sidebar.setWorkspace(workspace);
      sidebar.setTasks(tasks);
      sidebar.setActiveTask(QStringLiteral("exp1"));
      QCoreApplication::processEvents();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      // Remembered collapse (explicit choice wins over the default-open rule).
      QVERIFY(rowWidgetForId(sidebar, QStringLiteral("exp1")) == nullptr ||
              !rowWidgetForId(sidebar, QStringLiteral("exp1"))->isVisibleTo(&sidebar));
    }
  }

  void groupHeaderComponentsAndSubagentIndent()
  {
    SidebarSettingsGuard guard;
    Sidebar sidebar;
    sidebar.resize(320, 700);
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    const QString workspace = QStringLiteral("/tmp/phase4-header");
    sidebar.setWorkspace(workspace);
    sidebar.setProjectPinned(workspace, true);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    TaskSummary root;
    root.id = QStringLiteral("root");
    root.title = QStringLiteral("Root chat");
    root.workspace = workspace;
    root.updatedAt = now;
    root.unread = true;
    TaskSummary child;
    child.id = QStringLiteral("child");
    child.title = QStringLiteral("Subagent child");
    child.workspace = workspace;
    child.updatedAt = now - 1000;
    child.parentId = QStringLiteral("root");
    sidebar.setTasks({root, child});
    sidebar.setActiveTask(QStringLiteral("root"));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    QWidget *head = groupHeadFor(sidebar, workspace);
    QVERIFY(head);
    QCOMPARE(head->property("projectPinned").toBool(), true);
    QCOMPARE(head->property("projectStatus").toString(), QStringLiteral("unread"));
    QCOMPARE(head->property("chatCount").toInt(), 2);
    QCOMPARE(head->property("projectCollapsed").toBool(), false);
    QWidget *pin = head->findChild<QWidget *>(QStringLiteral("projectPinIcon"));
    QWidget *dot = head->findChild<QWidget *>(QStringLiteral("projectStatusDot"));
    QAbstractButton *files = head->findChild<QAbstractButton *>(QStringLiteral("projectFilesButton"));
    QAbstractButton *add = head->findChild<QAbstractButton *>(QStringLiteral("projectAddButton"));
    QAbstractButton *menu = head->findChild<QAbstractButton *>(QStringLiteral("projectMenuButton"));
    QVERIFY(pin && pin->isVisibleTo(&sidebar));
    // ZCode only marks closed projects: the status dot waits until the row
    // collapses (open rows carry their own status slots).
    QVERIFY(dot && !dot->isVisibleTo(&sidebar));
    QCOMPARE(dot->property("status").toString(), QStringLiteral("unread"));
    QVERIFY(files && add && menu);
    QVERIFY(!files->isVisibleTo(&sidebar));
    QVERIFY(!add->isVisibleTo(&sidebar));
    QVERIFY(!menu->isVisibleTo(&sidebar));
    QEnterEvent enter(QPointF(5, 5), QPointF(5, 5), QPointF(5, 5));
    QCoreApplication::sendEvent(head, &enter);
    QCoreApplication::processEvents();
    QVERIFY(files->isVisibleTo(&sidebar));
    QVERIFY(add->isVisibleTo(&sidebar));
    QVERIFY(menu->isVisibleTo(&sidebar));
    QEvent leave(QEvent::Leave);
    QCoreApplication::sendEvent(head, &leave);
    QCoreApplication::processEvents();
    QVERIFY(!files->isVisibleTo(&sidebar));
    QVERIFY(!add->isVisibleTo(&sidebar));
    QVERIFY(!menu->isVisibleTo(&sidebar));

    // Subagent children indent one step under their parent chat.
    QWidget *rootRow = rowWidgetForId(sidebar, QStringLiteral("root"));
    QWidget *childRow = rowWidgetForId(sidebar, QStringLiteral("child"));
    QVERIFY(rootRow && childRow);
    QCOMPARE(rootRow->property("treeDepth").toInt(), 0);
    QCOMPARE(childRow->property("treeDepth").toInt(), 1);

    // Collapsing the project hides its rows and surfaces the status dot.
    QTest::mouseClick(head, Qt::LeftButton, Qt::NoModifier, QPoint(60, head->height() / 2));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QWidget *closedHead = groupHeadFor(sidebar, workspace);
    QVERIFY(closedHead);
    QCOMPARE(closedHead->property("projectCollapsed").toBool(), true);
    QWidget *closedDot = closedHead->findChild<QWidget *>(QStringLiteral("projectStatusDot"));
    QVERIFY(closedDot && closedDot->isVisibleTo(&sidebar));
    QVERIFY(rowWidgetForId(sidebar, QStringLiteral("root")) == nullptr
            || !rowWidgetForId(sidebar, QStringLiteral("root"))->isVisibleTo(&sidebar));
  }

  void lastProjectScrollsAboveAccountRow()
  {
    SidebarSettingsGuard guard;
    Sidebar sidebar;
    sidebar.resize(320, 420);
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    sidebar.setWorkspace(QStringLiteral("/tmp/phase4-top"));
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QVector<TaskSummary> tasks;
    for (int i = 0; i < 18; ++i) {
      TaskSummary task;
      task.id = QStringLiteral("scroll%1").arg(i);
      task.title = QStringLiteral("Chat %1").arg(i);
      task.workspace = QStringLiteral("/tmp/phase4-proj%1").arg(i);
      task.updatedAt = now - i * 1000;
      tasks.append(task);
    }
    sidebar.setTasks(tasks);
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    QScrollArea *scroll = sidebar.findChild<QScrollArea *>();
    QVERIFY(scroll);
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QScrollBar *bar = scroll->verticalScrollBar();
    QVERIFY(bar->maximum() > 0);
    bar->setValue(bar->maximum());
    QCoreApplication::processEvents();
    QWidget *lastProject = groupHeadFor(sidebar, QStringLiteral("/tmp/phase4-proj17"));
    QWidget *account = sidebar.profileRowWidget();
    QVERIFY(lastProject && account);
    const QPoint viewportBottom =
        lastProject->mapTo(scroll->viewport(), QPoint(0, lastProject->height()));
    QVERIFY2(viewportBottom.y() <= scroll->viewport()->height(),
             qPrintable(QStringLiteral("last project bottom %1 > viewport %2")
                            .arg(viewportBottom.y()).arg(scroll->viewport()->height())));
    const int lastBottomInSidebar =
        lastProject->mapTo(&sidebar, QPoint(0, lastProject->height())).y();
    const int accountTopInSidebar = account->mapTo(&sidebar, QPoint(0, 0)).y();
    QVERIFY2(lastBottomInSidebar <= accountTopInSidebar + 1,
             qPrintable(QStringLiteral("last project bottom %1 > account top %2")
                            .arg(lastBottomInSidebar).arg(accountTopInSidebar)));
  }

  void teamFolderClickEmitsTeamProjectClicked()
  {
    Sidebar sidebar;
    sidebar.resize(300, 600);
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));

    TaskSummary teamTask;
    teamTask.id = QStringLiteral("role-session");
    teamTask.title = QStringLiteral("Junior A");
    teamTask.workspace = QStringLiteral("/tmp/team-ws");
    teamTask.projectTitle = QStringLiteral("test");
    TaskSummary plainTask;
    plainTask.id = QStringLiteral("plain-session");
    plainTask.title = QStringLiteral("Chat");
    plainTask.workspace = QStringLiteral("/tmp/plain-ws");
    sidebar.setTasks({teamTask, plainTask});

    QSignalSpy spy(&sidebar, &Sidebar::teamProjectClicked);

    // Team workspace folder (its project row shows the workspace name):
    // clicking it asks the owner to open the team board.
    QVERIFY(clickGroup(sidebar, QStringLiteral("test")));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.first().at(0).toString(), QStringLiteral("/tmp/team-ws"));

    // Ordinary project rows keep toggle-only behavior (no signal).
    QVERIFY(clickGroup(sidebar, QStringLiteral("plain-ws")));
    QCOMPARE(spy.count(), 1);
  }

  void zcodeLayoutMatchesReference()
  {
    SidebarSettingsGuard guard;
    Sidebar sidebar;
    sidebar.resize(264, 900);
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    sidebar.setWorkspace(QStringLiteral("/tmp/zcode-bproject"));
    sidebar.setProfile(QStringLiteral("Sanjai"), QStringLiteral("Pro plan"), QString());
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const auto make = [&](const QString &id, const QString &title, const QString &workspace,
                          qint64 updated) {
      TaskSummary t;
      t.id = id;
      t.title = title;
      t.workspace = workspace;
      t.updatedAt = updated;
      return t;
    };
    // Actionable chats in a collapsed project keep the Needs you / Running
    // sections populated; the open project's chats nest under its folder.
    TaskSummary running = make(QStringLiteral("run"), QStringLiteral("Long running"),
                               QStringLiteral("/tmp/zcode-other"), now - 60000);
    running.running = true;
    TaskSummary approval = make(QStringLiteral("appr"), QStringLiteral("Needs a decision"),
                                QStringLiteral("/tmp/zcode-other"), now - 120000);
    approval.needsApproval = true;
    TaskSummary pinnedTask = make(QStringLiteral("pin"), QStringLiteral("Keep on top"),
                                  QStringLiteral("/tmp/zcode-readme"), now - 300000);
    pinnedTask.pinned = true;
    const QVector<TaskSummary> tasks{
        make(QStringLiteral("active"), QStringLiteral("i want you to upgrade this theme"),
             QStringLiteral("/tmp/zcode-bproject"), now - 8 * 3600000LL),
        running,
        approval,
        make(QStringLiteral("readme-chat"), QStringLiteral("https://github.com/example/repo"),
             QStringLiteral("/tmp/zcode-readme"), now - 6 * 86400000LL),
        pinnedTask,
        make(QStringLiteral("loose"), QStringLiteral("Reply with exactly one word"), QString(),
             now - 5 * 86400000LL),
    };
    sidebar.setTasks(tasks);
    sidebar.setActiveTask(QStringLiteral("active"));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    const auto at = [&sidebar](QWidget *w) { return w->mapTo(&sidebar, QPoint(0, 0)); };

    // Primary navigation: 32px rows inset 8px, 4px apart, New task first with
    // its shortcut hint on the right, then Inbox, Automations and Team Mode.
    QWidget *navNew = widgetNamed(sidebar, "navNewTask");
    QWidget *navInbox = widgetNamed(sidebar, "navInbox");
    QWidget *navAutomations = widgetNamed(sidebar, "navAutomations");
    QWidget *navTeamMode = widgetNamed(sidebar, "navTeamMode");
    QVERIFY(navNew && navInbox && navAutomations && navTeamMode);
    QCOMPARE(navNew->height(), 32);
    QCOMPARE(at(navNew).x(), 8);
    QCOMPARE(at(navNew).x() + navNew->width(), 264 - 1 - 8);
    QCOMPARE(at(navInbox).y(), at(navNew).y() + 36);
    QCOMPARE(at(navAutomations).y(), at(navNew).y() + 72);
    QCOMPARE(at(navTeamMode).y(), at(navNew).y() + 108);
    QSignalSpy newTaskSpy(&sidebar, &Sidebar::newTaskRequested);
    QSignalSpy teamSpy(&sidebar, &Sidebar::teamRequested);
    static_cast<QAbstractButton *>(navNew)->click();
    static_cast<QAbstractButton *>(navTeamMode)->click();
    QCOMPARE(newTaskSpy.count(), 1);
    QCOMPARE(teamSpy.count(), 1);

    // "Task list" header: 14px title at x=18 with two 24px buttons on the right.
    QLabel *listTitle = sidebar.findChild<QLabel *>(QStringLiteral("taskListTitle"));
    QWidget *searchButton = widgetNamed(sidebar, "taskSearchButton");
    QWidget *optionsButton = widgetNamed(sidebar, "taskListOptionsButton");
    QVERIFY(listTitle && searchButton && optionsButton);
    QCOMPARE(listTitle->text(), QStringLiteral("Task list"));
    // 12px below the last nav row, the hairline, then pt-3 above the header row.
    QCOMPARE(at(listTitle).y(), at(navTeamMode).y() + navTeamMode->height() + 12 + 1 + 12);
    QCOMPARE(at(listTitle).x() + listTitle->contentsMargins().left(), 18);
    QCOMPARE(searchButton->size(), QSize(24, 24));
    QCOMPARE(at(optionsButton).x() + optionsButton->width(), 264 - 1 - 8);

    // Sections top to bottom, each a 28px header: Needs you, Running, Pinned,
    // Projects, Tasks.
    const QStringList order{QStringLiteral("needsYouHead"), QStringLiteral("runningHead"),
                            QStringLiteral("pinnedHead"), QStringLiteral("projectsHead"),
                            QStringLiteral("tasksHead")};
    int lastBottom = at(searchButton).y() + searchButton->height();
    for (const QString &name : order) {
      QWidget *head = widgetNamed(sidebar, name.toLatin1().constData());
      QVERIFY2(head, qPrintable(name));
      QVERIFY(head->isVisibleTo(&sidebar));
      QCOMPARE(head->height(), 28);
      QVERIFY2(at(head).y() >= lastBottom, qPrintable(QStringLiteral("%1 at %2 overlaps %3")
                                                        .arg(name).arg(at(head).y()).arg(lastBottom)));
      lastBottom = at(head).y() + head->height();
    }
    QCOMPARE(widgetNamed(sidebar, "projectsHead")->property("sectionTitle").toString(),
             QStringLiteral("Projects"));
    QCOMPARE(widgetNamed(sidebar, "tasksHead")->property("sectionTitle").toString(),
             QStringLiteral("Tasks"));
    QCOMPARE(widgetNamed(sidebar, "needsYouHead")->property("sectionTitle").toString(),
             QStringLiteral("Needs you"));

    // Chat rows: one 34px line each (32px pill + 1px of air), five visible.
    QCOMPARE(visibleChatRows(sidebar), 5);
    for (QWidget *widget : sidebar.findChildren<QWidget *>()) {
      if (!widget->property("sessionId").isValid() || !widget->isVisibleTo(&sidebar)) continue;
      QCOMPARE(widget->height(), 34);
      // Rows sit inside the 8px inset; the active project's chats are nested.
      QVERIFY(at(widget).x() >= 8);
    }

    // Project rows are 32px, full width; the current one is expanded and the
    // other one collapsed.
    QWidget *bproject = groupHeadByTitle(sidebar, QStringLiteral("zcode-bproject"));
    QWidget *readme = groupHeadByTitle(sidebar, QStringLiteral("zcode-readme"));
    QVERIFY(bproject && readme);
    QCOMPARE(bproject->height(), 32);
    QCOMPARE(readme->height(), 32);
    QCOMPARE(bproject->property("projectCollapsed").toBool(), false);
    QCOMPARE(readme->property("projectCollapsed").toBool(), true);
    QVERIFY(at(bproject).y() < at(rowWidgetForId(sidebar, QStringLiteral("active"))).y());
    QVERIFY(rowWidgetForId(sidebar, QStringLiteral("readme-chat")) == nullptr
            || !rowWidgetForId(sidebar, QStringLiteral("readme-chat"))->isVisibleTo(&sidebar));

    // Account footer: profile row 16px from the left edge, collapse and
    // settings buttons flush with the 12px right inset.
    QWidget *settings = widgetNamed(sidebar, "sidebarSettingsButton");
    QWidget *collapse = widgetNamed(sidebar, "sidebarCollapseButton");
    QWidget *profile = sidebar.profileRowWidget();
    QVERIFY(settings && collapse && profile);
    QCOMPARE(at(profile).x(), 16);
    QCOMPARE(at(settings).x() + settings->width(), 264 - 1 - 12);
    // Centred on the 36px profile row: 16px padding + 4px.
    QCOMPARE(at(settings).y() + settings->height(), sidebar.height() - 16 - 4);
    QVERIFY(at(collapse).x() + collapse->width() < at(settings).x());
    QSignalSpy collapseSpy(&sidebar, &Sidebar::collapseRequested);
    QSignalSpy settingsSpy(&sidebar, &Sidebar::settingsRequested);
    static_cast<QAbstractButton *>(collapse)->click();
    static_cast<QAbstractButton *>(settings)->click();
    QCOMPARE(collapseSpy.count(), 1);
    QCOMPARE(settingsSpy.count(), 1);
  }

  void taskRowLeadingSlotFollowsStatus()
  {
    SidebarSettingsGuard guard;
    Sidebar sidebar;
    sidebar.resize(300, 600);
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    // Open the project so its idle chat renders as a row too.
    sidebar.setWorkspace(QStringLiteral("/tmp/leading"));
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const auto make = [&](const QString &id) {
      TaskSummary t;
      t.id = id;
      t.title = id;
      t.workspace = QStringLiteral("/tmp/leading");
      t.updatedAt = now;
      return t;
    };
    TaskSummary run = make(QStringLiteral("run"));
    run.running = true;
    TaskSummary approval = make(QStringLiteral("approval"));
    approval.needsApproval = true;
    TaskSummary answer = make(QStringLiteral("answer"));
    answer.needsAnswer = true;
    TaskSummary failed = make(QStringLiteral("failed"));
    failed.failed = true;
    TaskSummary unread = make(QStringLiteral("unread"));
    unread.unread = true;
    sidebar.setTasks({run, approval, answer, failed, unread, make(QStringLiteral("idle"))});
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    // The expanded project caps at 5 rows; reveal the hidden sixth chat.
    if (QPushButton *showMore = sidebar.findChild<QPushButton *>(QStringLiteral("showMoreChats"))) {
      showMore->click();
      QCoreApplication::processEvents();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    // ZCode leading slot: spinner while loading, then status dots, empty when idle.
    QCOMPARE(rowWidgetForId(sidebar, QStringLiteral("run"))->property("leading").toString(),
             QStringLiteral("loading"));
    QCOMPARE(rowWidgetForId(sidebar, QStringLiteral("unread"))->property("leading").toString(),
             QStringLiteral("unread"));
    QCOMPARE(rowWidgetForId(sidebar, QStringLiteral("approval"))->property("leading").toString(),
             QStringLiteral("approval"));
    QCOMPARE(rowWidgetForId(sidebar, QStringLiteral("answer"))->property("leading").toString(),
             QStringLiteral("answer"));
    QCOMPARE(rowWidgetForId(sidebar, QStringLiteral("failed"))->property("leading").toString(),
             QStringLiteral("failed"));
    QCOMPARE(rowWidgetForId(sidebar, QStringLiteral("idle"))->property("leading").toString(),
             QStringLiteral("none"));
  }

  void headerSearchTogglesInlineField()
  {
    Sidebar sidebar;
    sidebar.resize(300, 700);
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    QWidget *row = widgetNamed(sidebar, "taskSearchRow");
    QLineEdit *search = searchFieldWithPlaceholder(sidebar, QStringLiteral("Search chats"));
    QAbstractButton *button = qobject_cast<QAbstractButton *>(widgetNamed(sidebar, "taskSearchButton"));
    QVERIFY(row && search && button);

    // Hidden until the header's search button reveals it.
    QVERIFY(!row->isVisibleTo(&sidebar));
    button->click();
    QCoreApplication::processEvents();
    QVERIFY(row->isVisibleTo(&sidebar));

    // Escape closes an empty field...
    QTest::keyClick(search, Qt::Key_Escape);
    QCoreApplication::processEvents();
    QVERIFY(!row->isVisibleTo(&sidebar));

    // ...and clears a field that holds a query, keeping it open.
    button->click();
    search->setText(QStringLiteral("needle"));
    QTest::keyClick(search, Qt::Key_Escape);
    QCoreApplication::processEvents();
    QVERIFY(search->text().isEmpty());
    QVERIFY(row->isVisibleTo(&sidebar));
  }

  void listOptionsMenuDrivesListActions()
  {
    SidebarSettingsGuard guard;
    Sidebar sidebar;
    sidebar.resize(320, 900);
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    sidebar.setWorkspace(QStringLiteral("/tmp/zcode-options"));
    sidebar.setActiveTask(QStringLiteral("c0"));
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QVector<TaskSummary> tasks;
    for (int i = 0; i < 7; ++i) {
      TaskSummary t;
      t.id = QStringLiteral("c%1").arg(i);
      t.title = QStringLiteral("Chat %1").arg(i);
      t.workspace = QStringLiteral("/tmp/zcode-options");
      t.updatedAt = now - i * 1000;
      tasks.append(t);
    }
    sidebar.setTasks(tasks);
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(visibleChatRows(sidebar), 5);

    // The old Workspaces header now lives in the Task list options menu.
    QAbstractButton *options =
        qobject_cast<QAbstractButton *>(widgetNamed(sidebar, "taskListOptionsButton"));
    QVERIFY(options);
    options->click();
    QCoreApplication::processEvents();
    QVERIFY(sidebarMenuHasItem(sidebar, QStringLiteral("Switch workspace…")));
    QVERIFY(sidebarMenuHasItem(sidebar, QStringLiteral("Add workspace folder…")));
    QVERIFY(sidebarMenuHasItem(sidebar, QStringLiteral("Search chats")));
    QVERIFY(sidebarMenuHasItem(sidebar, QStringLiteral("Search everything")));
    QVERIFY(sidebarMenuHasItem(sidebar, QStringLiteral("Project files")));
    QVERIFY(sidebarMenuHasItem(sidebar, QStringLiteral("Show all chats")));

    QSignalSpy switchSpy(&sidebar, &Sidebar::projectSwitchRequested);
    QSignalSpy settingsSpy(&sidebar, &Sidebar::settingsRequested);
    QVERIFY(invokeSidebarMenuItem(sidebar, QStringLiteral("Show all chats")));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCOMPARE(visibleChatRows(sidebar), 7);
    // Running an item closes the menu; reopen it for the next action.
    const auto reopen = [&] {
      options->click();
      QCoreApplication::processEvents();
    };
    reopen();
    QVERIFY(invokeSidebarMenuItem(sidebar, QStringLiteral("Switch workspace…")));
    reopen();
    QVERIFY(invokeSidebarMenuItem(sidebar, QStringLiteral("Settings")));
    QCOMPARE(switchSpy.count(), 1);
    QCOMPARE(settingsSpy.count(), 1);

    reopen();
    QVERIFY(sidebarMenuHasItem(sidebar, QStringLiteral("Show fewer chats")));
    QVERIFY(sidebarMenuHasItem(sidebar, QStringLiteral("Collapse all projects")));
    QVERIFY(invokeSidebarMenuItem(sidebar, QStringLiteral("Collapse all projects")));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QWidget *head = groupHeadFor(sidebar, QStringLiteral("/tmp/zcode-options"));
    QVERIFY(head && head->property("projectCollapsed").toBool());
    QVERIFY(!sidebar.findChild<QWidget *>(QStringLiteral("showMoreChats"))
            || !sidebar.findChild<QWidget *>(QStringLiteral("showMoreChats"))->isVisibleTo(&sidebar));
  }

  void projectRowFilesActionOpensFilesView()
  {
    SidebarSettingsGuard guard;
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    Sidebar sidebar;
    sidebar.resize(320, 700);
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    sidebar.setWorkspace(dir.path());
    TaskSummary task;
    task.id = QStringLiteral("files-chat");
    task.title = QStringLiteral("Chat");
    task.workspace = dir.path();
    sidebar.setTasks({task});
    sidebar.setActiveTask(QStringLiteral("files-chat"));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    // Only the current project offers "Project files"; it swaps the task list
    // for the file tree and a back arrow returns to the list.
    QWidget *head = groupHeadFor(sidebar, dir.path());
    QVERIFY(head);
    QAbstractButton *files = head->findChild<QAbstractButton *>(QStringLiteral("projectFilesButton"));
    QVERIFY(files);
    QVERIFY(!files->isVisibleTo(&sidebar));
    QEnterEvent enter(QPointF(5, 5), QPointF(5, 5), QPointF(5, 5));
    QCoreApplication::sendEvent(head, &enter);
    QCoreApplication::processEvents();
    QVERIFY(files->isVisibleTo(&sidebar));
    files->click();
    QCOMPARE(sidebar.view(), QStringLiteral("files"));
    QVERIFY(widgetNamed(sidebar, "taskListHead")->isHidden());
    QAbstractButton *back = qobject_cast<QAbstractButton *>(widgetNamed(sidebar, "filesBackButton"));
    QVERIFY(back);
    back->click();
    QCOMPARE(sidebar.view(), QStringLiteral("tasks"));
    QVERIFY(!widgetNamed(sidebar, "taskListHead")->isHidden());
  }

  void automationsNavRowTogglesBackToTasks()
  {
    Sidebar sidebar;
    QAbstractButton *nav = qobject_cast<QAbstractButton *>(widgetNamed(sidebar, "navAutomations"));
    QVERIFY(nav);
    QSignalSpy requested(&sidebar, &Sidebar::automationsRequested);
    nav->click();
    // The owner decides whether to open the Automations view.
    QCOMPARE(requested.count(), 1);
    QCOMPARE(sidebar.view(), QStringLiteral("tasks"));

    sidebar.setView(QStringLiteral("automations"));
    nav->click();
    // A second click on the open view returns to the task list.
    QCOMPARE(sidebar.view(), QStringLiteral("tasks"));
    QCOMPARE(requested.count(), 1);
  }
};

QTEST_MAIN(TestSidebar)
#include "test_sidebar.moc"
