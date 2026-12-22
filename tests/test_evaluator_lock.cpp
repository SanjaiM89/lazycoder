#include <QTemporaryDir>
#include <QFile>
#include <QTest>
#include "team/Evaluator.h"
using namespace lazycoder::team;
class EvaluatorLockTest : public QObject {
  Q_OBJECT
private slots:
  void tamper() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString p = dir.path() + QStringLiteral("/eval.sh");
    QFile f(p);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("echo x\n"); f.close();
    QString h = sha256File(p);
    QVERIFY(verifyEvaluatorLock(p,h));
    // tamper
    QFile f2(p); QVERIFY(f2.open(QIODevice::Append)); f2.write("echo y\n"); f2.close();
    QVERIFY(!verifyEvaluatorLock(p,h));
  }
};
QTEST_MAIN(EvaluatorLockTest)
#include "test_evaluator_lock.moc"
