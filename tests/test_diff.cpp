#include "core/diff.h"

#include <QtTest>

using namespace lazycoder;

class TestDiff : public QObject {
  Q_OBJECT
private slots:
  void identicalHasNoChanges()
  {
    QCOMPARE(unifiedDiff(QStringLiteral("a\nb"), QStringLiteral("a\nb")), QStringList{QStringLiteral("No changes")});
  }

  void replacementShowsRemovedAndAdded()
  {
    const QStringList diff = unifiedDiff(QStringLiteral("one\ntwo\nthree"), QStringLiteral("one\nTWO\nthree"));
    QVERIFY(diff.join(QLatin1Char('\n')).contains(QStringLiteral("-two")));
    QVERIFY(diff.join(QLatin1Char('\n')).contains(QStringLiteral("+TWO")));
    QVERIFY(diff.join(QLatin1Char('\n')).contains(QStringLiteral(" three")));
    QVERIFY(!diff.join(QLatin1Char('\n')).contains(QStringLiteral("-one")));
  }

  void additionsAndRemovals()
  {
    const QStringList added = unifiedDiff(QStringLiteral("a\nb"), QStringLiteral("a\nx\nb"));
    QVERIFY(added.join(QLatin1Char('\n')).contains(QStringLiteral("+x")));
    const QStringList removed = unifiedDiff(QStringLiteral("a\nx\nb"), QStringLiteral("a\nb"));
    QVERIFY(removed.join(QLatin1Char('\n')).contains(QStringLiteral("-x")));
  }

  void emptyToContent()
  {
    const QStringList diff = unifiedDiff(QString(), QStringLiteral("hello"));
    QVERIFY(diff.join(QLatin1Char('\n')).contains(QStringLiteral("+hello")));
  }

  void hugeInputFallsBack()
  {
    QStringList before;
    QStringList after;
    for (int i = 0; i < 3000; ++i) { before << QStringLiteral("a%1").arg(i); after << QStringLiteral("b%1").arg(i); }
    const QStringList diff = unifiedDiff(before.join(QLatin1Char('\n')), after.join(QLatin1Char('\n')));
    QVERIFY(diff.size() > 1000);
    QVERIFY(diff.contains(QStringLiteral("-a0")));
    QVERIFY(diff.contains(QStringLiteral("+b0")));
  }
};

QTEST_MAIN(TestDiff)
#include "test_diff.moc"
