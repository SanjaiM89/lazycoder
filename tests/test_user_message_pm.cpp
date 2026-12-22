#include <QTemporaryDir>
#include <QTest>
#include "core/conversationstore.h"
#include "core/settings.h"
#include "team/TeamRunner.h"
#include "ui/modelcatalog.h"
#include "ui/modelpickerdata.h"
using namespace lazycoder;
class UserMessagePmTest : public QObject {
  Q_OBJECT
private slots:
  void goesToPmNotWorker() {
    QTemporaryDir dataDir, storeDir, workspace;
    QVERIFY(dataDir.isValid() && storeDir.isValid() && workspace.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
    ConversationStore store(storeDir.path());
    store.load();
    AppSettings live;
    live.agentEngine = QStringLiteral("local");
    ModelCatalog catalog;
    TeamRunner runner(&store, &live, &catalog);
    QVector<Role> roles = RoleStore::defaults();
    for (Role& r : roles) { r.modelId = QStringLiteral("opencode/fake-free"); r.modelLabel = QStringLiteral("opencode/fake-free"); }
    runner.syncRoles(roles);
    QString err;
    QVERIFY(runner.createProject(QStringLiteral("test"), workspace.path(), QStringLiteral("prompt"), &err));
    runner.submitProjectPrompt(QStringLiteral("hello"));
    QCOMPARE(runner.tickets().size(), 0);
  }
};
QTEST_MAIN(UserMessagePmTest)
#include "test_user_message_pm.moc"
