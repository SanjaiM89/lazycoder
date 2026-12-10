#include "platform/workspace.h"

#include <QtTest>
#include <QTemporaryDir>

using namespace lazycoder;

class TestSnapshot : public QObject {
  Q_OBJECT
private slots:
  void diffsCreatedModifiedAndDeleted()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = dir.path();
    const auto write = [&root](const QString &rel, const QString &text) {
      QFile file(root + QLatin1Char('/') + rel);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write(text.toUtf8());
      file.close();
    };
    write(QStringLiteral("a.txt"), QStringLiteral("one"));
    write(QStringLiteral("gone.txt"), QStringLiteral("bye"));

    WorkspaceService service(root);
    const WorkspaceSnapshot snapshot = service.snapshot();
    QCOMPARE(snapshot.files.size(), 2);

    write(QStringLiteral("a.txt"), QStringLiteral("two-two"));
    write(QStringLiteral("new.txt"), QStringLiteral("fresh"));
    QFile(root + QStringLiteral("/gone.txt")).remove();

    const QVector<QJsonObject> changes = service.diffSince(snapshot);
    QCOMPARE(changes.size(), 3);
    const auto byPath = [&changes](const QString &path) {
      for (const QJsonObject &change : changes) {
        if (change.value(QStringLiteral("path")).toString() == path) return change;
      }
      return QJsonObject();
    };
    QCOMPARE(byPath(QStringLiteral("a.txt")).value(QStringLiteral("before")).toString(), QStringLiteral("one"));
    QCOMPARE(byPath(QStringLiteral("a.txt")).value(QStringLiteral("after")).toString(), QStringLiteral("two-two"));
    QVERIFY(!byPath(QStringLiteral("a.txt")).value(QStringLiteral("created")).toBool(false));
    QVERIFY(byPath(QStringLiteral("new.txt")).value(QStringLiteral("created")).toBool(false));
    QVERIFY(byPath(QStringLiteral("gone.txt")).value(QStringLiteral("deleted")).toBool(false));
    QCOMPARE(byPath(QStringLiteral("gone.txt")).value(QStringLiteral("before")).toString(), QStringLiteral("bye"));
  }

  void skipsHeavyDirectories()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir(dir.path()).mkpath(QStringLiteral("node_modules"));
    QFile file(dir.path() + QStringLiteral("/node_modules/big.js"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("x");

    WorkspaceService service(dir.path());
    QVERIFY(service.snapshot().files.isEmpty());
  }
};

QTEST_MAIN(TestSnapshot)
#include "test_snapshot.moc"
