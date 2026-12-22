#include <QTest>
#include "team/PmRunner.h"
using namespace lazycoder;
using namespace lazycoder::team;
class FakeAgent : public IAgentRunner {
public:
    QStringList replies;
    int idx = 0;
    QString run(const QString&) override {
        if (idx < replies.size()) return replies.at(idx++);
        return QString();
    }
};
class PmRunnerTest : public QObject {
  Q_OBJECT
private slots:
  void repair() {
    FakeAgent agent;
    agent.replies << QStringLiteral("ACTIONS: {bad") << QStringLiteral("ACTIONS: {\"actions\":[]}");
    PmRunContext ctx;
    QVector<Ticket> tickets; ctx.tickets=&tickets;
    QHash<QString,QString> notes; ctx.notes=&notes;
    int repairs=0;
    QString reply = runPmTurn(&agent, QStringLiteral("hi"), ctx, &repairs);
    QVERIFY(reply.contains(QStringLiteral("actions")));
    QCOMPARE(repairs, 1);
  }
};
QTEST_MAIN(PmRunnerTest)
#include "test_pm_runner.moc"
