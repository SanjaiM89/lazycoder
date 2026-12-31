#include "ui/composer.h"
#include "ui/glassdialog.h"
#include "core/attachmentstore.h"
#include "core/memory.h"
#include "core/theme.h"
#include "ui/snow.h"

#include <QtTest>
#include <QAbstractButton>
#include <QClipboard>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QGuiApplication>
#include <QMimeData>
#include <QUrl>
#include <QImage>
#include <QPainter>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QElapsedTimer>
#include <QPlainTextEdit>
#include <QSignalSpy>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTimer>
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

    // Usage pill + static session total appear; speed is a live-only metric.
    QVERIFY(composer.findChildren<QAbstractButton *>().size() >= buttonsBefore + 1);
    QAbstractButton *speedPill = nullptr;
    for (QAbstractButton *button : composer.findChildren<QAbstractButton *>()) {
      if (button->toolTip() == QStringLiteral("Output speed")) speedPill = button;
    }
    QVERIFY(speedPill);
    QVERIFY(!speedPill->isVisible());
    bool sawSession = false;
    for (const QLabel *label : composer.findChildren<QLabel *>()) {
      if (label->text() == QStringLiteral("5k this session")) sawSession = true;
    }
    QVERIFY(sawSession);

    // While streaming the live speed appears; unknown cost shows an em dash.
    stats.live = true;
    stats.liveSpeed = 66.7;
    stats.liveSpeedEstimated = true;
    stats.liveTokens = 200;
    composer.updateStats(stats);
    QTRY_VERIFY(speedPill->isVisible());
    QVERIFY(speedPill->text().contains(QStringLiteral("~66.7")));
    bool sawUnknownCost = false;
    for (const QLabel *label : composer.findChildren<QLabel *>()) {
      if (label->isVisible() && label->text() == QStringLiteral("—")) sawUnknownCost = true;
    }
    QVERIFY(sawUnknownCost);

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
    // Popover is deleteLater'd: assert via the live tree, never the freed
    // `search` pointer.
    QTRY_VERIFY(composer.findChild<QLineEdit *>() == nullptr);
  }

  void modelPickerClosesOnOutsideClickAfterModelPick()
  {
    Composer composer;
    composer.resize(900, 300);
    composer.setEngineState(QStringLiteral("local"), QStringLiteral("gpt-4o-mini"),
                            {QStringLiteral("gpt-4o-mini")}, QString(), QString(), QString(), false,
                            QStringLiteral("auto"));
    composer.setProviderEfforts({{QStringLiteral("gpt-4o-mini"),
                                  {QStringLiteral("low"), QStringLiteral("high")}}});
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));

    composer.showModelPopover();
    auto *search = composer.findChild<QLineEdit *>();
    QVERIFY(search && search->isVisible());
    QSignalSpy picked(&composer, &Composer::providerModelSelected);
    QTest::keyClick(search, Qt::Key_1, Qt::ControlModifier);
    QTRY_VERIFY(picked.count() >= 1);
    // Picking a model keeps the picker open for the effort choice, but a
    // click anywhere outside must still dismiss it.
    QVERIFY(search->isVisible());
    QTest::mouseClick(&composer, Qt::LeftButton, Qt::NoModifier, QPoint(4, 4));
    QTRY_VERIFY(composer.findChild<QLineEdit *>() == nullptr);
  }

  void modelPickerOpenIsFast()
  {
    // Perf regression guard: opening the picker with a full-size catalog
    // (143 endpoint + 80 OpenCode + 80 Antigravity models) must stay well
    // under a human-perceptible hitch. Times the cold (first) and warm
    // (second) open; both printed for the record.
    Composer composer;
    composer.resize(900, 300);
    composer.setEngineState(QStringLiteral("opencode"),
                            QStringLiteral("opencode/muse-ember-1.1-free"),
                            {QStringLiteral("muse-ember-1.1-free")}, QString(),
                            QStringLiteral("opencode/muse-ember-1.1-free"), QString(), false,
                            QStringLiteral("max"));
    QStringList endpoint;
    for (int i = 0; i < 143; ++i)
      endpoint.append(QStringLiteral("provider/model-%1").arg(i));
    composer.addEndpointModels(endpoint);
    QStringList detected;
    for (int i = 0; i < 80; ++i)
      detected.append(QStringLiteral("opencode/model-%1").arg(i));
    composer.setDetectedModels(QStringLiteral("opencode"), detected);
    QStringList anti;
    for (int i = 0; i < 80; ++i)
      anti.append(QStringLiteral("antigravity/model-%1").arg(i));
    composer.setDetectedModels(QStringLiteral("antigravity"), anti);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));

    bool layoutOk = true;
    const auto timedOpen = [&composer, &layoutOk]() -> qint64 {
      QElapsedTimer timer;
      timer.start();
      composer.showModelPopover();
      const qint64 elapsed = timer.elapsed();
      // Layout-batching sanity: the card must reach its fixed width and
      // the last model row must be laid out visible (not squeezed away).
      QWidget *card = nullptr;
      for (QWidget *w : composer.findChildren<QWidget *>()) {
        if (w != &composer && w->windowFlags().testFlag(Qt::FramelessWindowHint) && w->width() > 400)
          card = w;
      }
      if (card == nullptr) layoutOk = false;
      bool sawLastRow = false;
      if (card != nullptr) {
        for (const QLabel *label : card->findChildren<QLabel *>()) {
          if (label->text() == QStringLiteral("antigravity/model-79") && label->isVisible())
            sawLastRow = true;
        }
      }
      if (!sawLastRow) layoutOk = false;
      // Close via Escape on the top-level window (the composer's event
      // filter routes it to hidePopovers), then drain the deleteLater
      // queue so the next open starts from a clean state.
      QCoreApplication::postEvent(composer.window(),
                                  new QKeyEvent(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier));
      QCoreApplication::processEvents();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      return elapsed;
    };
    const qint64 coldMs = timedOpen();
    const qint64 warmMs = timedOpen();
    QVERIFY2(layoutOk, "picker card collapsed or last row invisible after batched rebuild");
    qDebug() << "model picker open: cold" << coldMs << "ms, warm" << warmMs << "ms";
    QVERIFY2(warmMs < 250, qPrintable(QStringLiteral("warm picker open took %1 ms").arg(warmMs)));
  }

  void modelPickKeepsEffortUntilCatalogLoads()
  {
    // Regression: picking a model row before the async effort catalog
    // lands made effortsFor() empty, and the pick handler reset a valid
    // Max effort to Auto (chip lost "· Max", settings saved Auto).
    Composer composer;
    composer.resize(900, 300);
    composer.setEngineState(QStringLiteral("opencode"),
                            QStringLiteral("opencode/muse-ember-1.1-free"),
                            {}, QString(), QStringLiteral("opencode/muse-ember-1.1-free"),
                            QString(), false, QStringLiteral("max"));
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));
    composer.showModelPopover();

    auto *search = composer.findChild<QLineEdit *>();
    QVERIFY(search != nullptr);
    QSignalSpy effort(&composer, &Composer::reasoningChanged);
    // Ctrl+1 picks Muse Ember 1.1 (first deepseek-v4.1-flash row) with no catalog
    // loaded yet: Max must survive.
    QTest::keyClick(search, Qt::Key_1, Qt::ControlModifier);
    QTRY_VERIFY(effort.count() == 0);

    // Catalog lands reporting only low/high for this model: the NEXT
    // pick now legitimately resets Max -> Auto.
    composer.setProviderEfforts(
        {{QStringLiteral("opencode/muse-ember-1.1-free"),
          {QStringLiteral("low"), QStringLiteral("high")}}});
    QCOMPARE(effort.count(), 0);
    QTest::keyClick(search, Qt::Key_1, Qt::ControlModifier);
    QTRY_VERIFY(effort.count() >= 1);
    QCOMPARE(effort.first().at(0).toString(), QStringLiteral("auto"));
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

  void slashSkillRowsFillAndRequest()
  {
    Composer composer;
    composer.resize(900, 300);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));
    composer.setSlashSkills({{QStringLiteral("Browser"), QStringLiteral("Open and read pages with the in-app browser")},
                             {QStringLiteral("Report"), QStringLiteral("Report a bug")}});

    auto *input = composer.findChild<QPlainTextEdit *>();
    QVERIFY(input != nullptr);
    input->setFocus();
    QSignalSpy skillSpy(&composer, &Composer::skillRequested);

    // Selecting the /skill:Browser row fills it into the input bar.
    composer.setText(QStringLiteral("/skill:Br"));
    QTest::keyClick(input, Qt::Key_Return);
    QCOMPARE(input->toPlainText().trimmed(), QStringLiteral("/skill:Browser"));
    QCOMPARE(skillSpy.count(), 0);

    // Submitting "/skill:Name <text>" requests the skill with its argument.
    composer.setText(QStringLiteral("/skill:Browser summarize this"));
    QTest::keyClick(input, Qt::Key_Return);
    QCOMPARE(skillSpy.count(), 1);
    QCOMPARE(skillSpy.first().at(0).toString(), QStringLiteral("Browser"));
    QCOMPARE(skillSpy.first().at(1).toString(), QStringLiteral("summarize this"));
    QVERIFY(input->toPlainText().isEmpty());

    // A pending skill is prepended to the next real message and consumed.
    QSignalSpy submitted(&composer, &Composer::submitted);
    composer.setPendingSkill(QStringLiteral("Browser"), QStringLiteral("SKILLBODY"));
    composer.setText(QStringLiteral("hello"));
    QTest::keyClick(input, Qt::Key_Return);
    QCOMPARE(submitted.count(), 1);
    const QString content = submitted.first().at(0).toString();
    QVERIFY(content.startsWith(QStringLiteral("[Skill loaded: Browser]")));
    QVERIFY(content.contains(QStringLiteral("SKILLBODY")));
    QVERIFY(content.endsWith(QStringLiteral("hello")));

    composer.setText(QStringLiteral("again"));
    QTest::keyClick(input, Qt::Key_Return);
    QCOMPARE(submitted.count(), 2);
    QCOMPARE(submitted.at(1).at(0).toString(), QStringLiteral("again"));
  }

  void websiteModelsAreLabeledDeepseekFlashFree()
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
    QTRY_VERIFY(rowFor(QStringLiteral("Muse Ember 1.1")) != nullptr);
    QVERIFY(rowFor(QStringLiteral("Muse Ember 1.1"))->isEnabled());
    QVERIFY(rowFor(QStringLiteral("SubQ Savant 1.4")) != nullptr);
    QVERIFY(rowFor(QStringLiteral("SubQ Savant 1.4"))->isEnabled());

    bool comingSoonVisible = false;
    bool unlimitedVisible = false;
    bool deepseekLabelVisible = false;
    for (const QLabel *label : composer.findChildren<QLabel *>()) {
      if (!label->isVisible()) continue;
      if (label->text() == QStringLiteral("Coming soon")) comingSoonVisible = true;
      if (label->text().contains(QStringLiteral("Unlimited"), Qt::CaseInsensitive)
          || label->text().contains(QStringLiteral("LazyCode"), Qt::CaseInsensitive))
        unlimitedVisible = true;
      if (label->text().contains(QStringLiteral("deepseek-v4.1-flash"), Qt::CaseInsensitive))
        deepseekLabelVisible = true;
    }
    QVERIFY(!comingSoonVisible);
    QVERIFY(!unlimitedVisible);
    QVERIFY(deepseekLabelVisible);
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
  // T3-style pasted images: a thumbnail card (not a filename pill) whose
  // overlapping badge removes the attachment.
  void pastedImageShowsThumbnail()
  {
    QImage image(200, 120, QImage::Format_RGB32);
    image.fill(QColor(QStringLiteral("#8b5cf6")));
    QPainter painter(&image);
    painter.fillRect(QRect(20, 20, 80, 60), QColor(QStringLiteral("#22d3ee")));
    painter.end();
    QGuiApplication::clipboard()->setImage(image);

    Composer composer;
    composer.resize(700, 220);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));
    QPlainTextEdit *input = composer.findChild<QPlainTextEdit *>();
    QVERIFY(input);
    composer.setText(QStringLiteral("explain this"));
    input->setFocus();
    input->moveCursor(QTextCursor::End);
    QTest::keyClick(input, Qt::Key_V, Qt::ControlModifier);
    QTest::qWait(150);
    // T3-style linking: an inline context token lands in the prompt text at
    // the cursor so the agent knows which image the words refer to.
    QVERIFY(input->toPlainText().contains(QStringLiteral("explain this")));
    QVERIFY(input->toPlainText().contains(QStringLiteral("[image1]")));
    QVERIFY(input->toPlainText().contains(QStringLiteral("](lazycoder-context://v1/image/")));

    const auto thumbs = [&composer] {
      QWidgetList found;
      for (QWidget *widget : composer.findChildren<QWidget *>()) {
        if (widget->toolTip().contains(QStringLiteral("pasted-image")) && widget->height() >= 60)
          found.append(widget);
      }
      return found;
    };
    QCOMPARE(thumbs().size(), 1);
    composer.grab().save(QStringLiteral("/tmp/opencode/composer-pasted-image.png"));

    QAbstractButton *badge = nullptr;
    for (QAbstractButton *button : composer.findChildren<QAbstractButton *>()) {
      if (button->toolTip() == QStringLiteral("Remove attachment")) badge = button;
    }
    QVERIFY(badge);
    QTest::mouseClick(badge, Qt::LeftButton);
    QTest::qWait(120);
    QCOMPARE(thumbs().size(), 0);
    // Removing the attachment removes its inline token too.
    QVERIFY(!input->toPlainText().contains(QStringLiteral("lazycoder-context://")));
    QVERIFY(input->toPlainText().contains(QStringLiteral("explain this")));
  }

  // Shift+Enter inserts a newline (and the input grows); plain Enter sends.
  void shiftEnterInsertsNewlineAndGrows()
  {
    Composer composer;
    composer.resize(700, 260);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));
    QPlainTextEdit *input = composer.findChild<QPlainTextEdit *>();
    QVERIFY(input);
    QSignalSpy submitted(&composer, &Composer::submitted);

    composer.setText(QStringLiteral("hello"));
    input->setFocus();
    input->moveCursor(QTextCursor::End);
    const int heightBefore = input->height();

    QTest::keyClick(input, Qt::Key_Return, Qt::ShiftModifier);
    QTest::qWait(150);
    QCOMPARE(input->toPlainText(), QStringLiteral("hello\n"));
    QCOMPARE(submitted.count(), 0);
    QVERIFY(input->height() > heightBefore);

    const int heightAfterFirst = input->height();
    QTest::keyClick(input, Qt::Key_Return, Qt::ShiftModifier);
    QTest::qWait(150);
    QCOMPARE(input->toPlainText(), QStringLiteral("hello\n\n"));
    QVERIFY(input->height() > heightAfterFirst);

    // Plain Enter still sends (sendKey defaults to "enter").
    QTest::keyClick(input, Qt::Key_Return);
    QTest::qWait(150);
    QCOMPARE(submitted.count(), 1);
    QVERIFY(input->toPlainText().isEmpty());
  }

  // Copying a sent chat (inline [imageN](lazycoder-context://...) tokens)
  // and pasting it back restores the thumbnails and keeps short labels.
  void copiedChatTokensRestoreThumbnails()
  {
    Composer composer;
    composer.resize(700, 220);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));
    QPlainTextEdit *input = composer.findChild<QPlainTextEdit *>();
    QVERIFY(input);

    QImage source(200, 120, QImage::Format_RGB32);
    source.fill(QColor(QStringLiteral("#8b5cf6")));
    QByteArray png;
    {
      QBuffer buffer(&png);
      buffer.open(QIODevice::WriteOnly);
      source.save(&buffer, "PNG");
    }
    const QString dataUrl = QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64());
    // Stand-in for the store lookup: any token resolves to this record.
    composer.setAttachmentResolver([dataUrl](const QString &, const QString &) {
      return QJsonObject{{QStringLiteral("key"), QStringLiteral("paste-recovered")},
                         {QStringLiteral("name"), QStringLiteral("pasted-image-x.png")},
                         {QStringLiteral("mime"), QStringLiteral("image/png")},
                         {QStringLiteral("dataUrl"), dataUrl}};
    });

    QGuiApplication::clipboard()->setText(
        QStringLiteral("look [pasted-image-20261213-184506-20.png](lazycoder-context://v1/image/"
                       "paste-20261213-184506-20-d7e55774) at this"));
    input->setFocus();
    QTest::keyClick(input, Qt::Key_V, Qt::ControlModifier);
    QTest::qWait(150);

    QVERIFY(input->toPlainText().contains(
        QStringLiteral("[image1](lazycoder-context://v1/image/paste-20261213-184506-20-d7e55774)")));
    QVERIFY(!input->toPlainText().contains(QStringLiteral("[pasted-image")));
    int thumbs = 0;
    for (QWidget *widget : composer.findChildren<QWidget *>()) {
      if (widget->toolTip().contains(QStringLiteral("pasted-image")) && widget->height() >= 60) ++thumbs;
    }
    QCOMPARE(thumbs, 1);
  }

  void modeMenuOffersAllModesIncludingDebug()
  {
    Composer composer;
    composer.resize(900, 300);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));

    auto *chip = composer.findChild<QWidget *>(QStringLiteral("modeChip"));
    QVERIFY(chip);
    QSignalSpy modeChanged(&composer, &Composer::modeChanged);
    QTest::mouseClick(chip, Qt::LeftButton);
    QTRY_VERIFY(composer.findChild<QWidget *>(QStringLiteral("modePopover")) != nullptr);
    QWidget *popover = composer.findChild<QWidget *>(QStringLiteral("modePopover"));
    for (const char *id : {"agent", "plan", "ask", "debug"}) {
      QVERIFY2(popover->findChild<QAbstractButton *>(
                   QStringLiteral("modeRow_") + QString::fromLatin1(id)) != nullptr, id);
    }
    auto *debugRow = popover->findChild<QAbstractButton *>(QStringLiteral("modeRow_debug"));
    QVERIFY(debugRow);
    debugRow->click();
    QCOMPARE(composer.mode(), QStringLiteral("debug"));
    QCOMPARE(modeChanged.count(), 1);
    QCOMPARE(modeChanged.first().at(0).toString(), QStringLiteral("debug"));
    QCOMPARE(chip->accessibleName(), QStringLiteral("Mode: Debug"));
    QTRY_VERIFY(composer.findChild<QWidget *>(QStringLiteral("modePopover")) == nullptr);

    // Programmatic mode changes round-trip and unknown ids fall back to Code.
    composer.setMode(QStringLiteral("plan"));
    QCOMPARE(composer.mode(), QStringLiteral("plan"));
    composer.setMode(QStringLiteral("ask"));
    QCOMPARE(composer.mode(), QStringLiteral("ask"));
    composer.setMode(QStringLiteral("agent"));
    QCOMPARE(composer.mode(), QStringLiteral("agent"));
    composer.setMode(QStringLiteral("not-a-mode"));
    QCOMPARE(composer.mode(), QStringLiteral("agent"));
  }

  void slashDebugSetsDebugMode()
  {
    Composer composer;
    composer.resize(900, 300);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));

    auto *input = composer.findChild<QPlainTextEdit *>();
    QVERIFY(input != nullptr);
    input->setFocus();
    QCOMPARE(composer.mode(), QStringLiteral("agent"));

    QSignalSpy modeChanged(&composer, &Composer::modeChanged);
    composer.setText(QStringLiteral("/debug"));
    // First Return fills the command, second submits it and switches mode.
    QTest::keyClick(input, Qt::Key_Return);
    QCOMPARE(input->toPlainText().trimmed(), QStringLiteral("/debug"));
    QCOMPARE(composer.mode(), QStringLiteral("agent"));
    QTest::keyClick(input, Qt::Key_Return);
    QCOMPARE(composer.mode(), QStringLiteral("debug"));
    QVERIFY(input->toPlainText().trimmed().isEmpty());
    QCOMPARE(modeChanged.count(), 1);
    QCOMPARE(modeChanged.first().at(0).toString(), QStringLiteral("debug"));
    auto *chip = composer.findChild<QWidget *>(QStringLiteral("modeChip"));
    QVERIFY(chip);
    QCOMPARE(chip->accessibleName(), QStringLiteral("Mode: Debug"));
  }

  void modelFavouritesToggleAndRoundTrip()
  {
    Composer composer;
    composer.resize(900, 300);
    composer.setEngineState(QStringLiteral("local"), QStringLiteral("gpt-4o-mini"),
                            {QStringLiteral("gpt-4o")}, QString(), QString(), QString(), false,
                            QStringLiteral("auto"));
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));

    composer.showModelPopover();
    auto *search = composer.findChild<QLineEdit *>();
    QVERIFY(search);
    search->setText(QStringLiteral("claude-sonnet-4-5"));
    const auto findStar = [&composer]() -> QAbstractButton * {
      for (QAbstractButton *button : composer.findChildren<QAbstractButton *>()) {
        if (button->objectName() == QStringLiteral("modelFavouriteButton")
            && button->property("modelKey").toString() == QStringLiteral("claude/claude-sonnet-4-5"))
          return button;
      }
      return nullptr;
    };
    QTRY_VERIFY(findStar() != nullptr);
    QAbstractButton *star = findStar();
    QCOMPARE(star->accessibleName(), QStringLiteral("Add to favourites"));

    QSignalSpy favouritesChanged(&composer, &Composer::favouritesChanged);
    star->click();
    QTRY_VERIFY(favouritesChanged.count() >= 1);
    QCOMPARE(favouritesChanged.first().at(0).toStringList(),
             QStringList{QStringLiteral("claude/claude-sonnet-4-5")});
    QCOMPARE(composer.favourites(), QStringList{QStringLiteral("claude/claude-sonnet-4-5")});
    QTRY_COMPARE(findStar() ? findStar()->accessibleName() : QString(),
                 QStringLiteral("Remove from favourites"));

    // Toggling again removes it; setFavourites() seeds the state without
    // emitting (the owner supplies the persisted list on open).
    findStar()->click();
    QTRY_VERIFY(favouritesChanged.count() >= 2);
    QVERIFY(favouritesChanged.at(1).at(0).toStringList().isEmpty());
    QVERIFY(composer.favourites().isEmpty());
    const int before = favouritesChanged.count();
    composer.setFavourites({QStringLiteral("local/gpt-4o")});
    QCOMPARE(composer.favourites(), QStringList{QStringLiteral("local/gpt-4o")});
    QCOMPARE(favouritesChanged.count(), before);
  }

  void modelFavouritesFilterShowsOnlyStarredAndEmptyState()
  {
    Composer composer;
    composer.resize(900, 300);
    composer.setEngineState(QStringLiteral("local"), QStringLiteral("gpt-4o-mini"),
                            {QStringLiteral("gpt-4o")}, QString(), QString(), QString(), false,
                            QStringLiteral("auto"));
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));

    const auto visibleLabel = [&composer](const QString &text) {
      for (const QLabel *label : composer.findChildren<QLabel *>()) {
        if (label->text() == text && label->isVisible()) return true;
      }
      return false;
    };
    composer.showModelPopover();
    auto *favouritesTab =
        composer.findChild<QAbstractButton *>(QStringLiteral("pickerRail_favourites"));
    QVERIFY(favouritesTab);
    favouritesTab->click();
    QTRY_VERIFY(visibleLabel(QStringLiteral("Star a model to see it here")));

    composer.setFavourites({QStringLiteral("endpoint/gpt-4o")});
    QTRY_VERIFY(visibleLabel(QStringLiteral("gpt-4o")));
    QTRY_VERIFY(!visibleLabel(QStringLiteral("gpt-4o-mini")));

    composer.setFavourites({});
    QTRY_VERIFY(visibleLabel(QStringLiteral("Star a model to see it here")));
  }

  void statusRowShowsWorkspaceAndRealUsage()
  {
    Composer composer;
    composer.resize(900, 220);
    composer.setWorkspaceInfo(QStringLiteral("Local"), QStringLiteral("feature-x"));
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));

    const auto hasLabel = [&composer](const QString &text) {
      for (const QLabel *label : composer.findChildren<QLabel *>()) {
        if (label->isVisible() && label->text() == text) return true;
      }
      return false;
    };
    QVERIFY(hasLabel(QStringLiteral("Local")));
    QVERIFY(hasLabel(QStringLiteral("feature-x")));
    QVERIFY(!hasLabel(QStringLiteral("$1.50"))); // no invented cost before data arrives

    ComposerStats stats;
    stats.sessionUsage = QJsonObject{{QStringLiteral("inputTokens"), 1500.0},
                                     {QStringLiteral("outputTokens"), 300.0},
                                     {QStringLiteral("totalTokens"), 1800.0}};
    stats.sessionTokens = 5000;
    stats.hasContext = true;
    stats.contextUsed = 50000;
    stats.contextLimit = 200000;
    stats.hasSessionCost = true;
    stats.sessionCost = 1.5;
    stats.models.append(ComposerModelUsage{QStringLiteral("gpt-4o-mini"), 1500, 300, 1.5, true});
    composer.updateStats(stats);

    QVERIFY(hasLabel(QStringLiteral("↑ 1.5k")));
    QVERIFY(hasLabel(QStringLiteral("↓ 300")));
    QVERIFY(hasLabel(QStringLiteral("$1.50")));
    QVERIFY(hasLabel(QStringLiteral("5k this session")));

    QAbstractButton *ring = nullptr;
    for (QAbstractButton *button : composer.findChildren<QAbstractButton *>()) {
      if (button->toolTip() == QStringLiteral("Context and token usage")) ring = button;
    }
    QVERIFY(ring);
    QSignalSpy compressSpy(&composer, &Composer::compressRequested);
    QTest::mouseClick(ring, Qt::LeftButton);
    QTRY_VERIFY(composer.findChild<QWidget *>(QStringLiteral("usagePopover")) != nullptr);
    QWidget *panel = composer.findChild<QWidget *>(QStringLiteral("usagePopover"));
    QVERIFY(panel);
    QVERIFY(!panel->grab().isNull());
    auto *compress = panel->findChild<QAbstractButton *>(QStringLiteral("compressContextButton"));
    QVERIFY(compress);
    QCOMPARE(compress->text(), QStringLiteral("Compress context"));
    QTest::mouseClick(compress, Qt::LeftButton);
    QCOMPARE(compressSpy.count(), 1);

    // Narrow layouts keep the context ring but drop the secondary metadata.
    composer.resize(420, 220);
    QCoreApplication::processEvents();
    QVERIFY(!hasLabel(QStringLiteral("feature-x")));
    QVERIFY(ring->isVisible());

    // The side composer hides the whole status row on request.
    auto *statusRow = composer.findChild<QWidget *>(QStringLiteral("statusRow"));
    QVERIFY(statusRow);
    QVERIFY(statusRow->isVisible());
    composer.setStatusRowVisible(false);
    QVERIFY(!statusRow->isVisible());
    QVERIFY(!ring->isVisible());
    composer.setStatusRowVisible(true);
    QVERIFY(statusRow->isVisible());
  }

  void estimatedStatsUseTildesAndFreeCostShowsZero()
  {
    Composer composer;
    composer.resize(900, 220);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));
    const auto hasLabel = [&composer](const QString &text) {
      for (const QLabel *label : composer.findChildren<QLabel *>()) {
        if (label->isVisible() && label->text() == text) return true;
      }
      return false;
    };

    ComposerStats stats;
    stats.live = true;
    stats.liveTokens = 200;
    stats.liveSpeed = 42.0;
    stats.liveSpeedEstimated = true;
    stats.inputEstimated = true;
    stats.outputEstimated = true;
    stats.contextEstimated = true;
    stats.hasContext = true;
    stats.contextUsed = 1000;
    stats.contextLimit = 200000;
    stats.sessionUsage = QJsonObject{{QStringLiteral("inputTokens"), 1000.0},
                                     {QStringLiteral("outputTokens"), 200.0},
                                     {QStringLiteral("totalTokens"), 1200.0}};
    stats.sessionTokens = 1200;
    composer.updateStats(stats);

    QVERIFY(hasLabel(QStringLiteral("↑ ~1k")));
    QVERIFY(hasLabel(QStringLiteral("↓ ~200")));
    QAbstractButton *speedPill = nullptr;
    for (QAbstractButton *button : composer.findChildren<QAbstractButton *>()) {
      if (button->toolTip() == QStringLiteral("Output speed")) speedPill = button;
    }
    QVERIFY(speedPill);
    QTRY_VERIFY(speedPill->isVisible());
    QVERIFY(speedPill->text().contains(QStringLiteral("~42.0")));

    // A reported free cost is $0.00, never treated as unknown.
    stats.hasSessionCost = true;
    stats.sessionCost = 0.0;
    stats.hasLastTurnCost = true;
    stats.lastTurnCost = 0.0;
    stats.hasInputCost = true;
    stats.inputCost = 0.5;
    stats.hasOutputCost = true;
    stats.outputCost = 0.25;
    composer.updateStats(stats);
    QVERIFY(hasLabel(QStringLiteral("$0.00")));

    QAbstractButton *ring = nullptr;
    for (QAbstractButton *button : composer.findChildren<QAbstractButton *>()) {
      if (button->toolTip() == QStringLiteral("Context and token usage")) ring = button;
    }
    QVERIFY(ring);
    QTest::mouseClick(ring, Qt::LeftButton);
    QTRY_VERIFY(composer.findChild<QWidget *>(QStringLiteral("usagePopover")) != nullptr);
    QWidget *panel = composer.findChild<QWidget *>(QStringLiteral("usagePopover"));
    QVERIFY(panel);
    QVERIFY(!panel->grab().isNull());
  }

  void toolbarChipsStaySeparatedAndModelNameVisible()
  {
    Composer composer;
    composer.setModelLabel(QStringLiteral("claude-sonnet-4-5"), true);
    composer.setWorkspaceInfo(QStringLiteral("Local"), QStringLiteral("main"));
    composer.resize(420, 220);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));

    auto *mode = composer.findChild<QAbstractButton *>(QStringLiteral("modeChip"));
    auto *access = composer.findChild<QAbstractButton *>(QStringLiteral("accessChip"));
    QAbstractButton *model = nullptr;
    for (QAbstractButton *button : composer.findChildren<QAbstractButton *>()) {
      if (button->accessibleName().startsWith(QStringLiteral("Model: "))) model = button;
    }
    QVERIFY(mode);
    QVERIFY(model);
    QVERIFY(access);
    for (int width : {420, 700, 1200}) {
      composer.resize(width, 220);
      QCoreApplication::processEvents();
      QVERIFY2(mode->geometry().right() < model->geometry().left(), qPrintable(QString::number(width)));
      QVERIFY2(model->geometry().right() < access->geometry().left(), qPrintable(QString::number(width)));
      // The model chip keeps its elided name rather than collapsing to just
      // its brand icon and effort label at the narrowest supported width.
      QVERIFY2(model->width() >= 88, qPrintable(QStringLiteral("%1: %2").arg(width).arg(model->width())));
      QVERIFY(model->geometry().right() < composer.width());
      QVERIFY(access->geometry().right() < composer.width());
    }
  }

  void accessPopoverOffersPresets()
  {
    Composer composer;
    composer.resize(900, 300);
    composer.setPermissions(true, false, false);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));

    auto *chip = composer.findChild<QWidget *>(QStringLiteral("accessChip"));
    QVERIFY(chip);
    QTest::mouseClick(chip, Qt::LeftButton);
    QTRY_VERIFY(composer.findChild<QWidget *>(QStringLiteral("accessPopover")) != nullptr);
    QWidget *popover = composer.findChild<QWidget *>(QStringLiteral("accessPopover"));
    const QPixmap popoverShot = popover->grab();
    QVERIFY(!popoverShot.isNull());
    popoverShot.save(QStringLiteral("/tmp/opencode/composer-permissions.png"));

    // The three named modes are offered; the fine-grained checkbox rows stay
    // behind them so a custom mix is still reachable.
    for (const char *id : {"read-only", "workspace-write", "danger-full-access"}) {
      QVERIFY2(popover->findChild<QAbstractButton *>(
                   QStringLiteral("accessPreset_") + QString::fromLatin1(id)) != nullptr, id);
    }

    QSignalSpy changed(&composer, &Composer::permissionsChanged);
    auto *workspaceWrite = popover->findChild<QAbstractButton *>(
        QStringLiteral("accessPreset_workspace-write"));
    QVERIFY(workspaceWrite);
    workspaceWrite->click();
    QCOMPARE(changed.count(), 1);
    QCOMPARE(changed.first().at(0).toBool(), true);
    QCOMPARE(changed.first().at(1).toBool(), true);
    QCOMPARE(changed.first().at(2).toBool(), false);
    // Choosing a mode closes the popover.
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(!composer.findChild<QWidget *>(QStringLiteral("accessPopover")));
  }

  void approvalRowsEmitGatesAndFullAccessStillConfirms()
  {
    Composer composer;
    composer.resize(900, 300);
    composer.setPermissions(true, false, false);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));

    auto *chip = composer.findChild<QWidget *>(QStringLiteral("accessChip"));
    QVERIFY(chip);
    QCOMPARE(chip->accessibleName(), QStringLiteral("Permissions: Manual"));
    QSignalSpy changed(&composer, &Composer::permissionsChanged);

    const auto openAndPick = [&composer](const QString &id) {
      auto *c = composer.findChild<QWidget *>(QStringLiteral("accessChip"));
      QVERIFY(c);
      QTest::mouseClick(c, Qt::LeftButton);
      QWidget *popover = nullptr;
      QTRY_VERIFY((popover = composer.findChild<QWidget *>(
                       QStringLiteral("accessPopover"))) != nullptr);
      auto *row = popover->findChild<QAbstractButton *>(
          QStringLiteral("accessPreset_") + id);
      QVERIFY2(row, qPrintable(id));
      row->click();
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    };
    const auto respondToConfirm = [&composer](bool accept) {
      QTimer::singleShot(0, [&composer, accept] {
        auto *dialog = composer.findChild<GlassDialog *>();
        if (!dialog) return;
        if (!accept) {
          if (auto *cancel = dialog->findChild<QAbstractButton *>(
                  QStringLiteral("glassCancelButton")))
            cancel->click();
          return;
        }
        auto *ack = dialog->findChild<QAbstractButton *>(QStringLiteral("glassAckToggle"));
        auto *confirm = dialog->findChild<QAbstractButton *>(
            QStringLiteral("glassConfirmButton"));
        if (!ack || !confirm) return;
        ack->click();
        confirm->click();
      });
    };

    openAndPick(QStringLiteral("workspace-write"));
    QCOMPARE(changed.count(), 1);
    QCOMPARE(changed.at(0).at(0).toBool(), true);
    QCOMPARE(changed.at(0).at(1).toBool(), true);
    QCOMPARE(changed.at(0).at(2).toBool(), false);
    QCOMPARE(chip->accessibleName(), QStringLiteral("Permissions: Edits"));

    openAndPick(QStringLiteral("read-only"));
    QCOMPARE(changed.count(), 2);
    QCOMPARE(changed.at(1).at(0).toBool(), true);
    QCOMPARE(changed.at(1).at(1).toBool(), false);
    QCOMPARE(changed.at(1).at(2).toBool(), false);
    QCOMPARE(chip->accessibleName(), QStringLiteral("Permissions: Manual"));

    // Full access still requires the acknowledgement dialog; cancelling it
    // leaves the gates and emits nothing.
    respondToConfirm(false);
    openAndPick(QStringLiteral("danger-full-access"));
    QCOMPARE(changed.count(), 2);
    QCOMPARE(chip->accessibleName(), QStringLiteral("Permissions: Manual"));

    respondToConfirm(true);
    openAndPick(QStringLiteral("danger-full-access"));
    QCOMPARE(changed.count(), 3);
    QCOMPARE(changed.at(2).at(0).toBool(), true);
    QCOMPARE(changed.at(2).at(1).toBool(), true);
    QCOMPARE(changed.at(2).at(2).toBool(), true);
    QCOMPARE(chip->accessibleName(), QStringLiteral("Permissions: Auto"));

    composer.setPermissions(true, false, true);
    QCOMPARE(chip->accessibleName(), QStringLiteral("Permissions: Custom"));
  }

  static void dropFiles(Composer &composer, const QStringList &paths)
  {
    QMimeData mime;
    QList<QUrl> urls;
    for (const QString &path : paths) urls << QUrl::fromLocalFile(path);
    mime.setUrls(urls);
    const QPoint at(composer.width() / 2, composer.height() / 2);
    QDragEnterEvent enter(at, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&composer, &enter);
    QDropEvent event(QPointF(at), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&composer, &event);
  }

  // Extreme files (1TB sparse stand-ins) stay path-only metadata records:
  // attaching and submitting them must not read their contents into memory.
  void extremePathOnlyAttachmentsNeverReadIntoMemory()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString pdfPath = dir.path() + QStringLiteral("/huge-1tb.pdf");
    const QString imagePath = dir.path() + QStringLiteral("/huge-1tb.png");
    {
      QFile pdf(pdfPath);
      QVERIFY(pdf.open(QIODevice::WriteOnly));
      QVERIFY(pdf.resize(1024LL * 1024 * 1024 * 1024));
    }
    {
      QFile image(imagePath);
      QVERIFY(image.open(QIODevice::WriteOnly));
      QVERIFY(image.resize(1024LL * 1024 * 1024 * 1024));
    }

    Composer composer;
    composer.resize(700, 220);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));
    QPlainTextEdit *input = composer.findChild<QPlainTextEdit *>();
    QVERIFY(input);
    QSignalSpy submitted(&composer, &Composer::submitted);

    composer.setText(QStringLiteral("inspect these"));
    dropFiles(composer, {pdfPath, imagePath});
    input->setFocus();
    input->moveCursor(QTextCursor::End);
    QTest::keyClick(input, Qt::Key_Return);
    QTest::qWait(120);
    QCOMPARE(submitted.count(), 1);

    const QString content = submitted.at(0).at(0).toString();
    QVERIFY(content.size() < 4096);
    QVERIFY(content.contains(pdfPath));
    QVERIFY(content.contains(QStringLiteral("not inlined")));
    QVERIFY(!content.contains(imagePath));

    const QJsonArray files = qvariant_cast<QJsonArray>(submitted.at(0).at(2));
    QCOMPARE(files.size(), 2);
    const QJsonObject pdfRecord = files.at(0).toObject();
    QCOMPARE(pdfRecord.value(QStringLiteral("name")).toString(), QStringLiteral("huge-1tb.pdf"));
    QCOMPARE(pdfRecord.value(QStringLiteral("path")).toString(), pdfPath);
    QCOMPARE(qint64(pdfRecord.value(QStringLiteral("size")).toDouble()),
             1024LL * 1024 * 1024 * 1024);
    QVERIFY(!pdfRecord.contains(QStringLiteral("dataUrl")));

    const QJsonObject imageRecord = files.at(1).toObject();
    QCOMPARE(imageRecord.value(QStringLiteral("name")).toString(), QStringLiteral("huge-1tb.png"));
    QCOMPARE(imageRecord.value(QStringLiteral("path")).toString(), imagePath);
    QCOMPARE(imageRecord.value(QStringLiteral("mime")).toString(), QStringLiteral("image/png"));
    QCOMPARE(qint64(imageRecord.value(QStringLiteral("size")).toDouble()),
             1024LL * 1024 * 1024 * 1024);
    QVERIFY(!imageRecord.contains(QStringLiteral("dataUrl")));
  }

  // Large-but-valid images (over the inline cap) are content-addressed into
  // the attachment store and still show a thumbnail card.
  void largeImageAttachmentExternalizesToStore()
  {
    if (memory::pressure() != memory::Pressure::Normal)
      QSKIP("externalization test expects normal memory pressure");
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QByteArray previous = qgetenv("LAZYCODER_USER_DATA");
    qputenv("LAZYCODER_USER_DATA", temp.path().toUtf8());
    const auto restore = qScopeGuard([&previous] {
      if (previous.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
      else qputenv("LAZYCODER_USER_DATA", previous);
    });

    QImage image(900, 900, QImage::Format_RGB32);
    for (int y = 0; y < image.height(); ++y) {
      QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
      for (int x = 0; x < image.width(); ++x) {
        const quint32 v = quint32(x) * 2654435761u ^ quint32(y) * 2246822519u;
        line[x] = qRgb((v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff);
      }
    }
    const QString sourcePath = temp.path() + QStringLiteral("/large.png");
    QVERIFY(image.save(sourcePath, "PNG"));
    QFile source(sourcePath);
    QVERIFY(source.open(QIODevice::ReadOnly));
    const QByteArray sourceBytes = source.readAll();
    QVERIFY(sourceBytes.size() > 512 * 1024);
    QVERIFY(sourceBytes.size() <= 5 * 1024 * 1024);
    source.close();

    Composer composer;
    composer.resize(700, 220);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));
    QPlainTextEdit *input = composer.findChild<QPlainTextEdit *>();
    QVERIFY(input);
    QSignalSpy submitted(&composer, &Composer::submitted);

    composer.setText(QStringLiteral("describe"));
    dropFiles(composer, {sourcePath});
    QTest::qWait(80);
    bool sawThumb = false;
    for (QWidget *widget : composer.findChildren<QWidget *>()) {
      if (widget->toolTip() == QStringLiteral("large.png") && widget->height() >= 60) {
        sawThumb = true;
        break;
      }
    }
    QVERIFY2(sawThumb, "large stored image should render a thumbnail card");

    input->setFocus();
    input->moveCursor(QTextCursor::End);
    QTest::keyClick(input, Qt::Key_Return);
    QTest::qWait(100);
    QCOMPARE(submitted.count(), 1);
    const QJsonArray files = qvariant_cast<QJsonArray>(submitted.at(0).at(2));
    QCOMPARE(files.size(), 1);
    const QJsonObject record = files.at(0).toObject();
    const QString storedPath = record.value(QStringLiteral("path")).toString();
    QVERIFY(storedPath != sourcePath);
    QVERIFY(attachments::isStorePath(storedPath));
    QVERIFY(!record.contains(QStringLiteral("dataUrl")));
    QCOMPARE(qint64(record.value(QStringLiteral("size")).toDouble()), sourceBytes.size());
    QString error;
    QCOMPARE(attachments::loadBytes(storedPath, 16LL * 1024 * 1024, &error), sourceBytes);
    QVERIFY(error.isEmpty());
  }

  // Pasted clipboard images are bounded by the adaptive dimension budget and
  // large PNGs go to the attachment store instead of a giant inline dataUrl.
  void pastedLargeImageIsBoundedAndStored()
  {
    if (memory::pressure() != memory::Pressure::Normal)
      QSKIP("paste externalization test expects normal memory pressure");
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QByteArray previous = qgetenv("LAZYCODER_USER_DATA");
    qputenv("LAZYCODER_USER_DATA", temp.path().toUtf8());
    const auto restore = qScopeGuard([&previous] {
      if (previous.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
      else qputenv("LAZYCODER_USER_DATA", previous);
    });

    QImage image(5000, 400, QImage::Format_RGB32);
    for (int y = 0; y < image.height(); ++y) {
      QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
      for (int x = 0; x < image.width(); ++x) {
        const quint32 v = quint32(x) * 2654435761u ^ quint32(y) * 2246822519u;
        line[x] = qRgb((v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff);
      }
    }
    QGuiApplication::clipboard()->setImage(image);

    Composer composer;
    composer.resize(700, 220);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));
    QPlainTextEdit *input = composer.findChild<QPlainTextEdit *>();
    QVERIFY(input);
    QSignalSpy submitted(&composer, &Composer::submitted);
    input->setFocus();
    input->moveCursor(QTextCursor::End);
    QTest::keyClick(input, Qt::Key_V, Qt::ControlModifier);
    QTest::qWait(200);
    QVERIFY(input->toPlainText().contains(QStringLiteral("lazycoder-context://")));

    input->moveCursor(QTextCursor::End);
    QTest::keyClick(input, Qt::Key_Return);
    QTest::qWait(120);
    QCOMPARE(submitted.count(), 1);
    const QJsonArray files = qvariant_cast<QJsonArray>(submitted.at(0).at(2));
    QCOMPARE(files.size(), 1);
    const QJsonObject record = files.at(0).toObject();
    QCOMPARE(record.value(QStringLiteral("mime")).toString(), QStringLiteral("image/png"));
    const QString storedPath = record.value(QStringLiteral("path")).toString();
    QVERIFY(attachments::isStorePath(storedPath));
    QVERIFY(!record.contains(QStringLiteral("dataUrl")));
    QString error;
    const QByteArray stored = attachments::loadBytes(storedPath, 16LL * 1024 * 1024, &error);
    QVERIFY(error.isEmpty());
    QImage decoded;
    QVERIFY(decoded.loadFromData(stored, "PNG"));
    QVERIFY(decoded.width() <= memory::maxPastedImageDimension());
    QVERIFY(decoded.height() <= memory::maxPastedImageDimension());
  }

  void composerSurfaceIsBlackInDarkTheme()
  {
    ThemeManager::instance().setTheme(QStringLiteral("charcoal-dark"));
    // The IDE applies a QPlainTextEdit rule to descendants; the composer
    // input must stay transparent so the card's black surface shows through.
    QWidget host;
    host.setStyleSheet(QStringLiteral(
        "QPlainTextEdit { background: #111111; border: 1px solid #303030; border-radius: 8px; padding: 4px 8px; }"));
    auto *composer = new Composer(&host);
    composer->setStatusRowVisible(false);
    host.resize(500, 180);
    composer->setGeometry(10, 10, 460, 150);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    QCoreApplication::processEvents();
    QImage image(composer->size(), QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    composer->render(&image);
    auto *input = composer->findChild<QPlainTextEdit *>(QStringLiteral("composerInput"));
    QVERIFY(input);
    const QPoint inputPoint = input->mapTo(composer, QPoint(input->width() - 20, 12));
    QCOMPARE(image.pixelColor(inputPoint), QColor(Qt::black));
    const QPoint toolbarPoint(composer->width() / 2, composer->height() - 4);
    QCOMPARE(image.pixelColor(toolbarPoint), QColor(Qt::black));
  }

  void snowCapCanBeDisabled()
  {
    const bool previous = snow::enabled();
    const auto restore = qScopeGuard([&] { snow::setEnabled(previous); });
    snow::setEnabled(true);
    Composer composer;
    composer.setStatusRowVisible(false);
    composer.setSnowCapEnabled(false);
    composer.resize(460, 150);
    QCOMPARE(composer.layout()->contentsMargins().top(), 0);
    composer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&composer));
    QCoreApplication::processEvents();
    QImage image(composer.size(), QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    composer.render(&image);
    QCOMPARE(image.pixelColor(QPoint(30, 4)), QColor(Qt::black));
    composer.setSnowCapEnabled(true);
    QCOMPARE(composer.layout()->contentsMargins().top(), snow::kCapRise);
  }
};

QTEST_MAIN(TestComposer)
#include "test_composer.moc"
