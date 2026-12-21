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
