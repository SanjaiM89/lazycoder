#include "ui/composer.h"

#include <QtTest>
#include <QAbstractButton>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSignalSpy>

using namespace lazycoder;

class TestComposer : public QObject {
  Q_OBJECT
private slots:
  void statsPillsAppear()
  {
    Composer composer;
    composer.resize(700, 160);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));

    const int buttonsBefore = composer.findChildren<QAbstractButton *>().size();
    ComposerStats stats;
    stats.sessionUsage = QJsonObject{{QStringLiteral("inputTokens"), 1000.0},
                                     {QStringLiteral("cacheReadTokens"), 500.0},
                                     {QStringLiteral("outputTokens"), 200.0},
                                     {QStringLiteral("totalTokens"), 1700.0}};
    stats.sessionTokens = 5000;
    stats.tokensPerSecond = 66.7;
    composer.updateStats(stats);

    // Speed + usage pills appear, plus the static session total.
    QVERIFY(composer.findChildren<QAbstractButton *>().size() >= buttonsBefore + 2);
    bool sawSession = false;
    for (const QLabel *label : composer.findChildren<QLabel *>()) {
      if (label->text() == QStringLiteral("5k this session")) sawSession = true;
    }
    QVERIFY(sawSession);

    composer.updateStats(ComposerStats());
    const auto sessionLabelGone = [&composer] {
      for (const QLabel *label : composer.findChildren<QLabel *>()) {
        if (label->text() == QStringLiteral("5k this session")) return false;
      }
      return true;
    };
    QTRY_VERIFY(sessionLabelGone());
  }

  void modelPickerOpensViaSlashAndPicks()
  {
    Composer composer;
    composer.resize(900, 300);
    composer.setEngineState(QStringLiteral("local"), QStringLiteral("gpt-4o-mini"),
                            {QStringLiteral("gpt-4o")}, QString(), QString(), QString(), false,
                            QStringLiteral("auto"));
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));

    QSignalSpy picked(&composer, &Composer::providerModelSelected);
    QSignalSpy opened(&composer, &Composer::modelPickerOpened);

    auto *input = composer.findChild<QPlainTextEdit *>();
    QVERIFY(input != nullptr);
    input->setFocus();
    composer.setText(QStringLiteral("/model"));
    QTest::keyClick(input, Qt::Key_Return);
    QTRY_VERIFY(opened.count() >= 1);

    auto *search = composer.findChild<QLineEdit *>();
    QVERIFY(search != nullptr);
    QVERIFY(search->isVisible());
    search->setText(QStringLiteral("claude-sonnet-4-5"));

    QSignalSpy effort(&composer, &Composer::reasoningChanged);
    QTest::keyClick(search, Qt::Key_1, Qt::ControlModifier);
    QTRY_VERIFY(picked.count() >= 1);
    QCOMPARE(picked.first().at(0).toString(), QStringLiteral("claude"));
    QCOMPARE(picked.first().at(1).toString(), QStringLiteral("claude-sonnet-4-5"));

    // The picker stays open after a model pick so the reasoning effort
    // beside it can still be chosen; picking an effort closes it.
    QVERIFY(search->isVisible());
    bool clickedEffort = false;
    for (QAbstractButton *button : composer.findChildren<QAbstractButton *>()) {
      bool isHigh = false;
      for (const QLabel *label : button->findChildren<QLabel *>()) {
        if (label->text() == QStringLiteral("High")) isHigh = true;
      }
      if (isHigh && button->isVisible()) {
        button->click();
        clickedEffort = true;
        break;
      }
    }
    QVERIFY(clickedEffort);
    QTRY_VERIFY(effort.count() >= 1);
    QCOMPARE(effort.first().at(0).toString(), QStringLiteral("high"));
    QTRY_VERIFY(!search->isVisible());
  }
};

QTEST_MAIN(TestComposer)
#include "test_composer.moc"
