#include "core/theme.h"

#include <QApplication>
#include <QGuiApplication>
#include <QScreen>
#include <QFontDatabase>
#include <QPalette>
#include <QStyleHints>
#include <QHash>
#include <QMutex>
#include <bit>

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

// Acid Lime Quantum: deep green-black surfaces, acid-lime primary and a
// mint-cyan accent - the entangled-pair duotone in its high-voltage form.
Theme Theme::acidDark()
{
  Theme t;
  t.name = QStringLiteral("acid-dark");
  t.dark = true;
  t.bgLayout = QColor(QStringLiteral("#0a120c"));
  t.bgContainer = QColor(QStringLiteral("#0f1a11"));
  t.bgBase = QColor(QStringLiteral("#0c150e"));
  t.bgElevated = QColor(QStringLiteral("#16241a"));
  t.bgSubtle = QColor(QStringLiteral("#0e1a10"));
  t.bgMuted = QColor(QStringLiteral("#1d2f21"));
  t.bgInset = QColor(QStringLiteral("#060d08"));
  t.bgHover = QColor(255, 255, 255, 10);
  t.bgActive = QColor(QStringLiteral("#243d2b"));
  t.textPrimary = QColor(QStringLiteral("#eef7e9"));
  t.textSecondary = QColor(QStringLiteral("#a9c4a8"));
  t.textTertiary = QColor(QStringLiteral("#82a184"));
  t.textMuted = QColor(QStringLiteral("#5f7d63"));
  t.textInverse = QColor(QStringLiteral("#0a120c"));
  t.border = QColor(QStringLiteral("#263a2b"));
  t.borderSecondary = QColor(QStringLiteral("#2f4734"));
  t.borderTertiary = QColor(QStringLiteral("#1e2e22"));
  t.borderStrong = QColor(QStringLiteral("#3d5a45"));
  t.primary = QColor(QStringLiteral("#a3e635"));
  t.primaryHover = QColor(QStringLiteral("#bef264"));
  t.primaryActive = QColor(QStringLiteral("#84cc16"));
  t.primarySoft = QColor(QStringLiteral("#1e3310"));
  t.primarySofter = QColor(QStringLiteral("#16260c"));
  t.primaryFg = QColor(QStringLiteral("#12200a"));
  t.accent = QColor(QStringLiteral("#2dd4bf"));
  t.danger = QColor(QStringLiteral("#fb7185"));
  t.dangerSoft = QColor(QStringLiteral("#351820"));
  t.warning = QColor(QStringLiteral("#facc15"));
  t.warningSoft = QColor(QStringLiteral("#33290d"));
  t.success = QColor(QStringLiteral("#34d399"));
  t.successSoft = QColor(QStringLiteral("#0e2b1e"));
  t.info = QColor(QStringLiteral("#5eead4"));
  t.infoSoft = QColor(QStringLiteral("#0c2e2a"));
  t.codeBg = QColor(QStringLiteral("#081009"));
  t.selection = QColor(QStringLiteral("#36541d"));
  t.scrollbar = QColor(QStringLiteral("#2f4734"));
  t.heroTint = QColor(QStringLiteral("#0d1a10"));
  t.statusBg = QColor(QStringLiteral("#0c150e"));
  t.fillSecondary = QColor(QStringLiteral("#243d2b"));
  t.fillTertiary = QColor(QStringLiteral("#1d2f21"));
  t.shadowSm = QColor(0, 0, 0, 61);
  t.shadowMd = QColor(0, 0, 0, 26);
  t.shadowLg = QColor(0, 0, 0, 102);
  return t;
}

Theme Theme::acidLight()
{
  Theme t;
  t.name = QStringLiteral("acid-light");
  t.dark = false;
  t.bgLayout = QColor(QStringLiteral("#f4fbef"));
  t.bgContainer = QColor(QStringLiteral("#f4fbef"));
  t.bgBase = QColor(QStringLiteral("#f4fbef"));
  t.bgElevated = QColor(QStringLiteral("#ffffff"));
  t.bgSubtle = QColor(QStringLiteral("#ecf7e6"));
  t.bgMuted = QColor(QStringLiteral("#dff0d2"));
  t.bgInset = QColor(QStringLiteral("#f0f8e8"));
  t.bgHover = QColor(60, 120, 40, 8);
  t.bgActive = QColor(QStringLiteral("#cdeec0"));
  t.textPrimary = QColor(QStringLiteral("#14210f"));
  t.textSecondary = QColor(QStringLiteral("#4d6647"));
  t.textTertiary = QColor(QStringLiteral("#6f8a68"));
  t.textMuted = QColor(QStringLiteral("#9cb894"));
  t.textInverse = QColor(QStringLiteral("#ffffff"));
  t.border = QColor(QStringLiteral("#d3e6c3"));
  t.borderSecondary = QColor(QStringLiteral("#deeed0"));
  t.borderTertiary = QColor(QStringLiteral("#e8f3dc"));
  t.borderStrong = QColor(QStringLiteral("#b3d69a"));
  t.primary = QColor(QStringLiteral("#65a30d"));
  t.primaryHover = QColor(QStringLiteral("#4d7c0f"));
  t.primaryActive = QColor(QStringLiteral("#84cc16"));
  t.primarySoft = QColor(QStringLiteral("#ecfccb"));
  t.primarySofter = QColor(QStringLiteral("#f7fee7"));
  t.primaryFg = QColor(QStringLiteral("#ffffff"));
  t.accent = QColor(QStringLiteral("#0d9488"));
  t.danger = QColor(QStringLiteral("#e11d48"));
  t.dangerSoft = QColor(QStringLiteral("#ffe4e6"));
  t.warning = QColor(QStringLiteral("#a16207"));
  t.warningSoft = QColor(QStringLiteral("#fef9c3"));
  t.success = QColor(QStringLiteral("#16a34a"));
  t.successSoft = QColor(QStringLiteral("#dcfce7"));
  t.info = QColor(QStringLiteral("#0d9488"));
  t.infoSoft = QColor(QStringLiteral("#ccfbf1"));
  t.codeBg = QColor(QStringLiteral("#eef7e4"));
  t.selection = QColor(QStringLiteral("#d9f99d"));
  t.scrollbar = QColor(QStringLiteral("#c4e2ae"));
  t.heroTint = QColor(QStringLiteral("#eff9e6"));
  t.statusBg = QColor(QStringLiteral("#ecf7e6"));
  t.fillSecondary = QColor(QStringLiteral("#2c4630"));
  t.fillTertiary = QColor(QStringLiteral("#20351f"));
  t.shadowSm = QColor(QStringLiteral("#12260a0a"));
  t.shadowMd = QColor(QStringLiteral("#12260a12"));
  t.shadowLg = QColor(QStringLiteral("#12260a20"));
  return t;
}

