#include <QTemporaryDir>
#include <QTest>
#include "team/TeamProjects.h"
using namespace lazycoder;
class TeamPersistenceTest : public QObject {
  Q_OBJECT
private slots:
  void resumePaused() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    qputenv("LAZYCODER_USER_DATA", dir.path().toUtf8());
    TeamProject p;
    p.id = QStringLiteral("p1");
    p.name = QStringLiteral("test");
    p.stage = 2; // paused
    Ticket t;
    t.id = QStringLiteral("T1");
    t.roleId = QStringLiteral("r1");
    t.waitingOn = QStringLiteral("r1"); // should migrate
    t.createdAt = QDateTime::currentDateTime().addSecs(-60);
    t.updatedAt = QDateTime::currentDateTime();
    t.status = TicketStatus::Failed;
    t.blockedReason = QStringLiteral("Check failed");
    p.tickets.append(t);
    p.activityLog.append(QStringLiteral("12:00:00  Retry requested for T1"));
    QVector<TeamProject> projects; projects.append(p);
    QVERIFY(TeamProjectStore::save(projects));
    QVector<TeamProject> loaded = TeamProjectStore::load();
    QCOMPARE(loaded.size(), 1);
    QCOMPARE(loaded.at(0).stage, 2);
    QCOMPARE(loaded.at(0).tickets.at(0).waitingOn, QString());
    QCOMPARE(loaded.at(0).tickets.at(0).status, TicketStatus::Failed);
    QCOMPARE(loaded.at(0).tickets.at(0).blockedReason, QStringLiteral("Check failed"));
    QVERIFY(loaded.at(0).tickets.at(0).createdAt.isValid());
    QVERIFY(loaded.at(0).tickets.at(0).updatedAt.isValid());
    QCOMPARE(loaded.at(0).activityLog.size(), 1);
    QVERIFY(loaded.at(0).activityLog.first().contains(QStringLiteral("Retry requested")));
  }
};
QTEST_MAIN(TeamPersistenceTest)
#include "test_team_persistence.moc"
