#include "ui/composer.h"

#include <QtTest>
#include <QAbstractButton>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSignalSpy>
#include <QVBoxLayout>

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
    composer.setProviderEfforts(
        {{QStringLiteral("claude-sonnet-4-5"), {QStringLiteral("low"), QStringLiteral("high"), QStringLiteral("max")}},
         {QStringLiteral("gpt-4o-mini"), {QStringLiteral("low"), QStringLiteral("high")}},});
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));

    QSignalSpy picked(&composer, &Composer::providerModelSelected);
    QSignalSpy opened(&composer, &Composer::modelPickerOpened);

    auto *input = composer.findChild<QPlainTextEdit *>();
    QVERIFY(input != nullptr);
    input->setFocus();
    composer.setText(QStringLiteral("/model"));
    // First Return only fills the command into the input bar; the second
    // submits it and opens the picker.
    QTest::keyClick(input, Qt::Key_Return);
    QCOMPARE(input->toPlainText().trimmed(), QStringLiteral("/model"));
    QCOMPARE(opened.count(), 0);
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
    // beside it can still be chosen; picking an effort closes it. The
    // effort list is the picked model's provider-reported levels:
    // claude-sonnet-4-5 offers low/high/max here - no Medium row.
    QVERIFY(search->isVisible());
    const auto hasLevelButton = [&composer](const QString &label) {
      for (QAbstractButton *button : composer.findChildren<QAbstractButton *>()) {
        if (!button->isVisible()) continue;
        for (const QLabel *child : button->findChildren<QLabel *>()) {
          if (child->text() == label) return true;
        }
      }
      return false;
    };
    QTRY_VERIFY(hasLevelButton(QStringLiteral("Max")));
    QVERIFY(!hasLevelButton(QStringLiteral("Medium")));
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

  void slashMenuSitsAboveComposer()
  {
    // Regression: the slash menu must float above the composer card, never
    // overlapping the input bar (it previously covered the composer's top).
    QWidget host;
    auto *layout = new QVBoxLayout(&host);
    layout->addStretch(1);
    Composer composer(&host);
    layout->addWidget(&composer);
    host.resize(900, 600);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));

    composer.setText(QStringLiteral("/"));
    QWidget *menu = nullptr;
    const auto findMenu = [&]() {
      for (QWidget *w : host.findChildren<QWidget *>()) {
        if (w != &composer && w->isVisible() && w->height() >= 100 && w->width() >= 180) {
          menu = w;
          return true;
        }
      }
      return false;
    };
    QTRY_VERIFY(findMenu());
    QVERIFY(menu != nullptr);
    // Menu is a child of the top-level window, positioned in window coords.
    QCOMPARE(menu->parentWidget(), &host);
    const int composerTop = composer.mapTo(&host, QPoint(0, 0)).y();
    QVERIFY2(menu->y() + menu->height() <= composerTop,
             qPrintable(QStringLiteral("menu bottom %1 overlaps composer top %2")
                            .arg(menu->y() + menu->height()).arg(composerTop)));
    QCOMPARE(menu->x(), composer.mapTo(&host, QPoint(0, 0)).x());
  }

  void slashSelectionFillsInput()
  {
    Composer composer;
    composer.resize(900, 300);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));

    auto *input = composer.findChild<QPlainTextEdit *>();
    QVERIFY(input != nullptr);
    input->setFocus();
    QCOMPARE(composer.mode(), QStringLiteral("agent"));

    // Keyboard: narrowing to /plan and pressing Return fills the input
    // (menu closes) without executing; a second Return submits -> mode.
    composer.setText(QStringLiteral("/pla"));
    QTest::keyClick(input, Qt::Key_Return);
    QCOMPARE(input->toPlainText().trimmed(), QStringLiteral("/plan"));
    QCOMPARE(composer.mode(), QStringLiteral("agent"));
    QTest::keyClick(input, Qt::Key_Return);
    QCOMPARE(composer.mode(), QStringLiteral("plan"));
    QVERIFY(input->toPlainText().trimmed().isEmpty());

    // Mouse: clicking a row fills that command into the input bar.
    composer.setText(QStringLiteral("/"));
    QWidget *menu = nullptr;
    for (QWidget *w : composer.findChildren<QWidget *>()) {
      if (w != &composer && w->isVisible() && w->height() >= 100) menu = w;
    }
    QVERIFY(menu != nullptr);
    // Row 6 is /clear in the unfiltered list (single /plan entry).
    QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, QPoint(10, 5 + 6 * 28 + 10));
    QCOMPARE(input->toPlainText().trimmed(), QStringLiteral("/clear"));
  }

  void websiteModelsAreComingSoonAndDisabled()
  {
    Composer composer;
    composer.resize(900, 300);
    composer.setEngineState(QStringLiteral("local"), QStringLiteral("gpt-4o-mini"),
                            {QStringLiteral("gpt-4o")}, QString(), QString(), QString(), false,
                            QStringLiteral("auto"));
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));

    auto *input = composer.findChild<QPlainTextEdit *>();
    QVERIFY(input != nullptr);
    input->setFocus();
    composer.setText(QStringLiteral("/model"));
    QTest::keyClick(input, Qt::Key_Return); // fills "/model " into the input
    QTest::keyClick(input, Qt::Key_Return); // submits -> picker opens

    const auto rowFor = [&composer](const QString &model) -> QAbstractButton * {
      for (const QLabel *label : composer.findChildren<QLabel *>()) {
        if (label->text() != model) continue;
        for (QWidget *ancestor = label->parentWidget(); ancestor; ancestor = ancestor->parentWidget()) {
          if (auto *button = qobject_cast<QAbstractButton *>(ancestor)) return button;
        }
      }
      return nullptr;
    };
    QTRY_VERIFY(rowFor(QStringLiteral("DeepSeek V4.1 Flash")) != nullptr);
    QVERIFY(!rowFor(QStringLiteral("DeepSeek V4.1 Flash"))->isEnabled());
    QVERIFY(rowFor(QStringLiteral("SubQ-Savant-1.4")) != nullptr);
    QVERIFY(!rowFor(QStringLiteral("SubQ-Savant-1.4"))->isEnabled());

    bool comingSoonVisible = false;
    for (const QLabel *label : composer.findChildren<QLabel *>()) {
      if (label->text() == QStringLiteral("Coming soon") && label->isVisible()) comingSoonVisible = true;
    }
    QVERIFY(comingSoonVisible);
  }

  void providerCatalogParsesEffortValues()
  {
    const QJsonObject catalog = QJsonDocument::fromJson(
        QByteArrayLiteral(R"JSON({
          "opencode": {"models": {
            "subq-savant-1.4-free": {"reasoning_options": [{"type": "effort", "values": ["low", "high", "max"]}]},
            "plain-model": {"reasoning": true}
          }},
          "openai": {"models": {
            "gpt-5": {"reasoning_options": [{"type": "effort", "values": ["minimal", "low", "medium", "high"]}]}
          }},
          "anthropic": {"models": {
            "claude-sonnet-4-5": {"reasoning_options": [{"type": "budget_tokens", "min": 1024}]}
          }}
        })JSON"))
                                      .object();
    const auto efforts = parseProviderEffortCatalog(catalog);
    QCOMPARE(efforts.value(QStringLiteral("opencode/subq-savant-1.4-free")),
             (QStringList{QStringLiteral("low"), QStringLiteral("high"), QStringLiteral("max")}));
    QCOMPARE(efforts.value(QStringLiteral("subq-savant-1.4-free")),
             (QStringList{QStringLiteral("low"), QStringLiteral("high"), QStringLiteral("max")}));
    QCOMPARE(efforts.value(QStringLiteral("gpt-5")),
             (QStringList{QStringLiteral("minimal"), QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high")}));
    QVERIFY(!efforts.contains(QStringLiteral("plain-model")));
    QVERIFY(!efforts.contains(QStringLiteral("claude-sonnet-4-5"))); // budget_tokens only: no effort values

    QCOMPARE(effortValuesFromModelObject(QJsonObject{{QStringLiteral("reasoning_efforts"),
                                                      QJsonArray{QStringLiteral("low"), QStringLiteral("high")}}}),
             (QStringList{QStringLiteral("low"), QStringLiteral("high")}));
  }
};

QTEST_MAIN(TestComposer)
#include "test_composer.moc"