// Everforest Slate: muted cool charcoal-slate surfaces, warm cream text,
// forest-sage active highlights, dusty coral and seafoam accents.
Theme Theme::quantumDark()
{
  Theme t;
  t.name = QStringLiteral("quantum-dark");
  t.dark = true;
  t.bgLayout = QColor(QStringLiteral("#212629"));
  t.bgContainer = QColor(QStringLiteral("#262c2f"));
  t.bgBase = QColor(QStringLiteral("#22272a"));
  t.bgElevated = QColor(QStringLiteral("#2b3235"));
  t.bgSubtle = QColor(QStringLiteral("#212629"));
  t.bgMuted = QColor(QStringLiteral("#2e3538"));
  t.bgInset = QColor(QStringLiteral("#1b2023"));
  t.bgHover = QColor(255, 255, 255, 11);
  t.bgActive = QColor(QStringLiteral("#334037"));
  t.textPrimary = QColor(QStringLiteral("#d4d0c2"));
  t.textSecondary = QColor(QStringLiteral("#9da8a2"));
  t.textTertiary = QColor(QStringLiteral("#7e8987"));
  t.textMuted = QColor(QStringLiteral("#677270"));
  t.textInverse = QColor(QStringLiteral("#1c2124"));
  t.border = QColor(QStringLiteral("#31393c"));
  t.borderSecondary = QColor(QStringLiteral("#394246"));
  t.borderTertiary = QColor(QStringLiteral("#272d30"));
  t.borderStrong = QColor(QStringLiteral("#485457"));
  t.primary = QColor(QStringLiteral("#9ab580"));
  t.primaryHover = QColor(QStringLiteral("#a9c48f"));
  t.primaryActive = QColor(QStringLiteral("#87a26d"));
  t.primarySoft = QColor(QStringLiteral("#334037"));
  t.primarySofter = QColor(QStringLiteral("#29332d"));
  t.primaryFg = QColor(QStringLiteral("#1b211c"));
  t.accent = QColor(QStringLiteral("#8eb8ab"));
  t.danger = QColor(QStringLiteral("#cf828b"));
  t.dangerSoft = QColor(QStringLiteral("#3a262a"));
  t.warning = QColor(QStringLiteral("#d4b880"));
  t.warningSoft = QColor(QStringLiteral("#383123"));
  t.success = QColor(QStringLiteral("#a4bc7d"));
  t.successSoft = QColor(QStringLiteral("#2c3728"));
  t.info = QColor(QStringLiteral("#8eb8ab"));
  t.infoSoft = QColor(QStringLiteral("#243433"));
  t.codeBg = QColor(QStringLiteral("#1e2326"));
  t.selection = QColor(QStringLiteral("#3b4f41"));
  t.scrollbar = QColor(QStringLiteral("#3c4648"));
  t.heroTint = QColor(QStringLiteral("#22272a"));
  t.statusBg = QColor(QStringLiteral("#212629"));
  t.fillSecondary = QColor(QStringLiteral("#334037"));
  t.fillTertiary = QColor(QStringLiteral("#2b3235"));
  t.shadowSm = QColor(0, 0, 0, 61);
  t.shadowMd = QColor(0, 0, 0, 26);
  t.shadowLg = QColor(0, 0, 0, 102);
  t.violet = QColor(QStringLiteral("#9a73f8"));
  t.violetHover = QColor(QStringLiteral("#b197fb"));
  t.violetFocus = QColor(QStringLiteral("#a585f9"));
  t.violetSoft = QColor(154, 115, 248, 38);
  t.violetFg = QColor(QStringLiteral("#1c1c1c"));
  t.violetGradientStart = QColor(QStringLiteral("#b197fb"));
  t.violetGradientEnd = QColor(QStringLiteral("#9a73f8"));
  return t;
}

Theme Theme::quantumLight()
{
  Theme t;
  t.name = QStringLiteral("quantum-light");
  t.dark = false;
  t.bgLayout = QColor(QStringLiteral("#f3f4f0"));
  t.bgContainer = QColor(QStringLiteral("#f7f8f5"));
  t.bgBase = QColor(QStringLiteral("#f5f6f2"));
  t.bgElevated = QColor(QStringLiteral("#fbfcf9"));
  t.bgSubtle = QColor(QStringLiteral("#eceee9"));
  t.bgMuted = QColor(QStringLiteral("#e2e5de"));
  t.bgInset = QColor(QStringLiteral("#eaede7"));
  t.bgHover = QColor(50, 75, 60, 10);
  t.bgActive = QColor(QStringLiteral("#dce5dc"));
  t.textPrimary = QColor(QStringLiteral("#242a28"));
  t.textSecondary = QColor(QStringLiteral("#525e59"));
  t.textTertiary = QColor(QStringLiteral("#727e79"));
  t.textMuted = QColor(QStringLiteral("#98a39e"));
  t.textInverse = QColor(QStringLiteral("#f8faf7"));
  t.border = QColor(QStringLiteral("#d4dad3"));
  t.borderSecondary = QColor(QStringLiteral("#dde2dc"));
  t.borderTertiary = QColor(QStringLiteral("#e7ebe6"));
  t.borderStrong = QColor(QStringLiteral("#b6c0b8"));
  t.primary = QColor(QStringLiteral("#567559"));
  t.primaryHover = QColor(QStringLiteral("#466149"));
  t.primaryActive = QColor(QStringLiteral("#658868"));
  t.primarySoft = QColor(QStringLiteral("#e2ece2"));
  t.primarySofter = QColor(QStringLiteral("#eef4ee"));
  t.primaryFg = QColor(QStringLiteral("#f8faf7"));
  t.accent = QColor(QStringLiteral("#4d8078"));
  t.danger = QColor(QStringLiteral("#b45a63"));
  t.dangerSoft = QColor(QStringLiteral("#f6e7e8"));
  t.warning = QColor(QStringLiteral("#9a773c"));
  t.warningSoft = QColor(QStringLiteral("#f5efe1"));
  t.success = QColor(QStringLiteral("#5d7d47"));
  t.successSoft = QColor(QStringLiteral("#e8efe2"));
  t.info = QColor(QStringLiteral("#4d8078"));
  t.infoSoft = QColor(QStringLiteral("#e3efed"));
  t.codeBg = QColor(QStringLiteral("#eaede7"));
  t.selection = QColor(QStringLiteral("#cfe0d1"));
  t.scrollbar = QColor(QStringLiteral("#c7cec7"));
  t.heroTint = QColor(QStringLiteral("#eceee9"));
  t.statusBg = QColor(QStringLiteral("#eceee9"));
  t.fillSecondary = QColor(QStringLiteral("#2c3831"));
  t.fillTertiary = QColor(QStringLiteral("#222b26"));
  t.shadowSm = QColor(QStringLiteral("#18211a0a"));
  t.shadowMd = QColor(QStringLiteral("#18211a12"));
  t.shadowLg = QColor(QStringLiteral("#18211a20"));
  t.violet = QColor(QStringLiteral("#6d3fe0"));
  t.violetHover = QColor(QStringLiteral("#5b2fc9"));
  t.violetFocus = QColor(QStringLiteral("#6d3fe0"));
  t.violetSoft = QColor(109, 63, 224, 28);
  t.violetFg = QColor(QStringLiteral("#ffffff"));
  t.violetGradientStart = QColor(QStringLiteral("#8558ee"));
  t.violetGradientEnd = QColor(QStringLiteral("#6d3fe0"));
  return t;
}

