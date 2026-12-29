#pragma once
#include <QApplication>
#include <QColor>
#include <QString>
#include <QStringList>

#include "ide/ui/ThemeDefinition.h"

// Compatibility surface for existing call sites. The colour data now lives in
// ThemeManager (ui/ThemeManager.h); these helpers delegate to it so widgets can
// migrate to semantic keys incrementally without a big-bang change.
//
// New code should prefer ThemeManager::instance().color(ThemeKeys::...).

void applyTheme(const QString &name, int uiDelta = 0);
void reapplyWithUiDelta(int uiDelta);
QStringList availableThemes();
QString currentThemeName();
bool isMonoTheme();

// Editor syntax colours resolved from the active theme.
struct SyntaxColors {
    QColor comment;
    QColor keyword;
    QColor string;
    QColor number;
    QColor type;
    QColor function;
};
SyntaxColors syntaxColors();

// ANSI 0-7 terminal colours from the active theme.
QColor termPaletteColor(int index);

// Returns a greyscale version of `c` for the high-contrast theme, `c` otherwise.
QColor desaturate(const QColor &c);

// Theme-aware git badge colour for a porcelain XY code.
//
// GitStatus::badgeColor predates the theme engine and is compiled from a
// read-only source file, so the theme lookup lives here and every writable call
// site goes through this instead. Keeping it in one place means the badge
// colours stay consistent with the rest of the palette.
QColor gitBadgeColor(const QString &code, bool mono);
