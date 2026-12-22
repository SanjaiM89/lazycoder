#include <QTest>
#include "team/SupermemoryClient.h"
using namespace lazycoder::team;
class SupermemoryOfflineTest : public QObject {
  Q_OBJECT
private slots:
  void fallsBack() {
    SupermemoryClient c(QStringLiteral("http://127.0.0.1:1"), QStringLiteral("bad"));
    QVERIFY(!c.available() || !c.addNote(QStringLiteral("x"),QStringLiteral("t"),QStringLiteral("id")));
  }
};
QTEST_MAIN(SupermemoryOfflineTest)
#include "test_supermemory_offline.moc"
