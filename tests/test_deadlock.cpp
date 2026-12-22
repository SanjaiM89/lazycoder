#include <QtTest>
#include <QHash>
#include "team/Interfaces.h"

class TestDeadlock : public QObject {
    Q_OBJECT
private slots:
    void cycle() {
        QHash<QString,QString> w;
        w[QStringLiteral("A")]=QStringLiteral("B"); w[QStringLiteral("B")]=QStringLiteral("A");
        QVERIFY(lazycoder::detectWaitCycle(w));
        QHash<QString,QString> w2;
        w2[QStringLiteral("A")]=QStringLiteral("B"); w2[QStringLiteral("B")]=QStringLiteral("C");
        QVERIFY(!lazycoder::detectWaitCycle(w2));
    }
};
QTEST_MAIN(TestDeadlock)
#include "test_deadlock.moc"
