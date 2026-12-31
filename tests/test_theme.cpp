#include "core/settings.h"
#include "core/theme.h"
#include "ui/backdrop.h"

#include <QImage>
#include <QPainter>
#include <QtTest>

using namespace lazycoder;

namespace {

qreal luminance(const QColor &c)
{
  const auto channel = [](qreal v) {
    v /= 255.0;
    return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * channel(c.red()) + 0.7152 * channel(c.green()) + 0.0722 * channel(c.blue());
}

// WCAG contrast ratio; both colours must be opaque.
qreal contrast(const QColor &a, const QColor &b)
{
  const qreal la = luminance(a);
  const qreal lb = luminance(b);
  return (qMax(la, lb) + 0.05) / (qMin(la, lb) + 0.05);
}

QImage solid(const QColor &color, int width = 64, int height = 36)
{
  QImage image(width, height, QImage::Format_RGB32);
  image.fill(color);
  return image;
}

} // namespace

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
    QCOMPARE(light.violet.name(), QStringLiteral("#a66200"));
    QCOMPARE(dark.bgLayout.name(), QStringLiteral("#161616"));
    QCOMPARE(dark.composerBg.name(), QStringLiteral("#000000"));
    QCOMPARE(light.composerBg.name(), QStringLiteral("#f0f0f0"));
    QCOMPARE(dark.primary.name(), QStringLiteral("#ffffff"));
    QCOMPARE(dark.violet.name(), QStringLiteral("#fcc773"));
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

  // "violet" is the historical field name of the secondary highlight, now amber.
  void highlightTokensAcrossThemes()
  {
    const Theme dark = Theme::charcoalDark();
    QVERIFY(dark.dark);
    QCOMPARE(dark.violet.name(), QStringLiteral("#fcc773"));
    QCOMPARE(dark.violetHover.name(), QStringLiteral("#ffd696"));
    QCOMPARE(dark.violetFocus.name(), QStringLiteral("#fcc773"));
    QCOMPARE(dark.violetSoft.alpha(), 34);
    QCOMPARE(dark.violetFg.name(), QStringLiteral("#1c1c1c"));
    QCOMPARE(dark.violetGradientStart.name(), QStringLiteral("#ffd696"));
    QCOMPARE(dark.violetGradientEnd.name(), QStringLiteral("#f5b955"));
    // Selection is drawn in the highlight, so its text takes the dark ink too.
    QCOMPARE(dark.selectionFg.name(), QStringLiteral("#1c1c1c"));

    // Light theme keeps amber as a deep ink grade: #fcc773 is 1.7:1 on white.
    const Theme light = Theme::charcoalLight();
    QVERIFY(!light.dark);
    QCOMPARE(light.violet.name(), QStringLiteral("#a66200"));
    QCOMPARE(light.violetHover.name(), QStringLiteral("#8f5400"));
    QCOMPARE(light.violetFocus.name(), QStringLiteral("#b97200"));
    QCOMPARE(light.violetSoft.alpha(), 30);
    QCOMPARE(light.violetFg.name(), QStringLiteral("#ffffff"));
    QCOMPARE(light.violetGradientStart.name(), QStringLiteral("#c07a08"));
    QCOMPARE(light.violetGradientEnd.name(), QStringLiteral("#a66200"));
    QCOMPARE(light.selectionFg.name(), QStringLiteral("#ffffff"));
  }

  // ZCode-style layering: a dark content well framed by lighter chrome.
  void darkCharcoalIsLayeredAndLegibleOnEveryTier()
  {
    const Theme t = Theme::charcoalDark();
    const qreal canvas = luminance(t.bgBase);
    QVERIFY2(luminance(t.bgContainer) >= canvas + 0.012, "sidebar/dialog tier must read as a step up from the canvas");
    QVERIFY2(luminance(t.bgElevated) >= canvas + 0.012, "cards/composer tier must read as a step up from the canvas");
    QVERIFY2(luminance(t.bgSubtle) > canvas && luminance(t.bgSubtle) < luminance(t.bgContainer),
             "inset fields sit between the canvas and the chrome tier");
    QCOMPARE(t.bgLayout.name(), t.bgBase.name());

    // Text stays legible on the lighter chrome, not only on the canvas.
    for (const QColor &surface : {t.bgBase, t.bgContainer, t.bgElevated}) {
      QVERIFY2(contrast(t.textPrimary, surface) >= 7.0, "primary text");
      QVERIFY2(contrast(t.textSecondary, surface) >= 4.5, "secondary text");
      QVERIFY2(contrast(t.textTertiary, surface) >= 3.0, "tertiary text");
      QVERIFY2(contrast(t.textMuted, surface) >= 3.0, "muted text");
      QVERIFY2(contrast(t.violet, surface) >= 4.5, "highlight");
      // Edges are visible on both tiers instead of vanishing into black.
      QVERIFY2(contrast(t.border, surface) >= 1.15, "border");
      QVERIFY2(contrast(t.borderStrong, surface) >= 1.25, "strong border");
    }
    // The user bubble is fillSecondary at 55% over the canvas (threadview).
    const auto mix = [](int fill, int canvas) { return qRound(fill * 0.55 + canvas * 0.45); };
    const QColor bubble(mix(t.fillSecondary.red(), t.bgBase.red()),
                        mix(t.fillSecondary.green(), t.bgBase.green()),
                        mix(t.fillSecondary.blue(), t.bgBase.blue()));
    QVERIFY2(contrast(t.textPrimary, bubble) >= 7.0, "text on the user bubble");
  }

