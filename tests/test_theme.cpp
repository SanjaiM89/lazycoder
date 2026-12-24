#include "core/settings.h"
#include "core/theme.h"

#include <QtTest>

using namespace lazycoder;

class TestTheme : public QObject {
  Q_OBJECT
private slots:
  void charcoalThemesMatchDesignTokens()
  {
    const Theme light = Theme::charcoalLight();
    const Theme dark = Theme::charcoalDark();
    QCOMPARE(light.name, QStringLiteral("charcoal-light"));
    QCOMPARE(dark.name, QStringLiteral("charcoal-dark"));
    QCOMPARE(light.bgLayout.name(), QStringLiteral("#f8f8f8"));
    QCOMPARE(light.primary.name(), QStringLiteral("#000000"));
    QCOMPARE(light.violet.name(), QStringLiteral("#6d3fe0"));
    QCOMPARE(dark.bgLayout.name(), QStringLiteral("#161616"));
    QCOMPARE(dark.primary.name(), QStringLiteral("#ffffff"));
    QCOMPARE(dark.violet.name(), QStringLiteral("#9a73f8"));
    QVERIFY(!light.dark);
    QVERIFY(dark.dark);
    for (const Theme &t : {light, dark}) {
      QCOMPARE(t.focusRing.name(), t.violetFocus.name());
      QVERIFY(t.violetSoft.isValid());
      QVERIFY(t.violetHover.isValid());
      QVERIFY(t.violetFg.isValid());
    }
  }

  void onlyTwoThemesRemain()
  {
    const QStringList names = Theme::names();
    QCOMPARE(names, (QStringList{QStringLiteral("charcoal-dark"), QStringLiteral("charcoal-light")}));
    QVERIFY(!names.contains(QStringLiteral("system")));
    QVERIFY(!names.contains(QStringLiteral("quantum-dark")));
    QVERIFY(!names.contains(QStringLiteral("acid-dark")));
    QVERIFY(!names.contains(QStringLiteral("forest-light")));
  }

  void byNameResolvesShippedThemesAndMigratesOldNames()
  {
    QCOMPARE(Theme::byName(QStringLiteral("charcoal-dark")).name, QStringLiteral("charcoal-dark"));
    QCOMPARE(Theme::byName(QStringLiteral("charcoal-light")).name, QStringLiteral("charcoal-light"));
    // Unknown / empty / system / old dark themes -> charcoal-dark.
    for (const QString &name : {QStringLiteral(""), QStringLiteral("system"),
                                QStringLiteral("unknown"), QStringLiteral("quantum-dark"),
                                QStringLiteral("acid-dark"), QStringLiteral("forest-dark"),
                                QStringLiteral("blue-dark"), QStringLiteral("macos-dark"),
                                QStringLiteral("anderson-dark")}) {
      QCOMPARE(Theme::byName(name).name, QStringLiteral("charcoal-dark"));
      QCOMPARE(Theme::migrateName(name), QStringLiteral("charcoal-dark"));
    }
    // Old light themes -> charcoal-light.
    for (const QString &name : {QStringLiteral("quantum-light"), QStringLiteral("acid-light"),
                                QStringLiteral("forest-light"), QStringLiteral("blue-light"),
                                QStringLiteral("macos-light"), QStringLiteral("anderson-light"),
                                QStringLiteral("bee-light"), QStringLiteral("mint-light"),
                                QStringLiteral("light-parchment"), QStringLiteral("light"),
                                QStringLiteral("charcoal-light")}) {
      QCOMPARE(Theme::byName(name).name, QStringLiteral("charcoal-light"));
      QCOMPARE(Theme::migrateName(name), QStringLiteral("charcoal-light"));
    }
  }

  void savedSettingsMigrateThemes()
  {
    AppSettings settings;
    settings.theme = QStringLiteral("quantum-light");
    settings.sanitize();
    QCOMPARE(settings.theme, QStringLiteral("charcoal-light"));
    settings.theme = QStringLiteral("forest-light");
    settings.sanitize();
    QCOMPARE(settings.theme, QStringLiteral("charcoal-light"));
    settings.theme = QStringLiteral("quantum-dark");
    settings.sanitize();
    QCOMPARE(settings.theme, QStringLiteral("charcoal-dark"));
    settings.theme = QStringLiteral("system");
    settings.sanitize();
    QCOMPARE(settings.theme, QStringLiteral("charcoal-dark"));
    settings.theme = QStringLiteral("mystery");
    settings.sanitize();
    QCOMPARE(settings.theme, QStringLiteral("charcoal-dark"));
  }

