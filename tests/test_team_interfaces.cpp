#include <QtTest>
#include "team/Interfaces.h"

class TestTeamInterfaces : public QObject {
    Q_OBJECT
private slots:
    void trivial() { QVERIFY(true); }
};
QTEST_MAIN(TestTeamInterfaces)
#include "test_team_interfaces.moc"
