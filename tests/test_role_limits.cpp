#include <QTest>
#include "team/Actions.h"
using namespace lazycoder;
using namespace lazycoder::team;
class RoleLimitsTest : public QObject {
  Q_OBJECT
private slots:
  void limits() {
    QVector<Role> roles;
    // 6 active roles
    for (int i=0;i<6;++i){ Role r; r.id=QStringLiteral("r%1").arg(i); r.name=QStringLiteral("R%1").arg(i); r.active=true; r.kind=RoleKind::Junior; roles.append(r);}
    // 7th refused
    PmAction a; a.type=QStringLiteral("create_role");
    QJsonObject role; role.insert(QStringLiteral("id"),QStringLiteral("r6")); role.insert(QStringLiteral("name"),QStringLiteral("R6")); role.insert(QStringLiteral("kind"),QStringLiteral("worker")); role.insert(QStringLiteral("systemPrompt"),QStringLiteral("x"));
    QJsonObject p; p.insert(QStringLiteral("role"),role); a.payload=p;
    QString err; QVector<Ticket> tickets;
    QVERIFY(!executePmAction(a,&tickets,&roles,nullptr,nullptr,nullptr,false,&err));
    // duplicate id/name
    PmAction b; b.type=QStringLiteral("create_role");
    QJsonObject role2; role2.insert(QStringLiteral("id"),QStringLiteral("r0")); role2.insert(QStringLiteral("name"),QStringLiteral("New")); role2.insert(QStringLiteral("kind"),QStringLiteral("worker")); role2.insert(QStringLiteral("systemPrompt"),QStringLiteral("x"));
    QJsonObject p2; p2.insert(QStringLiteral("role"),role2); b.payload=p2;
    QVERIFY(!executePmAction(b,&tickets,&roles,nullptr,nullptr,nullptr,false,&err));
    // retire last reviewer refused
    QVector<Role> roles2;
    Role rev; rev.id=QStringLiteral("rev"); rev.name=QStringLiteral("Rev"); rev.kind=RoleKind::Senior; rev.active=true; roles2.append(rev);
    Role w; w.id=QStringLiteral("w"); w.name=QStringLiteral("W"); w.kind=RoleKind::Junior; w.active=true; roles2.append(w);
    PmAction c; c.type=QStringLiteral("retire_role");
    QJsonObject pc; pc.insert(QStringLiteral("roleId"),QStringLiteral("rev")); c.payload=pc;
    QVERIFY(!executePmAction(c,&tickets,&roles2,nullptr,nullptr,nullptr,false,&err));
    // prompt max
    PmAction d; d.type=QStringLiteral("update_role_prompt");
    QJsonObject pd; pd.insert(QStringLiteral("roleId"),QStringLiteral("w")); pd.insert(QStringLiteral("systemPrompt"),QString(1201, QLatin1Char('x'))); d.payload=pd;
    QVERIFY(!executePmAction(d,&tickets,&roles2,nullptr,nullptr,nullptr,false,&err));
    // id format
    PmAction e; e.type=QStringLiteral("create_role");
    QJsonObject re; re.insert(QStringLiteral("id"),QStringLiteral("Bad Id")); re.insert(QStringLiteral("name"),QStringLiteral("Bad")); re.insert(QStringLiteral("kind"),QStringLiteral("worker")); re.insert(QStringLiteral("systemPrompt"),QStringLiteral("x"));
    QJsonObject pe; pe.insert(QStringLiteral("role"),re); e.payload=pe;
    QVERIFY(!executePmAction(e,&tickets,&roles2,nullptr,nullptr,nullptr,false,&err));
  }
};
QTEST_MAIN(RoleLimitsTest)
#include "test_role_limits.moc"
