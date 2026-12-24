#include "ui/sidebar.h"
#include "ui/filetree.h"

#include <QtTest>

#include <QAbstractButton>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <climits>
#include <QSettings>
#include <QCoreApplication>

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
