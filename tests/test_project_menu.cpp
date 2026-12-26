#include "core/conversationstore.h"
#include "core/paths.h"
#include "team/TeamProjects.h"
#include "ui/glasscontextmenu.h"
#include "ui/mainwindow.h"
#include "ui/sidebar.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPushButton>
#include <QLabel>
#include <QTest>
#include <QTemporaryDir>

using namespace lazycoder;

namespace {

bool invokeMenuItem(MainWindow &window, const QString &label)
{
  const QList<ContextMenu *> menus = window.findChildren<ContextMenu *>();
  for (int m = menus.size() - 1; m >= 0; --m) {
    ContextMenu *menu = menus.at(m);
    for (const GlassMenuItem &item : menu->items()) {
      if (item.label == label && item.onSelect) {
        auto run = item.onSelect;
        run();
        return true;
      }
    }
  }
  return false;
}

bool visibleMenuHasItem(MainWindow &window, const QString &label)
{
  const QList<ContextMenu *> menus = window.findChildren<ContextMenu *>();
  for (int m = menus.size() - 1; m >= 0; --m) {
    for (const GlassMenuItem &item : menus.at(m)->items())
      if (item.label == label) return true;
  }
  return false;
}

void triggerProjectMenu(Sidebar *sidebar, const QString &key)
{
  QMetaObject::invokeMethod(sidebar, "projectMenuRequested", Qt::DirectConnection,
                            Q_ARG(QString, key), Q_ARG(QPoint, QPoint(80, 120)));
}

} // namespace

