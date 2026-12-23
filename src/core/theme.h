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
  QString name = QStringLiteral("forest-dark");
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

  // Composer violet accent (dark defaults; light themes override).
  QColor violet = QColor(QStringLiteral("#9a73f8"));
  QColor violetHover = QColor(QStringLiteral("#b197fb"));
  QColor violetFocus = QColor(QStringLiteral("#a585f9"));
  QColor violetSoft = QColor(154, 115, 248, 38);
  QColor violetFg = QColor(QStringLiteral("#1c1c1c"));
  QColor violetGradientStart = QColor(QStringLiteral("#b197fb"));
  QColor violetGradientEnd = QColor(QStringLiteral("#9a73f8"));

  // Mode identity colours (composer mode menu).
  QColor modePlan = QColor(QStringLiteral("#f08a3c"));
  QColor modeAsk = QColor(QStringLiteral("#2fc46b"));
  QColor modeDebug = QColor(QStringLiteral("#ef4a4a"));

  QColor codeBg;
  QColor selection;
  // Foreground on violet selection (always white per the composer design).
  QColor selectionFg = QColor(QStringLiteral("#ffffff"));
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

  static Theme forestLight();
  static Theme forestDark();
  static Theme blueLight();
  static Theme blueDark();
  static Theme macosLight();
  static Theme macosDark();
  static Theme andersonLight();
  static Theme andersonDark();
  static Theme quantumLight();
  static Theme quantumDark();
  static Theme acidLight();
  static Theme acidDark();
  static Theme charcoalLight();
  static Theme charcoalDark();
  static Theme byName(const QString &name);
  static QStringList names();

  // Alpha-composited helper used for hover washes and glows.
  QColor alpha(const QColor &color, qreal opacity) const;
};

// Focus ring/border colour: explicit override when set (charcoal neutral grey),
// else the primary accent. Glass rim/sheen base: explicit override when set
// (charcoal soft neutral grey), else pure white.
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
  void refresh(); // re-emit changed() without switching theme (zoom repaint)
  bool isDark() const { return theme_.dark; }

signals:
  void changed();

private:
  explicit ThemeManager(QObject *parent = nullptr);
  Theme theme_ = Theme::quantumDark();
};

} // namespace lazycoder
