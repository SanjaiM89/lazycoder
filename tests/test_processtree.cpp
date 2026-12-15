#include "platform/processtree.h"

#include <QCoreApplication>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

using namespace lazycoder;

class TestProcessTree : public QObject {
  Q_OBJECT
private slots:
  void treeContainsSelfAndRejectsGuards()
  {
    const int self = QCoreApplication::applicationPid();
    QVERIFY(processtree::processTree(self).contains(self));
    QVERIFY(processtree::childPids(-1).isEmpty());
    QVERIFY(processtree::stopProcessTree(self).isEmpty());
    QVERIFY(processtree::stopProcessTree(1).isEmpty());
    QCOMPARE(processtree::resolveNamespacePid(0, self), 0);
  }

  void commandTokensStripCdAndNoise()
  {
    // Electron rules: tokens <4 chars, flags, numbers, redirects and the
    // workspace basename are dropped; leading cd clauses are stripped.
    const QStringList tokens = processtree::commandTokens(
        QStringLiteral("cd /tmp/work && python3 server.py --host 0.0.0.0"), QStringLiteral("/tmp/work"));
    QVERIFY(tokens.contains(QStringLiteral("python3")));
    QVERIFY(tokens.contains(QStringLiteral("server.py")));
    QVERIFY(!tokens.contains(QStringLiteral("work")));
    QVERIFY(!tokens.contains(QStringLiteral("--host")));
    QVERIFY(!tokens.contains(QStringLiteral("0.0.0.0")));
    const QStringList shorty = processtree::commandTokens(
        QStringLiteral("npm run dev"), QString());
    QVERIFY(!shorty.contains(QStringLiteral("npm"))); // 3 chars < 4
    QVERIFY(shorty.size() <= 8);
  }

  void findsAndStopsBackgroundShellInWorkspace()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QProcess process;
    process.setWorkingDirectory(dir.path());
    process.start(QStringLiteral("bash"), {QStringLiteral("-c"), QStringLiteral("sleep 30 & wait")});
    QVERIFY(process.waitForStarted(5000));
    const int pid = process.processId();
    QVERIFY(pid > 1);

    // The entry command tokens (bash, sleep) both appear in the live cmdline.
    const QVector<int> targets = processtree::findBackgroundTargets(
        0, QStringLiteral("bash -c sleep 30 & wait"), dir.path());
    QVERIFY(targets.contains(pid));

    const QVector<int> stopped = processtree::stopBackgroundCommand(
        0, QStringLiteral("bash -c sleep 30 & wait"), dir.path());
    QVERIFY(!stopped.isEmpty());
    QVERIFY(process.waitForFinished(5000));
  }
};

QTEST_MAIN(TestProcessTree)
#include "test_processtree.moc"
