#include "ui/projectswitcher.h"

#include <QtTest>

#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTemporaryDir>

using namespace lazycoder;

namespace {

int visibleRows(QListWidget *list)
{
  int visible = 0;
  for (int row = 0; row < list->count(); ++row) {
    if (!list->item(row)->isHidden()) ++visible;
  }
  return visible;
}

} // namespace

class TestProjectSwitcher : public QObject {
  Q_OBJECT
private slots:
  void listsWorkspacesAndChecksCurrent()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    for (const char *name : {"alpha", "beta", "gamma"}) QVERIFY(QDir(dir.path()).mkpath(QString::fromLatin1(name)));
    const QString alpha = dir.path() + QStringLiteral("/alpha");
    const QString beta = dir.path() + QStringLiteral("/beta");
    const QString gamma = dir.path() + QStringLiteral("/gamma");

    ProjectSwitcher switcher({alpha, beta, gamma}, beta);
    switcher.show();
    QVERIFY(QTest::qWaitForWindowExposed(&switcher));

    auto *list = switcher.findChild<QListWidget *>();
    QVERIFY(list);
    QCOMPARE(list->count(), 3);
    QVERIFY(list->currentItem());
    QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), beta);
    QCOMPARE(switcher.chosen(), beta);
    QVERIFY(!switcher.wantsAddWorkspace());
    QVERIFY(switcher.removed().isEmpty());

    const QPixmap shot = switcher.grab();
    QVERIFY(!shot.isNull());
    shot.save(QStringLiteral("/tmp/opencode/project-switcher.png"));
  }

  void searchFiltersByTitleAndPath()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    for (const char *name : {"alpha", "beta", "gamma"}) QVERIFY(QDir(dir.path()).mkpath(QString::fromLatin1(name)));
    ProjectSwitcher switcher({dir.path() + QStringLiteral("/alpha"),
                              dir.path() + QStringLiteral("/beta"),
                              dir.path() + QStringLiteral("/gamma")},
                             QString());
    switcher.show();
    QVERIFY(QTest::qWaitForWindowExposed(&switcher));
    auto *list = switcher.findChild<QListWidget *>();
    auto *search = switcher.findChild<QLineEdit *>();
    QVERIFY(list);
    QVERIFY(search);

    search->setText(QStringLiteral("gam"));
    QCOMPARE(visibleRows(list), 1);

    // Every row shares the parent path, so a path query keeps all three.
    search->setText(dir.path());
    QCOMPARE(visibleRows(list), 3);

    search->setText(QStringLiteral("no-such-workspace"));
    QCOMPARE(visibleRows(list), 0);
    bool sawEmpty = false;
    for (QLabel *label : switcher.findChildren<QLabel *>()) {
      if (label->text() == QStringLiteral("No matching workspaces") && label->isVisibleTo(&switcher))
        sawEmpty = true;
    }
    QVERIFY(sawEmpty);

    search->clear();
    QCOMPARE(visibleRows(list), 3);
  }

  void addWorkspaceAcceptsTheDialog()
  {
    ProjectSwitcher switcher({QStringLiteral("/tmp/one")}, QString());
    auto *add = switcher.findChild<QPushButton *>(QStringLiteral("addWorkspace"));
    QVERIFY(add);
    add->click();
    QVERIFY(switcher.wantsAddWorkspace());
    QCOMPARE(switcher.result(), int(QDialog::Accepted));
  }
};

QTEST_MAIN(TestProjectSwitcher)
#include "test_projectswitcher.moc"