// Charcoal black & white: near-black charcoal surfaces, white text, subtle
// mono borders. No brand hue - primary is pure white/black.
Theme Theme::charcoalDark()
{
  Theme t;
  t.name = QStringLiteral("charcoal-dark");
  t.dark = true;
  t.bgLayout = QColor(QStringLiteral("#161616"));
  t.bgContainer = QColor(QStringLiteral("#1a1a1a"));
  t.bgBase = QColor(QStringLiteral("#161616"));
  t.bgElevated = QColor(QStringLiteral("#232323"));
  t.bgSubtle = QColor(QStringLiteral("#1a1a1a"));
  t.bgMuted = QColor(QStringLiteral("#262626"));
  t.bgInset = QColor(QStringLiteral("#101010"));
  t.bgHover = QColor(255, 255, 255, 11);
  t.bgActive = QColor(QStringLiteral("#2a2a2a"));

  t.textPrimary = QColor(QStringLiteral("#ffffff"));
  t.textSecondary = QColor(QStringLiteral("#b3b3b3"));
  t.textTertiary = QColor(QStringLiteral("#8a8a8a"));
  t.textMuted = QColor(QStringLiteral("#666666"));
  t.textInverse = QColor(QStringLiteral("#000000"));

  t.border = QColor(255, 255, 255, 26);
  t.borderSecondary = QColor(255, 255, 255, 15);
  t.borderTertiary = QColor(255, 255, 255, 10);
  t.borderStrong = QColor(255, 255, 255, 46);

  t.primary = QColor(QStringLiteral("#ffffff"));
  t.primaryHover = QColor(QStringLiteral("#e6e6e6"));
  t.primaryActive = QColor(QStringLiteral("#cccccc"));
  t.primarySoft = QColor(255, 255, 255, 20);
  t.primarySofter = QColor(255, 255, 255, 10);
  t.primaryFg = QColor(QStringLiteral("#000000"));

  t.accent = QColor(QStringLiteral("#ffffff"));
  t.danger = QColor(QStringLiteral("#ff4d4f"));
  t.dangerSoft = QColor(255, 77, 79, 31);
  t.warning = QColor(QStringLiteral("#faad14"));
  t.warningSoft = QColor(250, 173, 20, 26);
  t.success = QColor(QStringLiteral("#52c41a"));
  t.successSoft = QColor(82, 196, 26, 26);
  t.info = QColor(QStringLiteral("#1890ff"));
  t.infoSoft = QColor(24, 144, 255, 26);

  t.codeBg = QColor(QStringLiteral("#1f1f1f"));
  // Blue text selection with white foreground (pinned HighlightedText in the
  // text widgets so selected text never falls back to charcoal).
  t.selection = QColor(QStringLiteral("#1f6feb"));
  t.scrollbar = QColor(255, 255, 255, 20);
  t.heroTint = QColor(QStringLiteral("#161616"));
  t.statusBg = QColor(QStringLiteral("#161616"));
  t.fillSecondary = QColor(QStringLiteral("#2a2a2a"));
  t.fillTertiary = QColor(QStringLiteral("#232323"));
  t.shadowSm = QColor(0, 0, 0, 61);
  t.shadowMd = QColor(0, 0, 0, 26);
  t.shadowLg = QColor(0, 0, 0, 102);
  // Charcoal borders/focus/rim: no white or light-grey edge.
  t.border = QColor(QStringLiteral("#262626"));
  t.borderSecondary = QColor(QStringLiteral("#2b2b2b"));
  t.borderTertiary = QColor(QStringLiteral("#242424"));
  t.borderStrong = QColor(QStringLiteral("#333333"));
  // Neutral greys: focus ring and glass rim stay soft instead of stark white.
  t.focusRing = QColor(QStringLiteral("#2e2e2e"));
  t.glassRim = QColor(42, 42, 42, 90);
  // Subtle hover lift so hovered glass items aren't a solid white.
  t.hoverTint = QColor(QStringLiteral("#2c2c2c"));
  t.violet = QColor(QStringLiteral("#9a73f8"));
  t.violetHover = QColor(QStringLiteral("#b197fb"));
  t.violetFocus = QColor(QStringLiteral("#a585f9"));
  t.violetSoft = QColor(154, 115, 248, 38);
  t.violetFg = QColor(QStringLiteral("#1c1c1c"));
  t.violetGradientStart = QColor(QStringLiteral("#b197fb"));
  t.violetGradientEnd = QColor(QStringLiteral("#9a73f8"));
  return t;
}

