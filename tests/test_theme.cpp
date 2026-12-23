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

  void composerVioletTokensAcrossOfferedThemes()
  {
    // Section 3: dark tokens are the in-class defaults used by both dark
    // themes; the two light themes override them with the deep violet set.
    const QStringList darkThemes{QStringLiteral("charcoal-dark"), QStringLiteral("quantum-dark")};
    const QStringList lightThemes{QStringLiteral("charcoal-light"), QStringLiteral("quantum-light")};
    for (const QString &name : darkThemes) {
      const Theme t = Theme::byName(name);
      QVERIFY2(t.dark, qPrintable(name));
      QCOMPARE(t.violet.name(), QStringLiteral("#9a73f8"));
      QCOMPARE(t.violetHover.name(), QStringLiteral("#b197fb"));
      QCOMPARE(t.violetFocus.name(), QStringLiteral("#a585f9"));
      QCOMPARE(t.violetSoft.alpha(), 38);
      QCOMPARE(t.violetFg.name(), QStringLiteral("#1c1c1c"));
      QCOMPARE(t.violetGradientStart.name(), QStringLiteral("#b197fb"));
      QCOMPARE(t.violetGradientEnd.name(), QStringLiteral("#9a73f8"));
      QCOMPARE(t.modePlan.name(), QStringLiteral("#f08a3c"));
      QCOMPARE(t.modeAsk.name(), QStringLiteral("#2fc46b"));
      QCOMPARE(t.modeDebug.name(), QStringLiteral("#ef4a4a"));
      QVERIFY(t.selectionFg.isValid());
    }
    for (const QString &name : lightThemes) {
      const Theme t = Theme::byName(name);
      QVERIFY2(!t.dark, qPrintable(name));
      QCOMPARE(t.violet.name(), QStringLiteral("#6d3fe0"));
      QCOMPARE(t.violetHover.name(), QStringLiteral("#5b2fc9"));
      QCOMPARE(t.violetFocus.name(), QStringLiteral("#6d3fe0"));
      QCOMPARE(t.violetSoft.alpha(), 28);
      QCOMPARE(t.violetFg.name(), QStringLiteral("#ffffff"));
      QCOMPARE(t.violetGradientStart.name(), QStringLiteral("#8558ee"));
      QCOMPARE(t.violetGradientEnd.name(), QStringLiteral("#6d3fe0"));
      QCOMPARE(t.modePlan.name(), QStringLiteral("#f08a3c"));
      QCOMPARE(t.modeAsk.name(), QStringLiteral("#2fc46b"));
      QCOMPARE(t.modeDebug.name(), QStringLiteral("#ef4a4a"));
      QCOMPARE(t.selectionFg.name(), QStringLiteral("#ffffff"));
    }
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

  void macosThemesUseSystemAppearance()
  {
    const Theme light = Theme::macosLight();
    QCOMPARE(light.name, QStringLiteral("macos-light"));
    QVERIFY(!light.dark);
    QCOMPARE(light.primary.name(), QStringLiteral("#007aff"));
    QCOMPARE(light.bgBase.name(), QStringLiteral("#ffffff"));
    QCOMPARE(light.danger.name(), QStringLiteral("#ff3b30"));
    const Theme dark = Theme::macosDark();
    QCOMPARE(dark.name, QStringLiteral("macos-dark"));
    QVERIFY(dark.dark);
    QCOMPARE(dark.primary.name(), QStringLiteral("#0a84ff"));
    QCOMPARE(Theme::byName(QStringLiteral("macos-dark")).name, QStringLiteral("macos-dark"));
    QCOMPARE(Theme::byName(QStringLiteral("macos-light")).name, QStringLiteral("macos-light"));
    QVERIFY(Theme::names().contains(QStringLiteral("macos-light")));
  }

  void everyThemeIsCompleteAndLegible()
  {
    // HIG accessibility: text must stay readable on its surface. WCAG AA asks
    // 4.5:1 for body text and 3:1 for large text and UI components.
    const auto luminance = [](const QColor &c) {
      const auto channel = [](qreal v) {
        v /= 255.0;
        return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
      };
      return 0.2126 * channel(c.red()) + 0.7152 * channel(c.green()) + 0.0722 * channel(c.blue());
    };
    const auto contrast = [&luminance](const QColor &a, const QColor &b) {
      const qreal la = luminance(a);
      const qreal lb = luminance(b);
      return (qMax(la, lb) + 0.05) / (qMin(la, lb) + 0.05);
    };
    for (const QString &name : Theme::names()) {
      if (name == QStringLiteral("system")) continue;
      const Theme t = Theme::byName(name);
      QVERIFY2(t.bgBase.isValid() && t.textPrimary.isValid() && t.primary.isValid(),
               qPrintable(name));
      QVERIFY2(contrast(t.textPrimary, t.bgBase) >= 4.5,
               qPrintable(QStringLiteral("%1: primary text %2").arg(name).arg(contrast(t.textPrimary, t.bgBase))));
      QVERIFY2(contrast(t.textPrimary, t.bgContainer) >= 4.5,
               qPrintable(QStringLiteral("%1: text on container %2").arg(name).arg(contrast(t.textPrimary, t.bgContainer))));
      QVERIFY2(contrast(t.primaryFg, t.primary) >= 3.0,
               qPrintable(QStringLiteral("%1: primary button %2").arg(name).arg(contrast(t.primaryFg, t.primary))));
      QVERIFY2(contrast(t.danger, t.bgBase) >= 3.0,
               qPrintable(QStringLiteral("%1: danger %2").arg(name).arg(contrast(t.danger, t.bgBase))));
      // Secondary text is used for metadata and section subtitles (large-ish
      // UI text), so the 3:1 component threshold applies.
      QVERIFY2(contrast(t.textSecondary, t.bgBase) >= 3.0,
               qPrintable(QStringLiteral("%1: secondary text %2").arg(name).arg(contrast(t.textSecondary, t.bgBase))));
    }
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
