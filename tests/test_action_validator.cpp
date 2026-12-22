#include <QTest>
#include "team/Actions.h"
using namespace lazycoder::team;
class ActionValidatorTest : public QObject {
  Q_OBJECT
private slots:
  void validates() {
    auto mk = [](const QString& t, const QJsonObject& p){ PmAction a; a.type=t; a.payload=p; return a; };
    QString e;
    QJsonObject p; p.insert(QStringLiteral("goal"), QJsonObject());
    QVERIFY(validatePmAction(mk(QStringLiteral("set_goal"), p), &e));
    // unknown
    QVERIFY(!validatePmAction(mk(QStringLiteral("nope"), QJsonObject()), &e));
    // missing fields
    QVERIFY(!validatePmAction(mk(QStringLiteral("retire_role"), QJsonObject()), &e));
  }
};
QTEST_MAIN(ActionValidatorTest)
#include "test_action_validator.moc"