Theme Theme::charcoalLight()
{
  Theme t;
  t.name = QStringLiteral("charcoal-light");
  t.dark = false;
  t.bgLayout = QColor(QStringLiteral("#f8f8f8"));
  t.bgContainer = QColor(QStringLiteral("#ffffff"));
  t.bgBase = QColor(QStringLiteral("#f8f8f8"));
  t.bgElevated = QColor(QStringLiteral("#f0f0f0"));
  t.bgSubtle = QColor(QStringLiteral("#f2f2f2"));
  t.bgMuted = QColor(QStringLiteral("#e6e6e6"));
  t.bgInset = QColor(QStringLiteral("#f4f4f4"));
  t.bgHover = QColor(0, 0, 0, 8);
  t.bgActive = QColor(QStringLiteral("#e5e5e5"));

  t.textPrimary = QColor(QStringLiteral("#000000"));
  t.textSecondary = QColor(QStringLiteral("#666666"));
  t.textTertiary = QColor(QStringLiteral("#999999"));
  t.textMuted = QColor(QStringLiteral("#b3b3b3"));
  t.textInverse = QColor(QStringLiteral("#ffffff"));

  t.border = QColor(0, 0, 0, 20);
  t.borderSecondary = QColor(0, 0, 0, 13);
  t.borderTertiary = QColor(0, 0, 0, 8);
  t.borderStrong = QColor(0, 0, 0, 31);

  t.primary = QColor(QStringLiteral("#000000"));
  t.primaryHover = QColor(QStringLiteral("#1a1a1a"));
  t.primaryActive = QColor(QStringLiteral("#333333"));
  t.primarySoft = QColor(0, 0, 0, 15);
  t.primarySofter = QColor(0, 0, 0, 8);
  t.primaryFg = QColor(QStringLiteral("#ffffff"));

  t.accent = QColor(QStringLiteral("#000000"));
  t.danger = QColor(QStringLiteral("#cf1322"));
  t.dangerSoft = QColor(207, 19, 34, 26);
  t.warning = QColor(QStringLiteral("#d48806"));
  t.warningSoft = QColor(212, 136, 6, 26);
  t.success = QColor(QStringLiteral("#389e0d"));
  t.successSoft = QColor(56, 158, 13, 26);
  t.info = QColor(QStringLiteral("#096dd9"));
  t.infoSoft = QColor(9, 109, 217, 26);

  t.codeBg = QColor(QStringLiteral("#f0f0f0"));
  // Light-blue text selection; selected text uses near-black foreground
  // (pinned HighlightedText in the text widgets).
  t.selection = QColor(QStringLiteral("#9cc3f0"));
  t.scrollbar = QColor(0, 0, 0, 15);
  t.heroTint = QColor(QStringLiteral("#f8f8f8"));
  t.statusBg = QColor(QStringLiteral("#f8f8f8"));
  t.fillSecondary = QColor(QStringLiteral("#e5e5e5"));
  t.fillTertiary = QColor(QStringLiteral("#f0f0f0"));
  t.shadowSm = QColor(0, 0, 0, 61);
  t.shadowMd = QColor(0, 0, 0, 26);
  t.shadowLg = QColor(0, 0, 0, 102);
  // Neutral greys: focus ring and glass rim stay soft instead of stark white.
  t.focusRing = QColor(QStringLiteral("#4a4a4a"));
  t.glassRim = QColor(0, 0, 0, 70);
  // Subtle hover lift so hovered glass items aren't a solid white.
  t.hoverTint = QColor(QStringLiteral("#dcdcdc"));
  t.violet = QColor(QStringLiteral("#6d3fe0"));
  t.violetHover = QColor(QStringLiteral("#5b2fc9"));
  t.violetFocus = QColor(QStringLiteral("#6d3fe0"));
  t.violetSoft = QColor(109, 63, 224, 28);
  t.violetFg = QColor(QStringLiteral("#ffffff"));
  t.violetGradientStart = QColor(QStringLiteral("#8558ee"));
  t.violetGradientEnd = QColor(QStringLiteral("#6d3fe0"));
  return t;
}

// Warm charcoal + ember, sampled from the Anderson editor colorscheme:
// #363432 editor background, cream foreground, burnt-orange keywords.
Theme Theme::andersonDark()
{
  Theme t;
  t.name = QStringLiteral("anderson-dark");
  t.dark = true;
  t.bgLayout = QColor(QStringLiteral("#2b2826"));
  t.bgContainer = QColor(QStringLiteral("#332f2c"));
  t.bgBase = QColor(QStringLiteral("#2b2826"));
  t.bgElevated = QColor(QStringLiteral("#3d3835"));
  t.bgSubtle = QColor(QStringLiteral("#302c29"));
  t.bgMuted = QColor(QStringLiteral("#453f3a"));
  t.bgInset = QColor(QStringLiteral("#242120"));
  t.bgHover = QColor(255, 255, 255, 12);
  t.bgActive = QColor(QStringLiteral("#4a443f"));
  t.textPrimary = QColor(QStringLiteral("#ece5d8"));
  t.textSecondary = QColor(QStringLiteral("#b8ab9c"));
  t.textTertiary = QColor(QStringLiteral("#97897c"));
  t.textMuted = QColor(QStringLiteral("#776b60"));
  t.textInverse = QColor(QStringLiteral("#1d1a17"));
  t.border = QColor(QStringLiteral("#4a443f"));
  t.borderSecondary = QColor(QStringLiteral("#544e48"));
  t.borderTertiary = QColor(QStringLiteral("#3d3835"));
  t.borderStrong = QColor(QStringLiteral("#635a52"));
  t.primary = QColor(QStringLiteral("#e08a5a"));
  t.primaryHover = QColor(QStringLiteral("#eaa06f"));
  t.primaryActive = QColor(QStringLiteral("#d1713f"));
  t.primarySoft = QColor(QStringLiteral("#3d2c22"));
  t.primarySofter = QColor(QStringLiteral("#33261e"));
  t.primaryFg = QColor(QStringLiteral("#231610"));
  t.accent = QColor(QStringLiteral("#e08a5a"));
  t.danger = QColor(QStringLiteral("#e06c60"));
  t.dangerSoft = QColor(QStringLiteral("#3d2422"));
  t.warning = QColor(QStringLiteral("#d9a84e"));
  t.warningSoft = QColor(QStringLiteral("#38301f"));
  t.success = QColor(QStringLiteral("#a8b56b"));
  t.successSoft = QColor(QStringLiteral("#2c2f1e"));
  t.info = QColor(QStringLiteral("#8ba3ad"));
  t.infoSoft = QColor(QStringLiteral("#26333a"));
  t.codeBg = QColor(QStringLiteral("#272422"));
  t.selection = QColor(QStringLiteral("#5a4632"));
  t.scrollbar = QColor(QStringLiteral("#544e48"));
  t.heroTint = QColor(QStringLiteral("#332f2c"));
  t.statusBg = QColor(QStringLiteral("#2b2826"));
  t.fillSecondary = QColor(QStringLiteral("#453f3a"));
  t.fillTertiary = QColor(QStringLiteral("#3d3835"));
  t.shadowSm = QColor(0, 0, 0, 61);
  t.shadowMd = QColor(0, 0, 0, 26);
  t.shadowLg = QColor(0, 0, 0, 102);
  return t;
}

