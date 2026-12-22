#include <QTest>
#include "team/Actions.h"
using namespace lazycoder::team;
class ActionParserTest : public QObject {
  Q_OBJECT
private slots:
  void cases() {
    // 1 valid
    QVector<PmAction> a; QString e;
    QVERIFY(parseActions(QStringLiteral("msg\nACTIONS:\n```json\n{\"actions\":[{\"type\":\"pin_note\",\"key\":\"goal\",\"text\":\"x\"}]}\n```"), &a, &e));
    QCOMPARE(a.size(), 1);
    QCOMPARE(a.at(0).type, QStringLiteral("pin_note"));
    // 2 trailing comma + comment
    a.clear();
    QVERIFY(parseActions(QStringLiteral("ACTIONS: {\"actions\":[{\"type\":\"ask_user\",\"question\":\"q\"}, // c\n]}"), &a, &e));
    QCOMPARE(a.size(), 1);
    // 3 empty actions
    a.clear();
    QVERIFY(parseActions(QStringLiteral("ACTIONS: {\"actions\":[]}"), &a, &e));
    QCOMPARE(a.size(), 0);
    // 4 broken: no actions
    a.clear();
    QVERIFY(!parseActions(QStringLiteral("hello"), &a, &e));
    // 5 broken: malformed
    a.clear();
    QVERIFY(!parseActions(QStringLiteral("ACTIONS: {bad"), &a, &e));
  }
};
QTEST_MAIN(ActionParserTest)
#include "test_action_parser.moc"
