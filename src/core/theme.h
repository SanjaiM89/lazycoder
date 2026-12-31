// Design tokens measured from the original client and carried over
// from the first reconstruction's stylesheet. Every colour used by the Qt
// UI comes from here - no widget hard-codes a palette value.
#pragma once

#include <QColor>
#include <QFont>
#include <QObject>
#include <QString>
#include <QStringList>

namespace lazycoder {

struct Theme {
  QString name = QStringLiteral("charcoal-dark");
  bool dark = true;

  QColor bgLayout;
  QColor bgContainer;
  QColor bgBase;
  QColor bgElevated;
  QColor bgSubtle;
  QColor bgMuted;
  QColor bgInset;
  QColor bgHover;
  QColor bgActive;
  QColor composerBg;

  QColor textPrimary;
  QColor textSecondary;
  QColor textTertiary;
  QColor textMuted;
  QColor textInverse;

  QColor border;
  QColor borderSecondary;
  QColor borderTertiary;
  QColor borderStrong;

  QColor primary;
  QColor primaryHover;
  QColor primaryActive;
  QColor primarySoft;
  QColor primarySofter;
  QColor primaryFg;

  QColor accent;
  QColor danger;
  QColor dangerSoft;
  QColor warning;
  QColor warningSoft;
  QColor success;
  QColor successSoft;
  QColor info;
  QColor infoSoft;

  // Secondary highlight colour (amber #fcc773 on charcoal dark; the light
  // theme uses its deep-amber ink grade). Field names predate the colour
  // change and are kept so in-flight branches still merge cleanly.
  // "violet" doubles as ink and fill; "violetFg" is the text drawn on it.
  QColor violet = QColor(QStringLiteral("#fcc773"));
  QColor violetHover = QColor(QStringLiteral("#ffd696"));
  QColor violetFocus = QColor(QStringLiteral("#fcc773"));
  QColor violetSoft = QColor(252, 199, 115, 34);
  QColor violetFg = QColor(QStringLiteral("#1c1c1c"));
  QColor violetGradientStart = QColor(QStringLiteral("#ffd696"));
  QColor violetGradientEnd = QColor(QStringLiteral("#f5b955"));

  // Mode identity colours (composer mode menu).
  QColor modePlan = QColor(QStringLiteral("#f08a3c"));
  QColor modeAsk = QColor(QStringLiteral("#2fc46b"));
  QColor modeDebug = QColor(QStringLiteral("#ef4a4a"));

  QColor codeBg;
  QColor selection;
  // Foreground on the highlight-colour selection (dark ink on amber).
  QColor selectionFg = QColor(QStringLiteral("#1c1c1c"));
  QColor scrollbar;
  QColor heroTint;
  QColor statusBg;
  QColor fillSecondary;
  QColor fillTertiary;
  QColor shadowSm;
  QColor shadowMd;
  QColor shadowLg;

  // Optional overrides. When valid they take precedence over the primary
  // (focus ring/border) and pure white (glass rim/sheen) so monochrome
  // themes like charcoal don't render a stark white focus border or glass
  // edge. Leave invalid to inherit the previous behaviour.
  QColor focusRing;
  QColor glassRim;
  QColor hoverTint;

  static Theme charcoalLight();
  static Theme charcoalDark();
  static Theme byName(const QString &name);
  static QStringList names();
  // Saved settings migration: old light theme names -> charcoal-light,
  // everything else -> charcoal-dark.
  static QString migrateName(const QString &name);

  // Alpha-composited helper used for hover washes and glows.
  QColor alpha(const QColor &color, qreal opacity) const;
};

// Focus ring/border colour: the theme's violet focus token. Glass rim/sheen
// base: explicit override when set (charcoal soft neutral grey), else white.
QColor themeFocusRing(const Theme &t);
QColor themeGlassRim(const Theme &t);
QColor themeHoverTint(const Theme &t);

// Fonts: Inter is the design font when present, with the same fallback order
// the original stylesheet uses.
QFont uiFont(qreal pixelSize = 13, int weight = QFont::Normal, bool italic = false);
QFont displayFont(qreal pixelSize = 42, int weight = QFont::Medium);
QFont codeFont(qreal pixelSize = 12);

// Window zoom (Ctrl+= / Ctrl+- / Ctrl+0): scales every uiFont/codeFont size.
void setUiFontScale(qreal scale);
qreal uiFontScale();

// Settings -> animations toggle (.no-motion in the shipped stylesheet).
void setUiAnimationsEnabled(bool enabled);
bool uiAnimationsEnabled();

// Applies the theme to the QApplication palette so native menus and dialogs
// follow the same colours as the custom-painted widgets.
void applyApplicationPalette(const Theme &theme);

// Process-wide current theme; widgets repaint on changed().
class ThemeManager : public QObject {
  Q_OBJECT
public:
  static ThemeManager &instance();
  const Theme &theme() const { return theme_; }
  void setTheme(const QString &name);
  // Applies the saved theme, or when a custom backdrop is active derives the
  // base light/dark theme and accent from the image.
  void applyCustom(const QString &savedTheme);
  void refresh(); // re-emit changed() without switching theme (zoom repaint)
  bool isDark() const { return theme_.dark; }

signals:
  void changed();

private:
  explicit ThemeManager(QObject *parent = nullptr);
  Theme theme_ = Theme::charcoalDark();
};

} // namespace lazycoder
