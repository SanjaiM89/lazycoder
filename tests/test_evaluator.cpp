#include <QTemporaryDir>
#include <QFile>
#include <QTest>
#include "team/Evaluator.h"
using namespace lazycoder::team;
class EvaluatorTest : public QObject {
  Q_OBJECT
private slots:
  void runs() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString script = dir.path() + QStringLiteral("/eval.sh");
    QFile f(script);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("#!/bin/sh\necho '{\"metric\":0.995,\"nSamples\":10,\"window\":\"A\",\"checks\":{\"paperOnly\":true}}'\n");
    f.close();
    QFile::setPermissions(script, QFileDevice::ExeOwner|QFileDevice::ReadOwner);
    EvalResult r = runEvaluator(script);
    QVERIFY(r.valid);
    QCOMPARE(r.metric, 0.995);
  }
  void tamper() {
    // placeholder: validity fails on bad json
    EvalResult r = runEvaluator(QStringLiteral("echo bad"));
    QVERIFY(!r.valid);
  }
};
QTEST_MAIN(EvaluatorTest)
#include "test_evaluator.moc"
