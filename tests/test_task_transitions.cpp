#include <QtTest>
#include "team/Interfaces.h"

class TestTaskTransitions : public QObject {
    Q_OBJECT
private slots:
    void refused() {
        using TS = lazycoder::TaskStatus;
        QVERIFY(lazycoder::canTransition(TS::Backlog, TS::Ready));
        QVERIFY(!lazycoder::canTransition(TS::Backlog, TS::Done));
        QVERIFY(!lazycoder::canTransition(TS::Ready, TS::Review));
    }
};
QTEST_MAIN(TestTaskTransitions)
#include "test_task_transitions.moc"
