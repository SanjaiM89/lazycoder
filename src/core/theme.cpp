#include "core/theme.h"

#include "ui/backdrop.h"
#include "ui/glass_surfaces.h"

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

Theme Theme::charcoalDark()
{
  Theme t;
  t.name = QStringLiteral("charcoal-dark");
  t.dark = true;
  // Layered charcoal (ZCode-style): a dark content well framed by lighter
  // chrome. Canvas #161616; sidebar, dialogs, rows, cards and the composer
  // sit one step up at #2b2b2b, so panels read as panels instead of melting
  // into one black sheet. Inset fields and chips drop to #202020.
  t.bgLayout = QColor(QStringLiteral("#161616"));
  t.bgContainer = QColor(QStringLiteral("#2b2b2b"));
  t.bgBase = QColor(QStringLiteral("#161616"));
  t.bgElevated = QColor(QStringLiteral("#2b2b2b"));
  t.bgSubtle = QColor(QStringLiteral("#202020"));
  t.bgMuted = QColor(QStringLiteral("#343434"));
  t.bgInset = QColor(QStringLiteral("#111111"));
  t.bgHover = QColor(255, 255, 255, 14);
  t.bgActive = QColor(QStringLiteral("#3a3a3a"));
  t.composerBg = QColor(QStringLiteral("#000000"));

  t.textPrimary = QColor(QStringLiteral("#f5f5f5"));
  t.textSecondary = QColor(QStringLiteral("#c2c2c2"));
  t.textTertiary = QColor(QStringLiteral("#9a9a9a"));
  t.textMuted = QColor(QStringLiteral("#858585"));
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

  t.codeBg = QColor(QStringLiteral("#202020"));
  // Blue text selection with white foreground (pinned HighlightedText in the
  // text widgets so selected text never falls back to charcoal).
  t.selection = QColor(QStringLiteral("#264f78"));
  t.scrollbar = QColor(255, 255, 255, 28);
  t.heroTint = QColor(QStringLiteral("#161616"));
  t.statusBg = QColor(QStringLiteral("#161616"));
  // User bubble = fillSecondary at 55% over the canvas (#2a2a2a).
  t.fillSecondary = QColor(QStringLiteral("#3a3a3a"));
  t.fillTertiary = QColor(QStringLiteral("#2b2b2b"));
  t.shadowSm = QColor(0, 0, 0, 61);
  t.shadowMd = QColor(0, 0, 0, 26);
  t.shadowLg = QColor(0, 0, 0, 102);
  // Edges a step above both tiers: visible on the canvas and on #2b2b2b.
  t.border = QColor(QStringLiteral("#3a3a3a"));
  t.borderSecondary = QColor(QStringLiteral("#414141"));
  t.borderTertiary = QColor(QStringLiteral("#303030"));
  t.borderStrong = QColor(QStringLiteral("#4a4a4a"));
  // Mid-grey rim base: a soft highlight on the #2b2b2b chrome, never stark.
  t.glassRim = QColor(150, 150, 150, 255);
  // Hover lift for glass items (one step above the #2b2b2b surfaces).
  t.hoverTint = QColor(QStringLiteral("#353535"));
  // Amber highlight. Dark ink on amber fills: white on #fcc773 is 1.7:1.
  t.violet = QColor(QStringLiteral("#fcc773"));
  t.violetHover = QColor(QStringLiteral("#ffd696"));
  t.violetFocus = QColor(QStringLiteral("#fcc773"));
  t.focusRing = t.violetFocus;
  t.violetSoft = QColor(252, 199, 115, 34);
  t.violetFg = QColor(QStringLiteral("#1c1c1c"));
  t.violetGradientStart = QColor(QStringLiteral("#ffd696"));
  t.violetGradientEnd = QColor(QStringLiteral("#f5b955"));
  t.selectionFg = QColor(QStringLiteral("#1c1c1c"));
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
  t.composerBg = QColor(QStringLiteral("#f0f0f0"));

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
  // Glass rim stays soft neutral instead of stark white.
  t.glassRim = QColor(0, 0, 0, 70);
  // Subtle hover lift so hovered glass items aren't a solid white.
  t.hoverTint = QColor(QStringLiteral("#dcdcdc"));
  // Amber highlight in its ink grade: #fcc773 is 1.7:1 on white, so links,
  // focus rings and selected labels use a deep amber and keep >= 4.5:1.
  t.violet = QColor(QStringLiteral("#a66200"));
  t.violetHover = QColor(QStringLiteral("#8f5400"));
  t.violetFocus = QColor(QStringLiteral("#b97200"));
  t.focusRing = t.violetFocus;
  t.violetSoft = QColor(166, 98, 0, 30);
  t.violetFg = QColor(QStringLiteral("#ffffff"));
  t.violetGradientStart = QColor(QStringLiteral("#c07a08"));
  t.violetGradientEnd = QColor(QStringLiteral("#a66200"));
  t.selectionFg = QColor(QStringLiteral("#ffffff"));
  return t;
}