  void violetTokensAcrossThemes()
  {
    const Theme dark = Theme::charcoalDark();
    QVERIFY(dark.dark);
    QCOMPARE(dark.violet.name(), QStringLiteral("#9a73f8"));
    QCOMPARE(dark.violetHover.name(), QStringLiteral("#b197fb"));
    QCOMPARE(dark.violetFocus.name(), QStringLiteral("#a585f9"));
    QCOMPARE(dark.violetSoft.alpha(), 38);
    QCOMPARE(dark.violetFg.name(), QStringLiteral("#1c1c1c"));
    QCOMPARE(dark.violetGradientStart.name(), QStringLiteral("#b197fb"));
    QCOMPARE(dark.violetGradientEnd.name(), QStringLiteral("#9a73f8"));

    const Theme light = Theme::charcoalLight();
    QVERIFY(!light.dark);
    QCOMPARE(light.violet.name(), QStringLiteral("#6d3fe0"));
    QCOMPARE(light.violetHover.name(), QStringLiteral("#5b2fc9"));
    QCOMPARE(light.violetFocus.name(), QStringLiteral("#6d3fe0"));
    QCOMPARE(light.violetSoft.alpha(), 28);
    QCOMPARE(light.violetFg.name(), QStringLiteral("#ffffff"));
    QCOMPARE(light.violetGradientStart.name(), QStringLiteral("#8558ee"));
    QCOMPARE(light.violetGradientEnd.name(), QStringLiteral("#6d3fe0"));
    QCOMPARE(light.selectionFg.name(), QStringLiteral("#ffffff"));
  }

  void managerKeepsOneTheme()
  {
    ThemeManager &manager = ThemeManager::instance();
    manager.setTheme(QStringLiteral("charcoal-light"));
    QCOMPARE(manager.theme().name, QStringLiteral("charcoal-light"));
    QVERIFY(!manager.isDark());
    manager.setTheme(QStringLiteral("charcoal-dark"));
    QVERIFY(manager.isDark());
    // Old saved names resolve to the new set.
    manager.setTheme(QStringLiteral("forest-light"));
    QCOMPARE(manager.theme().name, QStringLiteral("charcoal-light"));
    manager.setTheme(QStringLiteral("charcoal-dark"));
  }

  void everyThemeIsCompleteAndLegible()
  {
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
      QVERIFY2(contrast(t.textSecondary, t.bgBase) >= 3.0,
               qPrintable(QStringLiteral("%1: secondary text %2").arg(name).arg(contrast(t.textSecondary, t.bgBase))));
      // Violet is the secondary colour in both themes; >= 3:1 on surfaces.
      QVERIFY2(contrast(t.violet, t.bgBase) >= 3.0,
               qPrintable(QStringLiteral("%1: violet %2").arg(name).arg(contrast(t.violet, t.bgBase))));
      QVERIFY2(contrast(t.violet, t.bgContainer) >= 3.0,
               qPrintable(QStringLiteral("%1: violet on container %2").arg(name).arg(contrast(t.violet, t.bgContainer))));
      QVERIFY2(contrast(t.violetHover, t.bgBase) >= 3.0,
               qPrintable(QStringLiteral("%1: violetHover %2").arg(name).arg(contrast(t.violetHover, t.bgBase))));
      QVERIFY2(contrast(t.violet, t.bgBase) >= 3.0, qPrintable(name));
    }
  }

  void alphaHelperClamps()
  {
    const Theme theme = Theme::charcoalDark();
    QVERIFY(qAbs(theme.alpha(theme.primary, 0.5).alphaF() - 0.5) < 0.01);
    QCOMPARE(theme.alpha(theme.primary, 2.0).alphaF(), 1.0);
  }

  void fontsAreAvailable()
  {
    const QFont font = uiFont(13);
    QVERIFY(!font.family().isEmpty());
    QVERIFY(font.pointSizeF() > 9.0 && font.pointSizeF() < 10.5);
    QVERIFY(uiFont(12.5).pointSizeF() < uiFont(13).pointSizeF());
    QVERIFY(!codeFont(12).family().isEmpty());
  }
};

QTEST_MAIN(TestTheme)
#include "test_theme.moc"
