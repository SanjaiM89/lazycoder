#include "core/theme.h"

#include <QtTest>

using namespace lazycoder;

class TestTheme : public QObject {
  Q_OBJECT
private slots:
  void lightAndDarkMatchTheDesignTokens()
  {
    const Theme light = Theme::forestLight();
    const Theme dark = Theme::forestDark();
    QCOMPARE(light.bgLayout.name(), QStringLiteral("#ffffff"));
    QCOMPARE(light.textPrimary.name(), QStringLiteral("#141414"));
    QCOMPARE(dark.bgLayout.name(), QStringLiteral("#191b1a"));
    QCOMPARE(dark.bgContainer.name(), QStringLiteral("#222523"));
    QCOMPARE(dark.accent.name(), QStringLiteral("#73cd94"));
    QVERIFY(!light.dark);
    QVERIFY(dark.dark);
  }

  void byNameResolvesTheShippedDefault()
  {
    QCOMPARE(Theme::byName(QStringLiteral("quantum-light")).name, QStringLiteral("quantum-light"));
    QCOMPARE(Theme::byName(QStringLiteral("acid-light")).name, QStringLiteral("acid-light"));
    QCOMPARE(Theme::byName(QStringLiteral("anderson-light")).name, QStringLiteral("anderson-light"));
    QCOMPARE(Theme::byName(QStringLiteral("blue-light")).name, QStringLiteral("blue-light"));
    QCOMPARE(Theme::byName(QStringLiteral("forest-light")).name, QStringLiteral("forest-light"));
    QCOMPARE(Theme::byName(QStringLiteral("dark")).name, QStringLiteral("quantum-dark"));
    // An unknown name resolves to the shipped default (quantum-dark).
    QCOMPARE(Theme::byName(QStringLiteral("unknown")).name, QStringLiteral("quantum-dark"));
    // An empty name means "follow the desktop colour scheme".
    const QString systemTheme = Theme::byName(QString()).name;
    QVERIFY(systemTheme == QStringLiteral("quantum-light") || systemTheme == QStringLiteral("quantum-dark"));
  }

  void quantumThemesAreWired()
  {
    // Everforest-slate surfaces with warm cream text and muted sage accents.
    const Theme dark = Theme::quantumDark();
    QVERIFY(dark.dark);
    QCOMPARE(dark.bgLayout.name(), QStringLiteral("#212629"));
    QCOMPARE(dark.bgBase.name(), QStringLiteral("#22272a"));
    QCOMPARE(dark.bgActive.name(), QStringLiteral("#334037"));
    QCOMPARE(dark.codeBg.name(), QStringLiteral("#1e2326"));
    QCOMPARE(dark.primary.name(), QStringLiteral("#9ab580"));
    QCOMPARE(dark.accent.name(), QStringLiteral("#8eb8ab"));
    QCOMPARE(dark.textPrimary.name(), QStringLiteral("#d4d0c2"));
    QVERIFY(dark.fillSecondary.isValid());
    const Theme light = Theme::quantumLight();
    QVERIFY(!light.dark);
    QCOMPARE(light.primary.name(), QStringLiteral("#567559"));
    QCOMPARE(light.accent.name(), QStringLiteral("#4d8078"));
    QVERIFY(Theme::names().contains(QStringLiteral("quantum-dark")));
    QVERIFY(Theme::names().contains(QStringLiteral("quantum-light")));
    QVERIFY(Theme::names().contains(QStringLiteral("acid-dark")));
    QVERIFY(Theme::names().contains(QStringLiteral("anderson-dark")));
    QVERIFY(Theme::names().contains(QStringLiteral("blue-dark")));
  }

  void measuredLightTokens()
  {
    // [data-theme="forest-light"] custom properties of styles.css.
    const Theme light = Theme::forestLight();
    QCOMPARE(light.textSecondary.name(), QStringLiteral("#636261"));
    QCOMPARE(light.textTertiary.name(), QStringLiteral("#838280"));
    QCOMPARE(light.border.name(), QStringLiteral("#d5dbd8"));
    QCOMPARE(light.borderTertiary.name(), QStringLiteral("#e6e6e6"));
    QCOMPARE(light.primary.name(), QStringLiteral("#4b6f5a"));
    QCOMPARE(light.primaryFg.name(), QStringLiteral("#ffffff"));
    // The light theme keeps the dark fills, exactly like the stylesheet :root.
    QCOMPARE(Theme::forestDark().fillSecondary.name(), QStringLiteral("#2d332e"));
    QCOMPARE(Theme::forestDark().primary.name(), QStringLiteral("#4d9c61"));
  }

  void managerKeepsOneTheme()
  {
    ThemeManager &manager = ThemeManager::instance();
    manager.setTheme(QStringLiteral("forest-light"));
    QCOMPARE(manager.theme().name, QStringLiteral("forest-light"));
    QVERIFY(!manager.isDark());
    manager.setTheme(QStringLiteral("forest-dark"));
    QVERIFY(manager.isDark());
  }

  void alphaHelperClamps()
  {
    const Theme theme = Theme::forestDark();
    QVERIFY(qAbs(theme.alpha(theme.primary, 0.5).alphaF() - 0.5) < 0.01);
    QCOMPARE(theme.alpha(theme.primary, 2.0).alphaF(), 1.0);
  }

  void fontsAreAvailable()
  {
    const QFont font = uiFont(13);
    QVERIFY(!font.family().isEmpty());
    // Sizes are set fractionally through points (12.5px must stay below 13px).
    QVERIFY(font.pointSizeF() > 9.0 && font.pointSizeF() < 10.5);
    QVERIFY(uiFont(12.5).pointSizeF() < uiFont(13).pointSizeF());
    QVERIFY(!codeFont(12).family().isEmpty());
  }
};

QTEST_MAIN(TestTheme)
#include "test_theme.moc"