// Warm charcoal + ember, sampled from the Anderson editor colorscheme:
// #363432 editor background, cream foreground, burnt-orange keywords.
QString Theme::migrateName(const QString &name)
{
  const QString lower = name.trimmed().toLower();
  if (lower == QStringLiteral("charcoal-light") || lower == QStringLiteral("light")
      || lower.endsWith(QStringLiteral("-light")) || lower == QStringLiteral("light-parchment"))
    return QStringLiteral("charcoal-light");
  return QStringLiteral("charcoal-dark");
}

Theme Theme::byName(const QString &name)
{
  return migrateName(name) == QStringLiteral("charcoal-light") ? charcoalLight() : charcoalDark();
}

QStringList Theme::names()
{
  return {QStringLiteral("charcoal-dark"), QStringLiteral("charcoal-light")};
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
  return t.focusRing.isValid() ? t.focusRing : t.violetFocus;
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
    if (QGuiApplication::instance()) {
      // JetBrains Mono ships in the bundled canvas fonts; registering it here
      // gives every code surface the same crisp programming font even when
      // the host has no developer fonts installed.
      QFontDatabase::addApplicationFont(
          QStringLiteral(":/resources/skills/canvas-design/canvas-fonts/JetBrainsMono-Regular.ttf"));
      QFontDatabase::addApplicationFont(
          QStringLiteral(":/resources/skills/canvas-design/canvas-fonts/JetBrainsMono-Bold.ttf"));
    }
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
  if (!mono) {
    // Match Electron/Chromium (Antigravity) smooth Inter rendering instead of
    // harsh full-pixel stem snapping on Linux FreeType.
    font.setHintingPreference(QFont::PreferNoHinting);
    font.setStyleStrategy(QFont::PreferAntialias);
    font.setWeight(QFont::Weight(weight));
    font.setItalic(italic);
  } else {
    // VS Code-style code text: grayscale antialiasing (no RGB fringing),
    // vertical hinting for crisp stems at 1x, and ligatures off by default.
    // setStyleHint resets the strategy, so set the strategy afterwards.
    font.setHintingPreference(QFont::PreferVerticalHinting);
    font.setStyleHint(QFont::Monospace);
    font.setStyleStrategy(QFont::StyleStrategy(QFont::PreferAntialias | QFont::NoSubpixelAntialias));
    font.setWeight(QFont::Weight(weight));
    font.setItalic(italic);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    font.setFeature(QFont::Tag("liga"), 0);
    font.setFeature(QFont::Tag("calt"), 0);
    font.setFeature(QFont::Tag("dlig"), 0);
#endif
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

void ThemeManager::applyCustom(const QString &savedTheme)
{
  if (!backdrop::active()) {
    theme_ = Theme::byName(savedTheme);
  } else {
    // Custom background: always dark glass with light text, whatever the
    // image. Ink is alpha-white so the wallpaper still reads through, but
    // the tiers stay dense enough to hold >= 3:1 on the dimmed window layer
    // (backdrop caps that layer's brightness; see backdrop::effectiveDim).
    Theme next = Theme::charcoalDark();
    next.textPrimary = QColor(255, 255, 255, 245);    // white 96%
    next.textSecondary = QColor(255, 255, 255, 199);  // white 78%
    next.textTertiary = QColor(255, 255, 255, 173);   // white 68%
    next.textMuted = QColor(255, 255, 255, 148);      // placeholder 58%
    next.border = QColor(255, 255, 255, 0);
    next.borderSecondary = QColor(255, 255, 255, 0);
    next.borderTertiary = QColor(255, 255, 255, 0);
    next.borderStrong = QColor(255, 255, 255, 0);
    next.codeBg = QColor(255, 255, 255, 14);
    next.fillSecondary = QColor(255, 255, 255, 14);
    next.fillTertiary = QColor(255, 255, 255, 22);
    next.bgHover = QColor(255, 255, 255, 12);
    next.bgActive = QColor(255, 255, 255, 22);
    next.scrollbar = QColor(255, 255, 255, 110);
    next.hoverTint = QColor(255, 255, 255, 12);
    next.glassRim = QColor(255, 255, 255, 255);

    const QColor a = backdrop::accent();
    next.accent = a;
    next.violet = a;
    next.violetFocus = a;
    next.focusRing = a;
    next.primary = a;
    next.violetHover = a.lighter(115);
    next.violetGradientStart = a.lighter(112);
    next.violetGradientEnd = a;
    next.violetSoft = QColor(a.red(), a.green(), a.blue(), 38);
    next.primaryHover = a.lighter(112);
    next.primaryActive = a.darker(110);
    next.primarySoft = QColor(a.red(), a.green(), a.blue(), 20);
    next.primarySofter = QColor(a.red(), a.green(), a.blue(), 10);
    next.selection = a;
    // Wallpaper-derived highlights are light enough for dark ink.
    next.violetFg = QColor(QStringLiteral("#1c1c1c"));
    next.selectionFg = next.violetFg;
    next.primaryFg = next.violetFg;
    theme_ = next;
  }
  applyApplicationPalette(theme_);
  if (qApp) qApp->setStyleSheet(backdrop::active() ? backdrop::controlsQss() : QString());
  emit changed();
}

} // namespace lazycoder
