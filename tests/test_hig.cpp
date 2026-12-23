#include "core/hig.h"

#include <QtTest>

using namespace lazycoder;

class TestHig : public QObject {
  Q_OBJECT
private slots:
  void rampDescendsByProminence()
  {
    // Every later text style is at most as large as the previous one.
    const hig::TextStyle order[] = {
        hig::TextStyle::LargeTitle, hig::TextStyle::Title1,  hig::TextStyle::Title2,
        hig::TextStyle::Title3,     hig::TextStyle::Headline, hig::TextStyle::Body,
        hig::TextStyle::Callout,    hig::TextStyle::Subheadline, hig::TextStyle::Footnote,
        hig::TextStyle::Caption1,   hig::TextStyle::Caption2,
    };
    for (size_t i = 1; i < sizeof(order) / sizeof(order[0]); ++i)
      QVERIFY2(hig::typeSpec(order[i]).size <= hig::typeSpec(order[i - 1]).size,
               qPrintable(hig::styleName(order[i])));
  }

  void bodyMatchesTheMacRamp()
  {
    QCOMPARE(hig::typeSpec(hig::TextStyle::Body).size, 13.0);
    QCOMPARE(hig::typeSpec(hig::TextStyle::Headline).size, 13.0);
    QCOMPARE(hig::typeSpec(hig::TextStyle::Headline).weight, QFont::DemiBold);
    QCOMPARE(hig::typeSpec(hig::TextStyle::Body).weight, QFont::Normal);
    QCOMPARE(hig::typeSpec(hig::TextStyle::LargeTitle).size, 26.0);
  }

  void spacingSitsOnTheGrid()
  {
    QCOMPARE(hig::spacing::sm % 4, 0);
    QCOMPARE(hig::spacing::md % 4, 0);
    QCOMPARE(hig::spacing::lg % 4, 0);
    QCOMPARE(hig::spacing::xxl % 4, 0);
    QCOMPARE(hig::spacing::xxxl % 4, 0);
    QVERIFY(hig::spacing::xs < hig::spacing::sm);
    QVERIFY(hig::spacing::sm < hig::spacing::lg);
  }

  void pointerTargetsMeetTheFloor()
  {
    QVERIFY(hig::control::minTarget >= 24);
    QVERIFY(hig::control::comfortableTarget >= hig::control::minTarget);
    QVERIFY(hig::control::large >= hig::control::regular);
    QVERIFY(hig::control::regular >= hig::control::small);
  }

  void everyStyleHasAUniqueName()
  {
    QSet<QString> names;
    for (int i = int(hig::TextStyle::LargeTitle); i <= int(hig::TextStyle::Caption2); ++i) {
      const QString name = hig::styleName(hig::TextStyle(i));
      QVERIFY(!name.isEmpty());
      QVERIFY2(!names.contains(name), qPrintable(name));
      names.insert(name);
    }
  }

  void fontsResolve()
  {
    const QFont body = hig::font(hig::TextStyle::Body);
    QVERIFY(body.pointSizeF() > 0);
    const QFont title = hig::font(hig::TextStyle::LargeTitle);
    QVERIFY(title.pointSizeF() > body.pointSizeF());
  }
};

QTEST_MAIN(TestHig)
#include "test_hig.moc"