Theme Theme::andersonLight()
{
  Theme t;
  t.name = QStringLiteral("anderson-light");
  t.dark = false;
  t.bgLayout = QColor(QStringLiteral("#f5f0e8"));
  t.bgContainer = QColor(QStringLiteral("#f5f0e8"));
  t.bgBase = QColor(QStringLiteral("#f5f0e8"));
  t.bgElevated = QColor(QStringLiteral("#fdfaf4"));
  t.bgSubtle = QColor(QStringLiteral("#efe8db"));
  t.bgMuted = QColor(QStringLiteral("#e9dfcd"));
  t.bgInset = QColor(QStringLiteral("#f1eadd"));
  t.bgHover = QColor(120, 80, 40, 8);
  t.bgActive = QColor(QStringLiteral("#e2d3ba"));
  t.textPrimary = QColor(QStringLiteral("#2e2620"));
  t.textSecondary = QColor(QStringLiteral("#6d5f52"));
  t.textTertiary = QColor(QStringLiteral("#8d7f71"));
  t.textMuted = QColor(QStringLiteral("#b3a695"));
  t.textInverse = QColor(QStringLiteral("#ffffff"));
  t.border = QColor(QStringLiteral("#ddd0bc"));
  t.borderSecondary = QColor(QStringLiteral("#e6dbc7"));
  t.borderTertiary = QColor(QStringLiteral("#efe6d4"));
  t.borderStrong = QColor(QStringLiteral("#c4b294"));
  t.primary = QColor(QStringLiteral("#c2613a"));
  t.primaryHover = QColor(QStringLiteral("#a9512f"));
  t.primaryActive = QColor(QStringLiteral("#d1713f"));
  t.primarySoft = QColor(QStringLiteral("#f7e3d3"));
  t.primarySofter = QColor(QStringLiteral("#fbf0e4"));
  t.primaryFg = QColor(QStringLiteral("#ffffff"));
  t.accent = QColor(QStringLiteral("#c2613a"));
  t.danger = QColor(QStringLiteral("#b23c34"));
  t.dangerSoft = QColor(QStringLiteral("#f9e8e2"));
  t.warning = QColor(QStringLiteral("#9a7419"));
  t.warningSoft = QColor(QStringLiteral("#f8eed3"));
  t.success = QColor(QStringLiteral("#6d7d3c"));
  t.successSoft = QColor(QStringLiteral("#eef0dd"));
  t.info = QColor(QStringLiteral("#5d7d8c"));
  t.infoSoft = QColor(QStringLiteral("#e4edf0"));
  t.codeBg = QColor(QStringLiteral("#f3ecdf"));
  t.selection = QColor(QStringLiteral("#ecd9b8"));
  t.scrollbar = QColor(QStringLiteral("#d8c8ab"));
  t.heroTint = QColor(QStringLiteral("#f3ecdf"));
  t.statusBg = QColor(QStringLiteral("#efe8db"));
  t.fillSecondary = QColor(QStringLiteral("#4a3e33"));
  t.fillTertiary = QColor(QStringLiteral("#3a3129"));
  t.shadowSm = QColor(QStringLiteral("#2b1a0a0a"));
  t.shadowMd = QColor(QStringLiteral("#2b1a0a12"));
  t.shadowLg = QColor(QStringLiteral("#2b1a0a20"));
  return t;
}

Theme Theme::blueDark()
{
  Theme t;
  t.name = QStringLiteral("blue-dark");
  t.dark = true;
  t.bgLayout = QColor(QStringLiteral("#0c1c34"));
  t.bgContainer = QColor(QStringLiteral("#122540"));
  t.bgBase = QColor(QStringLiteral("#0d2038"));
  t.bgElevated = QColor(QStringLiteral("#1a335a"));
  t.bgSubtle = QColor(QStringLiteral("#10233f"));
  t.bgMuted = QColor(QStringLiteral("#1e3a63"));
  t.bgInset = QColor(QStringLiteral("#081426"));
  t.bgHover = QColor(255, 255, 255, 10);
  t.bgActive = QColor(QStringLiteral("#224a75"));
  t.textPrimary = QColor(QStringLiteral("#eaf4ff"));
  t.textSecondary = QColor(QStringLiteral("#a8cdec"));
  t.textTertiary = QColor(QStringLiteral("#7fabd4"));
  t.textMuted = QColor(QStringLiteral("#5d84ad"));
  t.textInverse = QColor(QStringLiteral("#06121f"));
  t.border = QColor(QStringLiteral("#2b4c78"));
  t.borderSecondary = QColor(QStringLiteral("#33567f"));
  t.borderTertiary = QColor(QStringLiteral("#213c61"));
  t.borderStrong = QColor(QStringLiteral("#40679c"));
  t.primary = QColor(QStringLiteral("#2f9bff"));
  t.primaryHover = QColor(QStringLiteral("#54b0ff"));
  t.primaryActive = QColor(QStringLiteral("#1f8ef5"));
  t.primarySoft = QColor(QStringLiteral("#153a63"));
  t.primarySofter = QColor(QStringLiteral("#102c4d"));
  t.primaryFg = QColor(QStringLiteral("#06121f")); // dark label on the bright blue fill (6.5:1)
  t.accent = QColor(QStringLiteral("#5cc8ff"));
  t.danger = QColor(QStringLiteral("#ff6b6f"));
  t.dangerSoft = QColor(QStringLiteral("#3d1820"));
  t.warning = QColor(QStringLiteral("#f2b544"));
  t.warningSoft = QColor(QStringLiteral("#3a2f12"));
  t.success = QColor(QStringLiteral("#35d99a"));
  t.successSoft = QColor(QStringLiteral("#0d2f24"));
  t.info = QColor(QStringLiteral("#38bdf8"));
  t.infoSoft = QColor(QStringLiteral("#103a5c"));
  t.codeBg = QColor(QStringLiteral("#0a1a30"));
  t.selection = QColor(QStringLiteral("#1c4d8f"));
  t.scrollbar = QColor(QStringLiteral("#33567f"));
  t.heroTint = QColor(QStringLiteral("#0e2140"));
  t.statusBg = QColor(QStringLiteral("#0d2038"));
  t.fillSecondary = QColor(QStringLiteral("#224a75"));
  t.fillTertiary = QColor(QStringLiteral("#1a335a"));
  t.shadowSm = QColor(0, 0, 0, 61);
  t.shadowMd = QColor(0, 0, 0, 26);
  t.shadowLg = QColor(0, 0, 0, 102);
  return t;
}