  // A bright wallpaper must not be allowed to wash out text: backdrop raises
  // the darkness until the brightest large patch is under its ceiling.
  void backdropRaisesDarknessForBrightWallpapers()
  {
    using namespace lazycoder::backdrop;
    QCOMPARE(dimFloorFor(QImage()), 0);
    QCOMPARE(dimFloorFor(solid(Qt::black)), 0);
    QCOMPARE(dimFloorFor(solid(QColor(QStringLiteral("#303030")))), 0);
    // Full white needs (255-110)/(255-10) = 59%.
    const int white = dimFloorFor(solid(Qt::white));
    QVERIFY2(white >= 58 && white <= 62, qPrintable(QStringLiteral("white floor %1").arg(white)));

    // A small bright highlight is tolerated; a large one is not.
    QImage mostlyDark = solid(QColor(QStringLiteral("#202020")), 100, 100);
    QVERIFY(dimFloorFor(mostlyDark) == 0);
    QPainter painter(&mostlyDark);
    painter.fillRect(0, 0, 5, 100, Qt::white);   // 5% of the area
    painter.end();
    QCOMPARE(dimFloorFor(mostlyDark), 0);
    QPainter painter2(&mostlyDark);
    painter2.fillRect(0, 0, 40, 100, Qt::white); // 45% of the area
    painter2.end();
    QVERIFY(dimFloorFor(mostlyDark) >= white - 1);

    // The window layer uses max(slider, floor); dark images keep the slider.
    const int savedBlur = blurPercent();
    loadImage(solid(Qt::white), QStringLiteral("theme-test-white"));
    QVERIFY(active());
    QCOMPARE(dimFloorPercent(), white);
    setLook(100, 20);
    QCOMPARE(effectiveDimPercent(), qMax(20, white));
    setLook(100, 80);
    QCOMPARE(effectiveDimPercent(), 80);
    loadImage(solid(Qt::black), QStringLiteral("theme-test-black"));
    QCOMPARE(dimFloorPercent(), 0);
    setLook(savedBlur, 20);
    QCOMPARE(effectiveDimPercent(), 20);
    QVERIFY(!load(QString()));
    QVERIFY(!active());
    setLook(savedBlur, 45);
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
      // The amber highlight is the secondary colour in both themes; >= 3:1
      // on surfaces, and text drawn on it stays readable.
      QVERIFY2(contrast(t.violet, t.bgBase) >= 3.0,
               qPrintable(QStringLiteral("%1: highlight %2").arg(name).arg(contrast(t.violet, t.bgBase))));
      QVERIFY2(contrast(t.violet, t.bgContainer) >= 3.0,
               qPrintable(QStringLiteral("%1: highlight on container %2").arg(name).arg(contrast(t.violet, t.bgContainer))));
      QVERIFY2(contrast(t.violetHover, t.bgBase) >= 3.0,
               qPrintable(QStringLiteral("%1: highlight hover %2").arg(name).arg(contrast(t.violetHover, t.bgBase))));
      QVERIFY2(contrast(t.violetFg, t.violet) >= 4.5,
               qPrintable(QStringLiteral("%1: ink on highlight %2").arg(name).arg(contrast(t.violetFg, t.violet))));
      QVERIFY2(contrast(t.selectionFg, t.violet) >= 4.5,
               qPrintable(QStringLiteral("%1: selection ink %2").arg(name).arg(contrast(t.selectionFg, t.violet))));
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
    const QFont code = codeFont(12);
    QCOMPARE(code.family(), QStringLiteral("JetBrains Mono"));
    QVERIFY(code.styleStrategy() & QFont::NoSubpixelAntialias);
    QCOMPARE(code.hintingPreference(), QFont::PreferVerticalHinting);
    QCOMPARE(code.featureValue(QFont::Tag("liga")), 0u);
  }
};

QTEST_MAIN(TestTheme)
#include "test_theme.moc"
