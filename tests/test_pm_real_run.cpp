#include <QEventLoop>
#include <QTimer>
#include <QTemporaryDir>
#include <QTest>
#include "core/conversationstore.h"
#include "core/settings.h"
#include "team/TeamRunner.h"
#include "ui/modelcatalog.h"
#include "ui/modelpickerdata.h"
using namespace lazycoder;
class PmRealRunTest : public QObject {
  Q_OBJECT
private slots:
  void realRun() {
    QTemporaryDir dataDir, storeDir, workspace;
    QVERIFY(dataDir.isValid() && storeDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
    ConversationStore store(storeDir.path());
    store.load();
    AppSettings live = AppSettings::load(paths::settingsFile());
    ModelCatalog catalog;
    TeamRunner runner(&store, &live, &catalog);
    QVector<Role> roles = RoleStore::defaults();
    for (Role& r : roles) { /* keep saved model */ }
    runner.syncRoles(roles);
    QString err;
    QVERIFY(runner.createProject(QStringLiteral("test"), workspace.path(), QStringLiteral("prompt"), &err));
    int before = runner.tickets().size();
    runner.submitPmMessage(QStringLiteral("hello, what is the status?"));
    QEventLoop loop;
    QTimer timer; timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    // wait until pm not running or timeout
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&]() {
      if (!runner.roleRunning(QStringLiteral("pm"))) loop.quit();
    });
    poll.start(500);
    timer.start(60000);
    loop.exec();
    poll.stop();
    qInfo() << "PM real run: tickets before=" << before << "after=" << runner.tickets().size();
    qInfo() << "PM session messages=" << (runner.roleSession(QStringLiteral("pm")) ? runner.roleSession(QStringLiteral("pm"))->messages.size() : 0);
  }
};
QTEST_MAIN(PmRealRunTest)
#include "test_pm_real_run.moc"