Theme Theme::blueLight()
{
  Theme t;
  t.name = QStringLiteral("blue-light");
  t.dark = false;
  t.bgLayout = QColor(QStringLiteral("#f2f8ff"));
  t.bgContainer = QColor(QStringLiteral("#f2f8ff"));
  t.bgBase = QColor(QStringLiteral("#f2f8ff"));
  t.bgElevated = QColor(QStringLiteral("#ffffff"));
  t.bgSubtle = QColor(QStringLiteral("#e8f3fe"));
  t.bgMuted = QColor(QStringLiteral("#d9ebfd"));
  t.bgInset = QColor(QStringLiteral("#eef6ff"));
  t.bgHover = QColor(30, 80, 150, 8);
  t.bgActive = QColor(QStringLiteral("#c4e2ff"));
  t.textPrimary = QColor(QStringLiteral("#071a33"));
  t.textSecondary = QColor(QStringLiteral("#3d648f"));
  t.textTertiary = QColor(QStringLiteral("#5d84ad"));
  t.textMuted = QColor(QStringLiteral("#8fb0d4"));
  t.textInverse = QColor(QStringLiteral("#ffffff"));
  t.border = QColor(QStringLiteral("#b9d6f7"));
  t.borderSecondary = QColor(QStringLiteral("#c7def8"));
  t.borderTertiary = QColor(QStringLiteral("#d9ebfd"));
  t.borderStrong = QColor(QStringLiteral("#8db9ec"));
  t.primary = QColor(QStringLiteral("#0a7cf5"));
  t.primaryHover = QColor(QStringLiteral("#0666c2"));
  t.primaryActive = QColor(QStringLiteral("#2b8cf7"));
  t.primarySoft = QColor(QStringLiteral("#d9ecff"));
  t.primarySofter = QColor(QStringLiteral("#ecf6ff"));
  t.primaryFg = QColor(QStringLiteral("#ffffff"));
  t.accent = QColor(QStringLiteral("#0090e8"));
  t.danger = QColor(QStringLiteral("#cf2e3f"));
  t.dangerSoft = QColor(QStringLiteral("#fbeae9"));
  t.warning = QColor(QStringLiteral("#9a680e"));
  t.warningSoft = QColor(QStringLiteral("#faf0d7"));
  t.success = QColor(QStringLiteral("#0e9f6e"));
  t.successSoft = QColor(QStringLiteral("#d8f3e8"));
  t.info = QColor(QStringLiteral("#0284c7"));
  t.infoSoft = QColor(QStringLiteral("#d9f0ff"));
  t.codeBg = QColor(QStringLiteral("#e8f2fe"));
  t.selection = QColor(QStringLiteral("#a5d3ff"));
  t.scrollbar = QColor(QStringLiteral("#a9cdf3"));
  t.heroTint = QColor(QStringLiteral("#e9f4ff"));
  t.statusBg = QColor(QStringLiteral("#e9f4ff"));
  t.fillSecondary = QColor(QStringLiteral("#1a3f74"));
  t.fillTertiary = QColor(QStringLiteral("#14305c"));
  t.shadowSm = QColor(QStringLiteral("#0a1e3a0a"));
  t.shadowMd = QColor(QStringLiteral("#0a1e3a12"));
  t.shadowLg = QColor(QStringLiteral("#0a1e3a20"));
  return t;
}

// macOS system appearance: Apple's system colours on the standard window /
// control backgrounds (systemBlue accent, systemRed/Orange/Green statuses).
// This is the HIG-native palette; the other themes remain the app's own.
Theme Theme::macosLight()
{
  Theme t;
  t.name = QStringLiteral("macos-light");
  t.dark = false;
  t.bgLayout = QColor(QStringLiteral("#ececec"));   // window background
  t.bgContainer = QColor(QStringLiteral("#f5f5f5")); // sidebar material
  t.bgBase = QColor(QStringLiteral("#ffffff"));
  t.bgElevated = QColor(QStringLiteral("#ffffff"));
  t.bgSubtle = QColor(QStringLiteral("#f2f2f7"));
  t.bgMuted = QColor(QStringLiteral("#e8e8ed"));
  t.bgInset = QColor(QStringLiteral("#f7f7fa"));
  t.bgHover = QColor(0, 0, 0, 15);
  t.bgActive = QColor(QStringLiteral("#e5e5ea"));
  t.textPrimary = QColor(QStringLiteral("#000000"));
  t.textSecondary = QColor(QStringLiteral("#6e6e73"));
  t.textTertiary = QColor(QStringLiteral("#8e8e93"));
  t.textMuted = QColor(QStringLiteral("#aeaeb2"));
  t.textInverse = QColor(QStringLiteral("#ffffff"));
  t.border = QColor(QStringLiteral("#d1d1d6"));
  t.borderSecondary = QColor(QStringLiteral("#e5e5ea"));
  t.borderTertiary = QColor(QStringLiteral("#f2f2f7"));
  t.borderStrong = QColor(QStringLiteral("#c7c7cc"));
  t.primary = QColor(QStringLiteral("#007aff")); // systemBlue
  t.primaryHover = QColor(QStringLiteral("#0069d9"));
  t.primaryActive = QColor(QStringLiteral("#0051a8"));
  t.primarySoft = QColor(QStringLiteral("#e5f1ff"));
  t.primarySofter = QColor(QStringLiteral("#f2f8ff"));
  t.primaryFg = QColor(QStringLiteral("#ffffff"));
  t.accent = QColor(QStringLiteral("#5856d6")); // systemIndigo
  t.danger = QColor(QStringLiteral("#ff3b30"));  // systemRed
  t.dangerSoft = QColor(QStringLiteral("#ffe8e6"));
  t.warning = QColor(QStringLiteral("#ff9500")); // systemOrange
  t.warningSoft = QColor(QStringLiteral("#fff1de"));
  t.success = QColor(QStringLiteral("#34c759")); // systemGreen
  t.successSoft = QColor(QStringLiteral("#e6f9ea"));
  t.info = QColor(QStringLiteral("#5ac8fa"));     // systemTeal
  t.infoSoft = QColor(QStringLiteral("#e8f7fe"));
  t.codeBg = QColor(QStringLiteral("#f2f2f7"));
  t.selection = QColor(QStringLiteral("#b3d7ff"));
  t.scrollbar = QColor(QStringLiteral("#c7c7cc"));
  t.heroTint = QColor(QStringLiteral("#f2f2f7"));
  t.statusBg = QColor(QStringLiteral("#f5f5f5"));
  t.fillSecondary = QColor(QStringLiteral("#d1d1d6"));
  t.fillTertiary = QColor(QStringLiteral("#e5e5ea"));
  t.shadowSm = QColor(QStringLiteral("#0000000a"));
  t.shadowMd = QColor(QStringLiteral("#00000014"));
  t.shadowLg = QColor(QStringLiteral("#00000026"));
  t.focusRing = QColor(QStringLiteral("#007aff"));
  t.hoverTint = QColor(QStringLiteral("#007aff"));
  return t;
}

