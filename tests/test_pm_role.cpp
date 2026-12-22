#include <QTemporaryDir>
#include <QTest>
#include "team/TeamRoles.h"
using namespace lazycoder;
class PmRoleTest : public QObject {
  Q_OBJECT
private slots:
  void autoCreated() {
    QVector<Role> roles = RoleStore::defaults();
    RoleStore::ensurePm(roles);
    bool found=false;
    for (const Role& r : roles) if (r.id == QStringLiteral("pm")) { found=true; QCOMPARE(r.kind, RoleKind::Manager); }
    QVERIFY(found);
    // calling again does not duplicate
    RoleStore::ensurePm(roles);
    int count=0; for (const Role& r: roles) if (r.id==QStringLiteral("pm")) ++count;
    QCOMPARE(count,1);
  }
};
QTEST_MAIN(PmRoleTest)
#include "test_pm_role.moc"
