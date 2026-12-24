#include "ui/sidebar.h"
#include "ui/filetree.h"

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
    // DSH frame geometry: 280px default, 264px minimum, 420px maximum.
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

    // Two teams in the same folder stay separate groups (by project id).
    bool sawAlpha = false;
    bool sawBeta = false;
    for (QLabel *label : sidebar.findChildren<QLabel *>()) {
      if (label->text() == QStringLiteral("Alpha Team")) sawAlpha = true;
      if (label->text() == QStringLiteral("Beta Team")) sawBeta = true;
    }
    QVERIFY(sawAlpha);
    QVERIFY(sawBeta);

    QSignalSpy teamSpy(&sidebar, &Sidebar::teamProjectClicked);
    const auto clickGroup = [&sidebar](const QString &title) {
      for (QLabel *label : sidebar.findChildren<QLabel *>()) {
        if (label->text() == title) {
          QTest::mouseClick(label, Qt::LeftButton);
          return true;
        }
      }
      return false;
    };
    QVERIFY(clickGroup(QStringLiteral("Alpha Team")));
    QCOMPARE(teamSpy.last().at(0).toString(), QStringLiteral("team-a"));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(clickGroup(QStringLiteral("Beta Team")));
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
        for (QLabel *label : sidebar.findChildren<QLabel *>()) {
          if (label->text() == title) return label->mapTo(&sidebar, QPoint(0, 0)).y();
        }
        return INT_MAX;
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

  void dateBucketsPreviewShowMoreRenameAndRowReuse()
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

    // Current project + active chat open by default; date sections appear.
    QVERIFY(rowWidgetForId(sidebar, QStringLiteral("d0")));
    QVERIFY(rowWidgetForId(sidebar, QStringLiteral("d5")) == nullptr ||
            !rowWidgetForId(sidebar, QStringLiteral("d5"))->isVisibleTo(&sidebar));
    bool sawToday = false;
    bool sawYesterday = false;
    for (QLabel *label : sidebar.findChildren<QLabel *>(QStringLiteral("dateBucketLabel"))) {
      if (label->text() == QStringLiteral("Today") && label->isVisibleTo(&sidebar)) sawToday = true;
      if (label->text() == QStringLiteral("Yesterday") && label->isVisibleTo(&sidebar)) sawYesterday = true;
    }
    QVERIFY(sawToday);
    QVERIFY(sawYesterday);

    // Selected row grows to show the dim preview second line; ordinary row stays 29px.
    QWidget *activeRow = rowWidgetForId(sidebar, QStringLiteral("d0"));
    QWidget *otherRow = rowWidgetForId(sidebar, QStringLiteral("d1"));
    QVERIFY(activeRow && otherRow);
    QCOMPARE(activeRow->height(), 44);
    QCOMPARE(otherRow->height(), 29);
    QVERIFY(activeRow->property("hasPreview").toBool());
    QVERIFY(otherRow->property("hasPreview").toBool() == false);

    // 5 shown, then Show more reveals the remaining chat and Earlier section.
    QPushButton *showMore = sidebar.findChild<QPushButton *>(QStringLiteral("showMoreChats"));
    QVERIFY(showMore);
    QVERIFY(showMore->isVisibleTo(&sidebar));
    showMore->click();
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(rowWidgetForId(sidebar, QStringLiteral("d5")));
    QVERIFY(rowWidgetForId(sidebar, QStringLiteral("d5"))->isVisibleTo(&sidebar));
    bool sawEarlier = false;
    for (QLabel *label : sidebar.findChildren<QLabel *>(QStringLiteral("dateBucketLabel"))) {
      if (label->text() == QStringLiteral("Earlier") && label->isVisibleTo(&sidebar)) sawEarlier = true;
    }
    QVERIFY(sawEarlier);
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
    QCOMPARE(rowA->height(), 44);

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
    QVERIFY(needsHead->isVisibleTo(&sidebar));
    QCOMPARE(needsHost->layout()->count(), 3);
    QVERIFY(runHead->isVisibleTo(&sidebar));
    QCOMPARE(runHost->layout()->count(), 1);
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

  void groupHeaderComponentsAndSubagentTreeLines()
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
    QWidget *pin = head->findChild<QWidget *>(QStringLiteral("projectPinIcon"));
    QWidget *dot = head->findChild<QWidget *>(QStringLiteral("projectStatusDot"));
    QWidget *count = head->findChild<QWidget *>(QStringLiteral("projectCount"));
    QAbstractButton *add = head->findChild<QAbstractButton *>(QStringLiteral("projectAddButton"));
    QAbstractButton *menu = head->findChild<QAbstractButton *>(QStringLiteral("projectMenuButton"));
    QVERIFY(pin && pin->isVisibleTo(&sidebar));
    QVERIFY(dot && dot->isVisibleTo(&sidebar));
    QCOMPARE(dot->property("status").toString(), QStringLiteral("unread"));
    QVERIFY(count && count->isVisibleTo(&sidebar));
    QVERIFY(add && menu);
    QVERIFY(!add->isVisibleTo(&sidebar));
    QVERIFY(!menu->isVisibleTo(&sidebar));
    QEnterEvent enter(QPointF(5, 5), QPointF(5, 5), QPointF(5, 5));
    QCoreApplication::sendEvent(head, &enter);
    QCoreApplication::processEvents();
    QVERIFY(add->isVisibleTo(&sidebar));
    QVERIFY(menu->isVisibleTo(&sidebar));
    QEvent leave(QEvent::Leave);
    QCoreApplication::sendEvent(head, &leave);
    QCoreApplication::processEvents();
    QVERIFY(!add->isVisibleTo(&sidebar));
    QVERIFY(!menu->isVisibleTo(&sidebar));

    // Tree lines/indent only for real subagent children.
    QWidget *rootRow = rowWidgetForId(sidebar, QStringLiteral("root"));
    QWidget *childRow = rowWidgetForId(sidebar, QStringLiteral("child"));
    QVERIFY(rootRow && childRow);
    QCOMPARE(rootRow->property("treeDepth").toInt(), 0);
    QCOMPARE(childRow->property("treeDepth").toInt(), 1);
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

    const auto clickGroupLabel = [&sidebar](const QString &text) {
      for (QLabel *label : sidebar.findChildren<QLabel *>()) {
        if (label->text() == text) {
          QTest::mouseClick(label, Qt::LeftButton);
          return true;
        }
      }
      return false;
    };

    // Team workspace folder (its group title is the workspace name):
    // clicking it asks the owner to open the team board.
    QVERIFY(clickGroupLabel(QStringLiteral("test")));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.first().at(0).toString(), QStringLiteral("/tmp/team-ws"));

    // Ordinary project folders keep toggle-only behavior (no signal).
    QVERIFY(clickGroupLabel(QStringLiteral("plain-ws")));
    QCOMPARE(spy.count(), 1);
  }
};

QTEST_MAIN(TestSidebar)
#include "test_sidebar.moc"