Theme Theme::macosDark()
{
  Theme t;
  t.name = QStringLiteral("macos-dark");
  t.dark = true;
  t.bgLayout = QColor(QStringLiteral("#1e1e1e"));    // window background
  t.bgContainer = QColor(QStringLiteral("#252525")); // sidebar material
  t.bgBase = QColor(QStringLiteral("#2c2c2e"));
  t.bgElevated = QColor(QStringLiteral("#3a3a3c"));
  t.bgSubtle = QColor(QStringLiteral("#242426"));
  t.bgMuted = QColor(QStringLiteral("#3a3a3c"));
  t.bgInset = QColor(QStringLiteral("#1c1c1e"));
  t.bgHover = QColor(255, 255, 255, 20);
  t.bgActive = QColor(QStringLiteral("#48484a"));
  t.textPrimary = QColor(QStringLiteral("#ffffff"));
  t.textSecondary = QColor(QStringLiteral("#aeaeb2"));
  t.textTertiary = QColor(QStringLiteral("#8e8e93"));
  t.textMuted = QColor(QStringLiteral("#636366"));
  t.textInverse = QColor(QStringLiteral("#000000"));
  t.border = QColor(QStringLiteral("#38383a"));
  t.borderSecondary = QColor(QStringLiteral("#2c2c2e"));
  t.borderTertiary = QColor(QStringLiteral("#242426"));
  t.borderStrong = QColor(QStringLiteral("#48484a"));
  t.primary = QColor(QStringLiteral("#0a84ff")); // systemBlue (dark)
  t.primaryHover = QColor(QStringLiteral("#409cff"));
  t.primaryActive = QColor(QStringLiteral("#0060df"));
  t.primarySoft = QColor(QStringLiteral("#1a3350"));
  t.primarySofter = QColor(QStringLiteral("#12263c"));
  t.primaryFg = QColor(QStringLiteral("#ffffff"));
  t.accent = QColor(QStringLiteral("#5e5ce6")); // systemIndigo (dark)
  t.danger = QColor(QStringLiteral("#ff453a"));  // systemRed (dark)
  t.dangerSoft = QColor(QStringLiteral("#3b1f1e"));
  t.warning = QColor(QStringLiteral("#ff9f0a")); // systemOrange (dark)
  t.warningSoft = QColor(QStringLiteral("#3a2c14"));
  t.success = QColor(QStringLiteral("#30d158")); // systemGreen (dark)
  t.successSoft = QColor(QStringLiteral("#17301e"));
  t.info = QColor(QStringLiteral("#64d2ff"));     // systemTeal (dark)
  t.infoSoft = QColor(QStringLiteral("#14303a"));
  t.codeBg = QColor(QStringLiteral("#1c1c1e"));
  t.selection = QColor(QStringLiteral("#3f638b"));
  t.scrollbar = QColor(QStringLiteral("#48484a"));
  t.heroTint = QColor(QStringLiteral("#2c2c2e"));
  t.statusBg = QColor(QStringLiteral("#252525"));
  t.fillSecondary = QColor(QStringLiteral("#3a3a3c"));
  t.fillTertiary = QColor(QStringLiteral("#48484a"));
  t.shadowSm = QColor(QStringLiteral("#00000026"));
  t.shadowMd = QColor(QStringLiteral("#00000040"));
  t.shadowLg = QColor(QStringLiteral("#00000059"));
  t.focusRing = QColor(QStringLiteral("#0a84ff"));
  t.hoverTint = QColor(QStringLiteral("#0a84ff"));
  return t;
}

Theme Theme::byName(const QString &name)
{
  if (name == QStringLiteral("quantum-light") || name == QStringLiteral("light")) return quantumLight();
  if (name == QStringLiteral("quantum-dark") || name == QStringLiteral("dark")) return quantumDark();
  if (name == QStringLiteral("macos-light")) return macosLight();
  if (name == QStringLiteral("macos-dark")) return macosDark();
  if (name == QStringLiteral("acid-light")) return acidLight();
  if (name == QStringLiteral("acid-dark")) return acidDark();
  if (name == QStringLiteral("anderson-light")) return andersonLight();
  if (name == QStringLiteral("anderson-dark")) return andersonDark();
  if (name == QStringLiteral("blue-light")) return blueLight();
  if (name == QStringLiteral("blue-dark")) return blueDark();
  if (name == QStringLiteral("forest-light")) return forestLight();
  if (name == QStringLiteral("forest-dark")) return forestDark();
  if (name == QStringLiteral("bee-light")) return makeBeeLight();
  if (name == QStringLiteral("mint-light")) return makeMintLight();
  if (name == QStringLiteral("light-parchment")) return makeLightParchment();
  if (name == QStringLiteral("bee-dark")) return makeBeeDark();
  if (name == QStringLiteral("mint-dark")) return makeMintDark();
  if (name == QStringLiteral("parchment-dark")) return makeParchmentDark();
  if (name == QStringLiteral("charcoal-light")) return charcoalLight();
  if (name == QStringLiteral("charcoal-dark")) return charcoalDark();
  if (name.isEmpty() || name == QStringLiteral("system")) {
    // Follow the desktop colour scheme. When the platform does not report
    // one, the light theme is the default.
    bool dark = false;
    if (qApp) {
      const Qt::ColorScheme scheme = qApp->styleHints()->colorScheme();
      dark = scheme == Qt::ColorScheme::Dark;
    }
    return dark ? quantumDark() : quantumLight();
  }
  // An unknown name falls back to the quantum-dark default.
  return quantumDark();
}

QStringList Theme::names()
{
  return {QStringLiteral("system"), QStringLiteral("acid-dark"), QStringLiteral("acid-light"),
          QStringLiteral("quantum-dark"), QStringLiteral("quantum-light"),
          QStringLiteral("macos-dark"), QStringLiteral("macos-light"),
          QStringLiteral("anderson-dark"), QStringLiteral("anderson-light"),
          QStringLiteral("blue-dark"), QStringLiteral("blue-light"),
          QStringLiteral("forest-dark"), QStringLiteral("forest-light"),
          QStringLiteral("bee-light"), QStringLiteral("mint-light"), QStringLiteral("light-parchment"),
          QStringLiteral("bee-dark"), QStringLiteral("mint-dark"), QStringLiteral("parchment-dark"),
          QStringLiteral("charcoal-light"), QStringLiteral("charcoal-dark")};
}

QColor Theme::alpha(const QColor &color, qreal opacity) const
{
  QColor out = color;
  out.setAlphaF(qBound(0.0, opacity, 1.0));
  return out;
}

// Focus ring/border colour: the theme's explicit override when set (charcoal
// uses a neutral grey so focus doesn't read as a stark white border), else the
// primary accent.
QColor themeFocusRing(const Theme &t)
{
  return t.focusRing.isValid() ? t.focusRing : t.primary;
}

