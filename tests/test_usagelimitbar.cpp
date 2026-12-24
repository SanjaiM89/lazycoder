#include "core/theme.h"
#include "ui/usagelimitbar.h"
#include "ui/widgets.h"

#include <QtTest>
#include <QDateTime>
#include <QLabel>

using namespace lazycoder;

namespace {

PillButton *pillWithText(QWidget &root, const QString &needle)
{
  for (PillButton *button : root.findChildren<PillButton *>()) {
    if (button->isVisible() && button->text().contains(needle)) return button;
  }
  return nullptr;
}

bool hasLabelContaining(QWidget &root, const QString &needle)
{
  for (const QLabel *label : root.findChildren<QLabel *>()) {
    if (label->text().contains(needle)) return true;
  }
  return false;
}

} // namespace

class TestUsageLimitBar : public QObject {
  Q_OBJECT
private slots:
  void init() { ThemeManager::instance().setTheme(QStringLiteral("charcoal-dark")); }

  void showsResetAndActions()
  {
    UsageLimitBar bar;
    bar.resize(780, 52);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    bar.present(QStringLiteral("Usage limit reached. Retry after 11:52 AM."), now + 10 * 60 * 1000, now);
    bar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&bar));

    QVERIFY(hasLabelContaining(bar, QStringLiteral("Usage limit reached")));
    QVERIFY(hasLabelContaining(bar, QStringLiteral("Resets")));
    QVERIFY(pillWithText(bar, QStringLiteral("Resume at reset")));
    QVERIFY(pillWithText(bar, QStringLiteral("Snooze until reset")));
  }

  void togglesCallbacksAndLabels()
  {
    UsageLimitBar bar;
    bar.resize(780, 52);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    int resumes = 0;
    int snoozes = 0;
    bar.onResumeToggled = [&resumes] { ++resumes; };
    bar.onSnoozeToggled = [&snoozes] { ++snoozes; };
    bar.present(QStringLiteral("Individual quota reached. Resets in 20m46s."),
                now + 20 * 60 * 1000, now);
    bar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&bar));

    bar.setAutoResume(true);
    QVERIFY(pillWithText(bar, QStringLiteral("Cancel auto-resume")));
    QTest::mouseClick(pillWithText(bar, QStringLiteral("Cancel auto-resume")), Qt::LeftButton);
    QCOMPARE(resumes, 1);

    bar.setSnoozed(true);
    QVERIFY(pillWithText(bar, QStringLiteral("Wake now")));
    QTest::mouseClick(pillWithText(bar, QStringLiteral("Wake now")), Qt::LeftButton);
    QCOMPARE(snoozes, 1);
  }

  void resetPassedOffersResumeNow()
  {
    UsageLimitBar bar;
    bar.resize(780, 52);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    bar.present(QStringLiteral("Usage limit reached."), now - 1000, now);
    bar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&bar));
    QVERIFY(hasLabelContaining(bar, QStringLiteral("passed")));
    QVERIFY(pillWithText(bar, QStringLiteral("Resume now")));
  }

  void unknownResetHidesActions()
  {
    UsageLimitBar bar;
    bar.resize(780, 52);
    bar.present(QStringLiteral("Usage limit reached."), 0, QDateTime::currentMSecsSinceEpoch());
    bar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&bar));
    QVERIFY(!pillWithText(bar, QStringLiteral("Resume at reset")));
    QVERIFY(!pillWithText(bar, QStringLiteral("Snooze until reset")));
    QVERIFY(hasLabelContaining(bar, QStringLiteral("unavailable")));
    bar.clear();
    QVERIFY(bar.isHidden());
  }
};

QTEST_MAIN(TestUsageLimitBar)
#include "test_usagelimitbar.moc"
