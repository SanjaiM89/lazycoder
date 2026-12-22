#include <QTest>
#include "team/Actions.h"
using namespace lazycoder::team;
class ActionExecutorTest : public QObject {
  Q_OBJECT
private slots:
  void executes() {
    QVector<Ticket> tickets;
    QVector<Role> roles;
    QHash<QString,QString> notes;
    QString q; bool finished=false;
    PmAction a; a.type=QStringLiteral("create_task");
    QJsonObject task; task.insert(QStringLiteral("title"),QStringLiteral("T")); task.insert(QStringLiteral("assignee"),QStringLiteral("r1")); task.insert(QStringLiteral("reviewer"),QStringLiteral("r2"));
    QJsonObject p; p.insert(QStringLiteral("task"),task); a.payload=p;
    QVERIFY(executePmAction(a,&tickets,&roles,&notes,&q,&finished,false,nullptr));
    QCOMPARE(tickets.size(),1);
    // finish refused
    PmAction f; f.type=QStringLiteral("finish"); QJsonObject fp; fp.insert(QStringLiteral("summary"),QStringLiteral("s")); f.payload=fp;
    QString err;
    QVERIFY(!executePmAction(f,&tickets,&roles,&notes,&q,&finished,false,&err));
    QVERIFY(err.contains(QStringLiteral("evaluator")));
    // pin_note
    PmAction n; n.type=QStringLiteral("pin_note"); QJsonObject np; np.insert(QStringLiteral("key"),QStringLiteral("best")); np.insert(QStringLiteral("text"),QStringLiteral("x")); n.payload=np;
    QVERIFY(executePmAction(n,&tickets,&roles,&notes,&q,&finished,false,nullptr));
    QCOMPARE(notes.value(QStringLiteral("best")),QStringLiteral("x"));
  }
};
QTEST_MAIN(ActionExecutorTest)
#include "test_action_executor.moc"