// Glass rim/sheen base colour: the theme's explicit override when set
// (charcoal uses a soft neutral grey), else pure white as before.
QColor themeGlassRim(const Theme &t)
{
  return t.glassRim.isValid() ? t.glassRim : QColor(255, 255, 255);
}

// Hover tint for glass components (menu hover pill, glass button fill):
// the theme's hoverTint override when set (charcoal uses a subtle charcoal
// lift so hovered items aren't a solid white), else the accent as before.
QColor themeHoverTint(const Theme &t)
{
  return t.hoverTint.isValid() ? t.hoverTint : t.accent;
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
    // HIG: use the system font. Apple platforms resolve to San Francisco
    // (the .AppleSystemUIFont alias also handles Text/Display optical sizing);
    // Windows prefers Segoe UI Variable. Other platforms keep the Inter-first
    // stack of the original design.
#if defined(Q_OS_MACOS)
    const QStringList stack = {QStringLiteral(".AppleSystemUIFont"),
                               QStringLiteral("SF Pro Text"),
                               QStringLiteral("SF Pro Display"),
                               QStringLiteral("Helvetica Neue"),
                               QStringLiteral("Inter"),
                               QStringLiteral("Noto Sans")};
#elif defined(Q_OS_WIN)
    const QStringList stack = {QStringLiteral("Segoe UI Variable Text"),
                               QStringLiteral("Segoe UI"),
                               QStringLiteral("Inter"),
                               QStringLiteral("Noto Sans")};
#else
    const QStringList stack = {QStringLiteral("Inter"), QStringLiteral("SF Pro Text"),
                               QStringLiteral("Segoe UI"), QStringLiteral("Ubuntu"),
                               QStringLiteral("Cantarell"), QStringLiteral("Noto Sans")};
#endif
    const QString picked = pickFamily(stack);
    return picked.isEmpty() ? QStringLiteral("Sans Serif") : picked;
  }();
  return family;
}

static QString monoFamily()
{
  static const QString family = [] {
    const QString picked = pickFamily({QStringLiteral("JetBrains Mono"), QStringLiteral("Cascadia Code"),
                                       QStringLiteral("Fira Code"), QStringLiteral("SF Mono"),
                                       QStringLiteral("Menlo"), QStringLiteral("Noto Sans Mono"),
                                       QStringLiteral("DejaVu Sans Mono"),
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

static qreal screenDpi()
{
  if (const QScreen *screen = QGuiApplication::primaryScreen()) return screen->logicalDotsPerInchX();
  return 96.0;
}

static qreal antigravityPixelSize(qreal pixelSize, bool mono)
{
  // Lift smaller legacy chrome sizes (9-13px) gently toward Antigravity's
  // readable Inter scale while keeping body text (14px+) and headings unchanged.
  if (mono) {
    if (pixelSize < 12.0) return pixelSize + 0.5;
    return pixelSize;
  }
  if (pixelSize <= 9.0) return pixelSize + 1.5;   // 9 -> 10.5
  if (pixelSize <= 10.0) return pixelSize + 1.25; // 10 -> 11.25
  if (pixelSize <= 11.0) return pixelSize + 1.0;  // 11 -> 12.0
  if (pixelSize <= 12.0) return 12.0 + (pixelSize - 11.0) * 0.8; // 11->12.0, 11.5->12.4, 12->12.8
  if (pixelSize <= 14.0) return 12.8 + (pixelSize - 12.0) * 0.6; // 13->13.4, 14->14.0
  return pixelSize;
}

static void setFractionalPixelSize(QFont &font, qreal pixelSize, qreal dpi, bool mono)
{
  // QFont has no fractional pixel setter; go through points at the logical DPI
  // so CSS-style sizes like 12.5px land closer than integer rounding.
  const qreal tuned = antigravityPixelSize(pixelSize, mono);
  font.setPointSizeF(tuned * g_uiFontScale * 72.0 / dpi);
}

// uiFont()/codeFont() run inside paint events and size hints all over the UI;
// constructing a QFont (font-engine matching + screen DPI query) every call
// was measurable churn. Fonts are immutable value objects keyed by every
// input that affects them, so caching cannot change rendering.
struct FontCacheKey {
  qint64 sizeBits = 0;
  qint64 scaleBits = 0;
  qint64 dpiBits = 0;
  int weight = 0;
  bool italic = false;
  bool mono = false;

  bool operator==(const FontCacheKey &other) const
  {
    return sizeBits == other.sizeBits && scaleBits == other.scaleBits && dpiBits == other.dpiBits
        && weight == other.weight && italic == other.italic && mono == other.mono;
  }
};

static size_t qHash(const FontCacheKey &key, size_t seed = 0)
{
  size_t h = ::qHash(key.sizeBits, seed);
  h ^= ::qHash(key.scaleBits, seed + 1);
  h ^= ::qHash(key.dpiBits, seed + 2);
  h ^= ::qHash(key.weight, seed + 3);
  h ^= ::qHash(key.italic ? 1 : 0, seed + 4);
  h ^= ::qHash(key.mono ? 1 : 0, seed + 5);
  return h;
}

static QFont makeFont(bool mono, qreal pixelSize, int weight, bool italic, qreal dpi)
{
  FontCacheKey key;
  key.sizeBits = qint64(std::bit_cast<quint64>(pixelSize));
  key.scaleBits = qint64(std::bit_cast<quint64>(g_uiFontScale));
  key.dpiBits = qint64(std::bit_cast<quint64>(dpi));
  key.weight = weight;
  key.italic = italic;
  key.mono = mono;

  static QHash<FontCacheKey, QFont> cache;
  static QMutex mutex;
  QMutexLocker lock(&mutex);
  if (const auto it = cache.constFind(key); it != cache.constEnd()) return it.value();

  QFont font(mono ? monoFamily() : sansFamily());
  setFractionalPixelSize(font, pixelSize, dpi, mono);
  // Match Electron/Chromium (Antigravity) smooth Inter rendering instead of
  // harsh full-pixel stem snapping on Linux FreeType.
  font.setHintingPreference(QFont::PreferNoHinting);
  font.setStyleStrategy(QFont::PreferAntialias);
  if (!mono) {
    font.setWeight(QFont::Weight(weight));
    font.setItalic(italic);
  } else {
    font.setStyleHint(QFont::Monospace);
  }
  if (cache.size() > 256) cache.clear();
  cache.insert(key, font);
  return font;
}

QFont uiFont(qreal pixelSize, int weight, bool italic)
{
  return makeFont(false, pixelSize, weight, italic, screenDpi());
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
  return makeFont(true, pixelSize, QFont::Normal, false, screenDpi());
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
  qApp->setFont(uiFont(13));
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
