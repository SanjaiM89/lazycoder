#include "core/theme.h"

#include <QApplication>
#include <QGuiApplication>
#include <QScreen>
#include <QFontDatabase>
#include <QPalette>
#include <QStyleHints>

namespace lazycoder {

Theme Theme::forestLight()
{
  Theme t;
  t.name = QStringLiteral("forest-light");
  t.dark = false;
  t.bgLayout = QColor(QStringLiteral("#ffffff"));
  t.bgContainer = QColor(QStringLiteral("#ffffff"));
  t.bgBase = QColor(QStringLiteral("#ffffff"));
  t.bgElevated = QColor(QStringLiteral("#ffffff"));
  t.bgSubtle = QColor(QStringLiteral("#f8faf8"));
  t.bgMuted = QColor(QStringLiteral("#f2f4f2"));
  t.bgInset = QColor(QStringLiteral("#f6f6f6"));
  t.bgHover = QColor(0, 0, 0, 8);
  t.bgActive = QColor(QStringLiteral("#e8ecea"));

  t.textPrimary = QColor(QStringLiteral("#141414"));
  t.textSecondary = QColor(QStringLiteral("#636261"));
  t.textTertiary = QColor(QStringLiteral("#838280"));
  t.textMuted = QColor(QStringLiteral("#aaa9a8"));
  t.textInverse = QColor(QStringLiteral("#ffffff"));

  // [data-theme="forest-light"] in the Electron stylesheet.
  t.border = QColor(QStringLiteral("#d5dbd8"));
  t.borderSecondary = QColor(QStringLiteral("#dddddd"));
  t.borderTertiary = QColor(QStringLiteral("#e6e6e6"));
  t.borderStrong = QColor(QStringLiteral("#bcbbba"));

  t.primary = QColor(QStringLiteral("#4b6f5a"));
  t.primaryHover = QColor(QStringLiteral("#3d5e4a"));
  t.primaryActive = QColor(QStringLiteral("#428955"));
  t.primarySoft = QColor(QStringLiteral("#e8f0ea"));
  t.primarySofter = QColor(QStringLiteral("#f1f6f2"));
  t.primaryFg = QColor(QStringLiteral("#ffffff"));

  t.accent = QColor(QStringLiteral("#4b6f5a"));
  t.danger = QColor(QStringLiteral("#b73a34"));
  t.dangerSoft = QColor(QStringLiteral("#fbeceb"));
  t.warning = QColor(QStringLiteral("#a66a12"));
  t.warningSoft = QColor(QStringLiteral("#fbf3e3"));
  t.success = QColor(QStringLiteral("#3f7a57"));
  t.successSoft = QColor(QStringLiteral("#eaf4ee"));
  t.info = QColor(QStringLiteral("#386a9c"));
  t.infoSoft = QColor(QStringLiteral("#eaf1f9"));

  t.codeBg = QColor(QStringLiteral("#f6f8f6"));
  t.selection = QColor(QStringLiteral("#cfe1d6"));
  t.scrollbar = QColor(QStringLiteral("#d9ddd9"));
  t.heroTint = QColor(QStringLiteral("#f4f7f2"));
  t.statusBg = QColor(QStringLiteral("#f8faf8"));
  t.fillSecondary = QColor(QStringLiteral("#2d332e"));
  t.fillTertiary = QColor(QStringLiteral("#252b26"));
  t.shadowSm = QColor(QStringLiteral("#1013110a"));
  t.shadowMd = QColor(QStringLiteral("#10131112"));
  t.shadowLg = QColor(QStringLiteral("#10131120"));
  return t;
}

Theme Theme::forestDark()
{
  Theme t;
  t.name = QStringLiteral("forest-dark");
  t.dark = true;
  t.bgLayout = QColor(QStringLiteral("#191b1a"));
  t.bgContainer = QColor(QStringLiteral("#222523"));
  t.bgBase = QColor(QStringLiteral("#191b1a"));
  t.bgElevated = QColor(QStringLiteral("#252825"));
  t.bgSubtle = QColor(QStringLiteral("#1e211f"));
  t.bgMuted = QColor(QStringLiteral("#2d332e"));
  t.bgInset = QColor(QStringLiteral("#141615"));
  t.bgHover = QColor(255, 255, 255, 13);
  t.bgActive = QColor(QStringLiteral("#2d332e"));

  t.textPrimary = QColor(QStringLiteral("#d9dcd9"));
  t.textSecondary = QColor(QStringLiteral("#b3bab4"));
  t.textTertiary = QColor(QStringLiteral("#949d96"));
  t.textMuted = QColor(QStringLiteral("#8a948c"));
  t.textInverse = QColor(QStringLiteral("#080807"));

  t.border = QColor(QStringLiteral("#363c37"));
  t.borderSecondary = QColor(QStringLiteral("#363d37"));
  t.borderTertiary = QColor(QStringLiteral("#2d332e"));
  t.borderStrong = QColor(QStringLiteral("#404842"));

  t.primary = QColor(QStringLiteral("#4d9c61"));
  t.primaryHover = QColor(QStringLiteral("#62ad78"));
  t.primaryActive = QColor(QStringLiteral("#428955"));
  t.primarySoft = QColor(QStringLiteral("#14261c"));
  t.primarySofter = QColor(QStringLiteral("#1a2e21"));
  t.primaryFg = QColor(QStringLiteral("#080807"));

  t.accent = QColor(QStringLiteral("#73cd94"));
  t.danger = QColor(QStringLiteral("#ff4d4f"));
  t.dangerSoft = QColor(QStringLiteral("#4a1a1b"));
  t.warning = QColor(QStringLiteral("#faad14"));
  t.warningSoft = QColor(QStringLiteral("#4a4019"));
  t.success = QColor(QStringLiteral("#73cd94"));
  t.successSoft = QColor(QStringLiteral("#14261c"));
  t.info = QColor(QStringLiteral("#0b83f1"));
  t.infoSoft = QColor(QStringLiteral("#1a2838"));

  t.codeBg = QColor(QStringLiteral("#1a1d1b"));
  t.selection = QColor(QStringLiteral("#335942"));
  t.scrollbar = QColor(QStringLiteral("#363c37"));
  t.heroTint = QColor(QStringLiteral("#1b1e1c"));
  t.statusBg = QColor(QStringLiteral("#191b1a"));
  t.fillSecondary = QColor(QStringLiteral("#2d332e"));
  t.fillTertiary = QColor(QStringLiteral("#252b26"));
  t.shadowSm = QColor(0, 0, 0, 61);
  t.shadowMd = QColor(0, 0, 0, 26);
  t.shadowLg = QColor(0, 0, 0, 102);
  return t;
}

static Theme makeBeeLight()
{
  Theme t;
  t.name = QStringLiteral("bee-light");
  t.dark = false;
  t.bgLayout = QColor(QStringLiteral("#fffdf7"));
  t.bgContainer = QColor(QStringLiteral("#fffdf7"));
  t.bgBase = QColor(QStringLiteral("#fffdf7"));
  t.bgElevated = QColor(QStringLiteral("#ffffff"));
  t.bgSubtle = QColor(QStringLiteral("#fdf8ea"));
  t.bgMuted = QColor(QStringLiteral("#f8f0dc"));
  t.bgInset = QColor(QStringLiteral("#fbf5e6"));
  t.bgHover = QColor(138, 100, 16, 8);
  t.bgActive = QColor(QStringLiteral("#f2e4c2"));
  t.textPrimary = QColor(QStringLiteral("#211b10"));
  t.textSecondary = QColor(QStringLiteral("#6e634e"));
  t.textTertiary = QColor(QStringLiteral("#8d8169"));
  t.textMuted = QColor(QStringLiteral("#b1a58d"));
  t.textInverse = QColor(QStringLiteral("#ffffff"));
  t.border = QColor(QStringLiteral("#e6dcc4"));
  t.borderSecondary = QColor(QStringLiteral("#eadfc6"));
  t.borderTertiary = QColor(QStringLiteral("#f0e8d5"));
  t.borderStrong = QColor(QStringLiteral("#c9ba99"));
  t.primary = QColor(QStringLiteral("#9a6a14"));
  t.primaryHover = QColor(QStringLiteral("#7f560d"));
  t.primarySoft = QColor(QStringLiteral("#fbf0cf"));
  t.primarySofter = QColor(QStringLiteral("#fdf7e8"));
  t.primaryFg = QColor(QStringLiteral("#ffffff"));
  t.accent = QColor(QStringLiteral("#d89a1c"));
  t.danger = QColor(QStringLiteral("#b73a34"));
  t.dangerSoft = QColor(QStringLiteral("#fbeceb"));
  t.warning = QColor(QStringLiteral("#a66a12"));
  t.warningSoft = QColor(QStringLiteral("#fbf3e3"));
  t.success = QColor(QStringLiteral("#557a3e"));
  t.successSoft = QColor(QStringLiteral("#eef4e7"));
  t.info = QColor(QStringLiteral("#386a9c"));
  t.infoSoft = QColor(QStringLiteral("#eaf1f9"));
  t.codeBg = QColor(QStringLiteral("#fbf5e8"));
  t.selection = QColor(QStringLiteral("#f0dfae"));
  t.scrollbar = QColor(QStringLiteral("#ddd2bb"));
  t.heroTint = QColor(QStringLiteral("#fbf6e9"));
  t.statusBg = QColor(QStringLiteral("#fdf8ea"));
  t.shadowSm = QColor(QStringLiteral("#3a2a000a"));
  t.shadowMd = QColor(QStringLiteral("#3a2a0012"));
  t.shadowLg = QColor(QStringLiteral("#3a2a001f"));
  return t;
}

static Theme makeMintLight()
{
  Theme t;
  t.name = QStringLiteral("mint-light");
  t.dark = false;
  t.bgLayout = QColor(QStringLiteral("#fbfefc"));
  t.bgContainer = QColor(QStringLiteral("#fbfefc"));
  t.bgBase = QColor(QStringLiteral("#fbfefc"));
  t.bgElevated = QColor(QStringLiteral("#ffffff"));
  t.bgSubtle = QColor(QStringLiteral("#f3faf6"));
  t.bgMuted = QColor(QStringLiteral("#eaf5ef"));
  t.bgInset = QColor(QStringLiteral("#f5fbf7"));
  t.bgHover = QColor(15, 81, 50, 8);
  t.bgActive = QColor(QStringLiteral("#dcefe4"));
  t.textPrimary = QColor(QStringLiteral("#102019"));
  t.textSecondary = QColor(QStringLiteral("#52675c"));
  t.textTertiary = QColor(QStringLiteral("#71857a"));
  t.textMuted = QColor(QStringLiteral("#9cafa4"));
  t.textInverse = QColor(QStringLiteral("#ffffff"));
  t.border = QColor(QStringLiteral("#d2e5da"));
  t.borderSecondary = QColor(QStringLiteral("#dbe9e1"));
  t.borderTertiary = QColor(QStringLiteral("#e8f2ec"));
  t.borderStrong = QColor(QStringLiteral("#b1cabb"));
  t.primary = QColor(QStringLiteral("#2f7d68"));
  t.primaryHover = QColor(QStringLiteral("#256553"));
  t.primarySoft = QColor(QStringLiteral("#def1e9"));
  t.primarySofter = QColor(QStringLiteral("#eef9f4"));
  t.primaryFg = QColor(QStringLiteral("#ffffff"));
  t.accent = QColor(QStringLiteral("#2f7d68"));
  t.danger = QColor(QStringLiteral("#b73a34"));
  t.dangerSoft = QColor(QStringLiteral("#fbeceb"));
  t.warning = QColor(QStringLiteral("#a66a12"));
  t.warningSoft = QColor(QStringLiteral("#fbf3e3"));
  t.success = QColor(QStringLiteral("#2f7d68"));
  t.successSoft = QColor(QStringLiteral("#e4f4ed"));
  t.info = QColor(QStringLiteral("#386a9c"));
  t.infoSoft = QColor(QStringLiteral("#eaf1f9"));
  t.codeBg = QColor(QStringLiteral("#f2faf6"));
  t.selection = QColor(QStringLiteral("#c9eadc"));
  t.scrollbar = QColor(QStringLiteral("#cfdfd6"));
  t.heroTint = QColor(QStringLiteral("#f1faf5"));
  t.statusBg = QColor(QStringLiteral("#f3faf6"));
  t.shadowSm = QColor(QStringLiteral("#0b2a1d0a"));
  t.shadowMd = QColor(QStringLiteral("#0b2a1d12"));
  t.shadowLg = QColor(QStringLiteral("#0b2a1d20"));
  return t;
}

static Theme makeLightParchment()
{
  Theme t;
  t.name = QStringLiteral("light-parchment");
  t.dark = false;
  t.bgLayout = QColor(QStringLiteral("#fcfaf5"));
  t.bgContainer = QColor(QStringLiteral("#fcfaf5"));
  t.bgBase = QColor(QStringLiteral("#fcfaf5"));
  t.bgElevated = QColor(QStringLiteral("#fffdf9"));
  t.bgSubtle = QColor(QStringLiteral("#f7f2e8"));
  t.bgMuted = QColor(QStringLiteral("#f1e9db"));
  t.bgInset = QColor(QStringLiteral("#f8f3ea"));
  t.bgHover = QColor(91, 61, 28, 8);
  t.bgActive = QColor(QStringLiteral("#e9deca"));
  t.textPrimary = QColor(QStringLiteral("#231c12"));
  t.textSecondary = QColor(QStringLiteral("#675a49"));
  t.textTertiary = QColor(QStringLiteral("#897b67"));
  t.textMuted = QColor(QStringLiteral("#afa18d"));
  t.textInverse = QColor(QStringLiteral("#ffffff"));
  t.border = QColor(QStringLiteral("#e1d6c3"));
  t.borderSecondary = QColor(QStringLiteral("#e8dece"));
  t.borderTertiary = QColor(QStringLiteral("#f0e8db"));
  t.borderStrong = QColor(QStringLiteral("#c3b39b"));
  t.primary = QColor(QStringLiteral("#7a5a3a"));
  t.primaryHover = QColor(QStringLiteral("#624628"));
  t.primarySoft = QColor(QStringLiteral("#efe4d3"));
  t.primarySofter = QColor(QStringLiteral("#f8f1e6"));
  t.primaryFg = QColor(QStringLiteral("#ffffff"));
  t.accent = QColor(QStringLiteral("#8a653f"));
  t.danger = QColor(QStringLiteral("#b73a34"));
  t.dangerSoft = QColor(QStringLiteral("#fbeceb"));
  t.warning = QColor(QStringLiteral("#a66a12"));
  t.warningSoft = QColor(QStringLiteral("#fbf3e3"));
  t.success = QColor(QStringLiteral("#5d7548"));
  t.successSoft = QColor(QStringLiteral("#eef2e6"));
  t.info = QColor(QStringLiteral("#386a9c"));
  t.infoSoft = QColor(QStringLiteral("#eaf1f9"));
  t.codeBg = QColor(QStringLiteral("#f7f1e6"));
  t.selection = QColor(QStringLiteral("#e7d8bf"));
  t.scrollbar = QColor(QStringLiteral("#dbcfbb"));
  t.heroTint = QColor(QStringLiteral("#f7f1e6"));
  t.statusBg = QColor(QStringLiteral("#f7f2e8"));
  t.shadowSm = QColor(QStringLiteral("#2b1a000a"));
  t.shadowMd = QColor(QStringLiteral("#2b1a0012"));
  t.shadowLg = QColor(QStringLiteral("#2b1a001f"));
  return t;
}

static Theme makeBeeDark()
{
  Theme t;
  t.name = QStringLiteral("bee-dark");
  t.dark = true;
  t.bgLayout = QColor(QStringLiteral("#12100b"));
  t.bgContainer = QColor(QStringLiteral("#19160f"));
  t.bgBase = QColor(QStringLiteral("#14110c"));
  t.bgElevated = QColor(QStringLiteral("#201c13"));
  t.bgSubtle = QColor(QStringLiteral("#16130d"));
  t.bgMuted = QColor(QStringLiteral("#211c12"));
  t.bgInset = QColor(QStringLiteral("#100e09"));
  t.bgHover = QColor(255, 255, 255, 8);
  t.bgActive = QColor(QStringLiteral("#332b18"));
  t.textPrimary = QColor(QStringLiteral("#f7f2e6"));
  t.textSecondary = QColor(QStringLiteral("#b6ab96"));
  t.textTertiary = QColor(QStringLiteral("#8e846e"));
  t.textMuted = QColor(QStringLiteral("#6a6252"));
  t.textInverse = QColor(QStringLiteral("#12100b"));
  t.border = QColor(QStringLiteral("#332d20"));
  t.borderSecondary = QColor(QStringLiteral("#3e3728"));
  t.borderTertiary = QColor(QStringLiteral("#292418"));
  t.borderStrong = QColor(QStringLiteral("#5a5139"));
  t.primary = QColor(QStringLiteral("#e8bd63"));
  t.primaryHover = QColor(QStringLiteral("#f3ce80"));
  t.primarySoft = QColor(QStringLiteral("#332a16"));
  t.primarySofter = QColor(QStringLiteral("#241f12"));
  t.primaryFg = QColor(QStringLiteral("#1b1508"));
  t.accent = QColor(QStringLiteral("#e8bd63"));
  t.danger = QColor(QStringLiteral("#ef8a83"));
  t.dangerSoft = QColor(QStringLiteral("#351e1c"));
  t.warning = QColor(QStringLiteral("#e0b568"));
  t.warningSoft = QColor(QStringLiteral("#2f2718"));
  t.success = QColor(QStringLiteral("#b5cd8c"));
  t.successSoft = QColor(QStringLiteral("#232b18"));
  t.info = QColor(QStringLiteral("#8ebae8"));
  t.infoSoft = QColor(QStringLiteral("#1a2734"));
  t.codeBg = QColor(QStringLiteral("#1b1811"));
  t.selection = QColor(QStringLiteral("#574724"));
  t.scrollbar = QColor(QStringLiteral("#3e3728"));
  t.heroTint = QColor(QStringLiteral("#1a160f"));
  t.statusBg = QColor(QStringLiteral("#15120c"));
  t.shadowSm = QColor(0, 0, 0, 61);
  t.shadowMd = QColor(0, 0, 0, 26);
  t.shadowLg = QColor(0, 0, 0, 102);
  return t;
}

static Theme makeMintDark()
{
  Theme t;
  t.name = QStringLiteral("mint-dark");
  t.dark = true;
  t.bgLayout = QColor(QStringLiteral("#0c1210"));
  t.bgContainer = QColor(QStringLiteral("#111a16"));
  t.bgBase = QColor(QStringLiteral("#0e1512"));
  t.bgElevated = QColor(QStringLiteral("#17211c"));
  t.bgSubtle = QColor(QStringLiteral("#0f1713"));
  t.bgMuted = QColor(QStringLiteral("#18231d"));
  t.bgInset = QColor(QStringLiteral("#0b100e"));
  t.bgHover = QColor(255, 255, 255, 8);
  t.bgActive = QColor(QStringLiteral("#21352b"));
  t.textPrimary = QColor(QStringLiteral("#eef6f1"));
  t.textSecondary = QColor(QStringLiteral("#a7b9af"));
  t.textTertiary = QColor(QStringLiteral("#7e9288"));
  t.textMuted = QColor(QStringLiteral("#61746a"));
  t.textInverse = QColor(QStringLiteral("#0c1210"));
  t.border = QColor(QStringLiteral("#26362e"));
  t.borderSecondary = QColor(QStringLiteral("#304239"));
  t.borderTertiary = QColor(QStringLiteral("#1d2923"));
  t.borderStrong = QColor(QStringLiteral("#4c6357"));
  t.primary = QColor(QStringLiteral("#7fe0bd"));
  t.primaryHover = QColor(QStringLiteral("#9cebcf"));
  t.primarySoft = QColor(QStringLiteral("#1c382e"));
  t.primarySofter = QColor(QStringLiteral("#14251f"));
  t.primaryFg = QColor(QStringLiteral("#082019"));
  t.accent = QColor(QStringLiteral("#7fe0bd"));
  t.danger = QColor(QStringLiteral("#ef8a83"));
  t.dangerSoft = QColor(QStringLiteral("#351e1c"));
  t.warning = QColor(QStringLiteral("#e0b568"));
  t.warningSoft = QColor(QStringLiteral("#2f2718"));
  t.success = QColor(QStringLiteral("#7fe0bd"));
  t.successSoft = QColor(QStringLiteral("#193329"));
  t.info = QColor(QStringLiteral("#8ebae8"));
  t.infoSoft = QColor(QStringLiteral("#1a2734"));
  t.codeBg = QColor(QStringLiteral("#121c17"));
  t.selection = QColor(QStringLiteral("#2e5c4b"));
  t.scrollbar = QColor(QStringLiteral("#304239"));
  t.heroTint = QColor(QStringLiteral("#111d17"));
  t.statusBg = QColor(QStringLiteral("#0f1713"));
  t.shadowSm = QColor(0, 0, 0, 61);
  t.shadowMd = QColor(0, 0, 0, 26);
  t.shadowLg = QColor(0, 0, 0, 102);
  return t;
}

static Theme makeParchmentDark()
{
  Theme t;
  t.name = QStringLiteral("parchment-dark");
  t.dark = true;
  t.bgLayout = QColor(QStringLiteral("#12100d"));
  t.bgContainer = QColor(QStringLiteral("#1a1712"));
  t.bgBase = QColor(QStringLiteral("#15120e"));
  t.bgElevated = QColor(QStringLiteral("#211d16"));
  t.bgSubtle = QColor(QStringLiteral("#17140f"));
  t.bgMuted = QColor(QStringLiteral("#231f17"));
  t.bgInset = QColor(QStringLiteral("#100e0b"));
  t.bgHover = QColor(255, 255, 255, 8);
  t.bgActive = QColor(QStringLiteral("#342d22"));
  t.textPrimary = QColor(QStringLiteral("#f2ebdf"));
  t.textSecondary = QColor(QStringLiteral("#b8ab99"));
  t.textTertiary = QColor(QStringLiteral("#8f8371"));
  t.textMuted = QColor(QStringLiteral("#6b6153"));
  t.textInverse = QColor(QStringLiteral("#12100d"));
  t.border = QColor(QStringLiteral("#342d22"));
  t.borderSecondary = QColor(QStringLiteral("#40382b"));
  t.borderTertiary = QColor(QStringLiteral("#29241b"));
  t.borderStrong = QColor(QStringLiteral("#5e523f"));
  t.primary = QColor(QStringLiteral("#d8b590"));
  t.primaryHover = QColor(QStringLiteral("#e6c8a8"));
  t.primarySoft = QColor(QStringLiteral("#33291d"));
  t.primarySofter = QColor(QStringLiteral("#241d14"));
  t.primaryFg = QColor(QStringLiteral("#1b140b"));
  t.accent = QColor(QStringLiteral("#d8b590"));
  t.danger = QColor(QStringLiteral("#ef8a83"));
  t.dangerSoft = QColor(QStringLiteral("#351e1c"));
  t.warning = QColor(QStringLiteral("#e0b568"));
  t.warningSoft = QColor(QStringLiteral("#2f2718"));
  t.success = QColor(QStringLiteral("#b9c89a"));
  t.successSoft = QColor(QStringLiteral("#262b1a"));
  t.info = QColor(QStringLiteral("#8ebae8"));
  t.infoSoft = QColor(QStringLiteral("#1a2734"));
  t.codeBg = QColor(QStringLiteral("#1c1812"));
  t.selection = QColor(QStringLiteral("#55452f"));
  t.scrollbar = QColor(QStringLiteral("#40382b"));
  t.heroTint = QColor(QStringLiteral("#1a1611"));
  t.statusBg = QColor(QStringLiteral("#15120e"));
  t.shadowSm = QColor(0, 0, 0, 61);
  t.shadowMd = QColor(0, 0, 0, 26);
  t.shadowLg = QColor(0, 0, 0, 102);
  return t;
}

Theme Theme::byName(const QString &name)
{
  if (name == QStringLiteral("forest-light") || name == QStringLiteral("light")) return forestLight();
  if (name == QStringLiteral("forest-dark") || name == QStringLiteral("dark")) return forestDark();
  if (name == QStringLiteral("bee-light")) return makeBeeLight();
  if (name == QStringLiteral("mint-light")) return makeMintLight();
  if (name == QStringLiteral("light-parchment")) return makeLightParchment();
  if (name == QStringLiteral("bee-dark")) return makeBeeDark();
  if (name == QStringLiteral("mint-dark")) return makeMintDark();
  if (name == QStringLiteral("parchment-dark")) return makeParchmentDark();
  if (name.isEmpty() || name == QStringLiteral("system")) {
    // Follow the desktop colour scheme the way the shipped client does. When
    // the platform does not report one, the light theme is the default because
    // that is the shipped default (forest-light).
    bool dark = false;
    if (qApp) {
      const Qt::ColorScheme scheme = qApp->styleHints()->colorScheme();
      dark = scheme == Qt::ColorScheme::Dark;
    }
    return dark ? forestDark() : forestLight();
  }
  // An unknown name falls back to the theme index.html sets.
  return forestDark();
}

QStringList Theme::names()
{
  return {QStringLiteral("system"), QStringLiteral("forest-dark"), QStringLiteral("forest-light"),
          QStringLiteral("bee-light"), QStringLiteral("mint-light"), QStringLiteral("light-parchment"),
          QStringLiteral("bee-dark"), QStringLiteral("mint-dark"), QStringLiteral("parchment-dark")};
}

QColor Theme::alpha(const QColor &color, qreal opacity) const
{
  QColor out = color;
  out.setAlphaF(qBound(0.0, opacity, 1.0));
  return out;
}

static QString pickFamily(const QStringList &candidates)
{
  const QStringList families = QFontDatabase::families();
  for (const QString &candidate : candidates) {
    if (families.contains(candidate)) return candidate;
  }
  return QString();
}

static QString sansFamily()
{
  static const QString family = [] {
    const QString picked = pickFamily({QStringLiteral("Inter"), QStringLiteral("SF Pro Text"),
                                       QStringLiteral("Segoe UI"), QStringLiteral("Ubuntu"),
                                       QStringLiteral("Cantarell"), QStringLiteral("Noto Sans")});
    return picked.isEmpty() ? QStringLiteral("Sans Serif") : picked;
  }();
  return family;
}

static QString monoFamily()
{
  static const QString family = [] {
    const QString picked = pickFamily({QStringLiteral("JetBrains Mono"), QStringLiteral("Cascadia Code"),
                                       QStringLiteral("Fira Code"), QStringLiteral("SF Mono"),
                                       QStringLiteral("Menlo"), QStringLiteral("DejaVu Sans Mono"),
                                       QStringLiteral("Liberation Mono")});
    return picked.isEmpty() ? QStringLiteral("Monospace") : picked;
  }();
  return family;
}

static qreal g_uiFontScale = 1.0;

void setUiFontScale(qreal scale)
{
  g_uiFontScale = qBound<qreal>(0.4, scale, 3.0);
}

qreal uiFontScale()
{
  return g_uiFontScale;
}

static bool g_uiAnimationsEnabled = true;

void setUiAnimationsEnabled(bool enabled)
{
  g_uiAnimationsEnabled = enabled;
}

bool uiAnimationsEnabled()
{
  return g_uiAnimationsEnabled;
}

static void setFractionalPixelSize(QFont &font, qreal pixelSize)
{
  // QFont has no fractional pixel setter; go through points at the logical DPI
  // so CSS-style sizes like 12.5px land closer than integer rounding.
  qreal dpi = 96.0;
  if (const QScreen *screen = QGuiApplication::primaryScreen()) dpi = screen->logicalDotsPerInchX();
  font.setPointSizeF(pixelSize * g_uiFontScale * 72.0 / dpi);
}

QFont uiFont(qreal pixelSize, int weight, bool italic)
{
  QFont font(sansFamily());
  setFractionalPixelSize(font, pixelSize);
  font.setWeight(QFont::Weight(weight));
  font.setItalic(italic);
  font.setHintingPreference(QFont::PreferFullHinting);
  return font;
}

QFont displayFont(qreal pixelSize, int weight)
{
  QFont font = uiFont(pixelSize, weight);
  // styles.css .home-title: letter-spacing -0.045em.
  font.setLetterSpacing(QFont::AbsoluteSpacing, -0.045 * pixelSize * g_uiFontScale);
  return font;
}

QFont codeFont(qreal pixelSize)
{
  QFont font(monoFamily());
  setFractionalPixelSize(font, pixelSize);
  font.setStyleHint(QFont::Monospace);
  return font;
}

void applyApplicationPalette(const Theme &theme)
{
  if (!qApp) return;
  QPalette palette;
  palette.setColor(QPalette::Window, theme.bgLayout);
  palette.setColor(QPalette::WindowText, theme.textPrimary);
  palette.setColor(QPalette::Base, theme.bgContainer);
  palette.setColor(QPalette::AlternateBase, theme.bgSubtle);
  palette.setColor(QPalette::Text, theme.textPrimary);
  palette.setColor(QPalette::Button, theme.bgContainer);
  palette.setColor(QPalette::ButtonText, theme.textPrimary);
  palette.setColor(QPalette::BrightText, theme.danger);
  palette.setColor(QPalette::Highlight, theme.selection);
  palette.setColor(QPalette::HighlightedText, theme.textPrimary);
  palette.setColor(QPalette::ToolTipBase, theme.bgElevated);
  palette.setColor(QPalette::ToolTipText, theme.textPrimary);
  palette.setColor(QPalette::PlaceholderText, theme.textMuted);
  palette.setColor(QPalette::Link, theme.info);
  palette.setColor(QPalette::Disabled, QPalette::WindowText, theme.textMuted);
  palette.setColor(QPalette::Disabled, QPalette::Text, theme.textMuted);
  palette.setColor(QPalette::Disabled, QPalette::ButtonText, theme.textMuted);
  qApp->setPalette(palette);
}

ThemeManager &ThemeManager::instance()
{
  static ThemeManager manager;
  return manager;
}

ThemeManager::ThemeManager(QObject *parent) : QObject(parent) {}

void ThemeManager::refresh()
{
  emit changed();
}

void ThemeManager::setTheme(const QString &name)
{
  Theme next = Theme::byName(name);
  if (next.name == theme_.name) return;
  theme_ = next;
  emit changed();
}

} // namespace lazycoder