class ProjectMenuTest : public QObject {
  Q_OBJECT
private slots:
  void teamProjectsShowOwnPmInsideProjectNotPinned()
  {
    QTemporaryDir dataDir;
    QTemporaryDir workspace;
    QVERIFY(dataDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());

    {
      ConversationStore store(dataDir.path());
      store.load();
      const auto add = [&store, &workspace](const QString &id, const QString &title,
                                            const QString &projectId, const QString &roleId) {
        Session &session = store.create(title, workspace.path(), QStringLiteral("agent"),
                                        QStringLiteral("opencode/iceman-free"));
        session.id = id;
        session.extra[QStringLiteral("teamProjectId")] = projectId;
        session.extra[QStringLiteral("teamRoleId")] = roleId;
      };
      add(QStringLiteral("alpha-junior"), QStringLiteral("Alpha Junior"),
          QStringLiteral("team-alpha"), QStringLiteral("junior-a"));
      add(QStringLiteral("alpha-pm"), QStringLiteral("Alpha PM"),
          QStringLiteral("team-alpha"), QStringLiteral("pm"));
      add(QStringLiteral("beta-junior"), QStringLiteral("Beta Junior"),
          QStringLiteral("team-beta"), QStringLiteral("junior-b"));
      add(QStringLiteral("beta-pm"), QStringLiteral("Beta PM"),
          QStringLiteral("team-beta"), QStringLiteral("pm"));
      store.save();
    }
    TeamProject alpha;
    alpha.id = QStringLiteral("team-alpha");
    alpha.name = QStringLiteral("Alpha Team");
    alpha.folder = workspace.path();
    alpha.stage = 2;
    alpha.roleSessions.insert(QStringLiteral("pm"), QStringLiteral("alpha-pm"));
    alpha.roleSessions.insert(QStringLiteral("junior-a"), QStringLiteral("alpha-junior"));
    TeamProject beta;
    beta.id = QStringLiteral("team-beta");
    beta.name = QStringLiteral("Beta Team");
    beta.folder = workspace.path();
    beta.stage = 2;
    beta.roleSessions.insert(QStringLiteral("pm"), QStringLiteral("beta-pm"));
    beta.roleSessions.insert(QStringLiteral("junior-b"), QStringLiteral("beta-junior"));
    QVERIFY(TeamProjectStore::save({alpha, beta}));
    {
      QFile settings(paths::settingsFile());
      QVERIFY(settings.open(QIODevice::WriteOnly));
      const QJsonObject raw{{QStringLiteral("onboarded"), true},
                            {QStringLiteral("signedIn"), true}};
      settings.write(QJsonDocument(raw).toJson());
    }

    MainWindow window(workspace.path());
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QTest::qWait(100);
    Sidebar *sidebar = window.findChild<Sidebar *>();
    QVERIFY(sidebar);

    auto *pinnedHost = sidebar->findChild<QWidget *>(QStringLiteral("pinnedHost"));
    QVERIFY(pinnedHost);
    QVERIFY2(pinnedHost->isHidden() || pinnedHost->layout()->count() == 0,
             "team PM sessions must not be auto-pinned");

    // Project rows paint their name; find them by title and click the row.
    const auto clickGroup = [sidebar](const QString &title) {
      for (QWidget *widget : sidebar->findChildren<QWidget *>()) {
        if (!widget->property("groupKey").isValid()) continue;
        if (widget->property("projectTitle").toString() == title) {
          QTest::mouseClick(widget, Qt::LeftButton, Qt::NoModifier, QPoint(60, widget->height() / 2));
          return true;
        }
      }
      return false;
    };
    QVERIFY(clickGroup(QStringLiteral("Alpha Team")));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(clickGroup(QStringLiteral("Beta Team")));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    // Projects show five chats then "Show more"; expand any hidden chats in
    // the two team groups before checking the stored PM/junior rows.
    for (int pass = 0; pass < 10; ++pass) {
      QPushButton *more = nullptr;
      for (QPushButton *button :
           sidebar->findChildren<QPushButton *>(QStringLiteral("showMoreChats"))) {
        if (button->isVisibleTo(sidebar)) {
          more = button;
          break;
        }
      }
      if (!more) break;
      more->click();
      QCoreApplication::processEvents();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    QHash<QString, QWidget *> rows;
    for (QWidget *widget : sidebar->findChildren<QWidget *>()) {
      const QVariant id = widget->property("sessionId");
      if (id.isValid()) rows.insert(id.toString(), widget);
    }
    QVERIFY(rows.contains(QStringLiteral("alpha-pm")));
    QVERIFY(rows.contains(QStringLiteral("alpha-junior")));
    QVERIFY(rows.contains(QStringLiteral("beta-pm")));
    QVERIFY(rows.contains(QStringLiteral("beta-junior")));
    QVERIFY(rows.value(QStringLiteral("alpha-pm"))->property("isPm").toBool());
    QVERIFY(rows.value(QStringLiteral("beta-pm"))->property("isPm").toBool());
    QVERIFY(rows.value(QStringLiteral("alpha-pm"))->mapTo(sidebar, QPoint(0, 0)).y()
            < rows.value(QStringLiteral("alpha-junior"))->mapTo(sidebar, QPoint(0, 0)).y());
    QVERIFY(rows.value(QStringLiteral("beta-pm"))->mapTo(sidebar, QPoint(0, 0)).y()
            < rows.value(QStringLiteral("beta-junior"))->mapTo(sidebar, QPoint(0, 0)).y());
  }

  void menuActionsUseClickedProjectRoot()
  {
    QTemporaryDir dataDir;
    QTemporaryDir rootBase;
    QVERIFY(dataDir.isValid() && rootBase.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());

    const QString rootA = rootBase.path() + QStringLiteral("/project-a");
    const QString rootB = rootBase.path() + QStringLiteral("/project-b");
    QVERIFY(QDir().mkpath(rootA));
    QVERIFY(QDir().mkpath(rootB));

    {
      QFile settings(paths::settingsFile());
      QVERIFY(settings.open(QIODevice::WriteOnly));
      const QJsonObject raw{
          {QStringLiteral("onboarded"), true},
          {QStringLiteral("signedIn"), true},
          {QStringLiteral("projectScripts"),
           QJsonObject{{rootA, QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Build A")},
                                                     {QStringLiteral("command"), QStringLiteral("echo a")}}}},
                       {rootB, QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Build B")},
                                                     {QStringLiteral("command"), QStringLiteral("echo b")}}}}}},
      };
      settings.write(QJsonDocument(raw).toJson());
    }
    {
      QFile projects(paths::projectsFile());
      QVERIFY(projects.open(QIODevice::WriteOnly));
      projects.write(QJsonDocument(QJsonObject{{QStringLiteral("projects"),
                                               QJsonArray{rootA, rootB}}}).toJson());
    }

    MainWindow window(rootA);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    Sidebar *sidebar = window.findChild<Sidebar *>();
    QVERIFY(sidebar);

    // Menu opened on project B must show B's script, not the open project's A.
    triggerProjectMenu(sidebar, rootB);
    QCoreApplication::processEvents();
    QVERIFY2(visibleMenuHasItem(window, QStringLiteral("Build B")),
             "project menu did not show the clicked project's script");
    QVERIFY(!visibleMenuHasItem(window, QStringLiteral("Build A")));
    QVERIFY(visibleMenuHasItem(window, QStringLiteral("Pin project")));

    // Pin project toggles the clicked project and flips the menu label.
    QVERIFY(invokeMenuItem(window, QStringLiteral("Pin project")));
    QVERIFY(sidebar->isProjectPinned(rootB));
    QCOMPARE(window.findChildren<ContextMenu *>().size() > 0, true);
    triggerProjectMenu(sidebar, rootB);
    QCoreApplication::processEvents();
    QVERIFY(visibleMenuHasItem(window, QStringLiteral("Unpin project")));
    QVERIFY(invokeMenuItem(window, QStringLiteral("Unpin project")));
    QVERIFY(!sidebar->isProjectPinned(rootB));

    // Closing project B (not the open one) removes B from recents and must
    // not touch the open project's workspace state / close dialog.
    triggerProjectMenu(sidebar, rootB);
    QCoreApplication::processEvents();
    QVERIFY(invokeMenuItem(window, QStringLiteral("Close project")));
    QCoreApplication::processEvents();
    QFile projects(paths::projectsFile());
    QVERIFY(projects.open(QIODevice::ReadOnly));
    const QStringList remaining = [&projects] {
      QStringList out;
      for (const QJsonValue &v : QJsonDocument::fromJson(projects.readAll()).object()
                                     .value(QStringLiteral("projects")).toArray())
        if (v.isString()) out << v.toString();
      return out;
    }();
    QVERIFY2(!remaining.contains(rootB), qPrintable(remaining.join(QStringLiteral(","))));
    QVERIFY2(remaining.contains(rootA), qPrintable(remaining.join(QStringLiteral(","))));
  }
};

QTEST_MAIN(ProjectMenuTest)
#include "test_project_menu.moc"
