#include "ide/ui/Theme.h"
#include "ide/ui/ThemeManager.h"
#include "ide/ui/ThemeRegistry.h"

namespace {
// Remembered so a UI-zoom change can re-apply the active theme with scaled type.
QString g_themeName = ThemeRegistry::defaultId();
int g_uiDelta = 0;
} // namespace

void applyTheme(const QString &name, int uiDelta) {
    g_themeName = ThemeRegistry::instance().contains(name) ? name
                                                          : ThemeRegistry::defaultId();
    g_uiDelta = uiDelta;
    // Route the type scale through the manager so zoom and theme stay in step.
    ThemeManager::instance().setTheme(g_themeName);
    if (uiDelta != 0) ThemeManager::instance().refresh(uiDelta);
}

void reapplyWithUiDelta(int uiDelta) {
    g_uiDelta = uiDelta;
    ThemeManager::instance().refresh(uiDelta);
}

QStringList availableThemes() {
    QStringList ids;
    for (const ThemeDefinition &t : ThemeRegistry::instance().all()) ids.append(t.id);
    return ids;
}

QString currentThemeName() { return g_themeName; }

bool isMonoTheme() { return ThemeManager::instance().isMono(); }

SyntaxColors syntaxColors() {
    const ThemeManager &m = ThemeManager::instance();
    return SyntaxColors{
        m.color(ThemeKeys::comment), m.color(ThemeKeys::keyword),
        m.color(ThemeKeys::string), m.color(ThemeKeys::number),
        m.color(ThemeKeys::type), m.color(ThemeKeys::function)};
}

QColor termPaletteColor(int index) { return ThemeManager::instance().terminalColor(index); }

QColor gitBadgeColor(const QString &code, bool mono) {
    const ThemeManager &t = ThemeManager::instance();
    const QChar b = code.trimmed().isEmpty() ? QChar()
        : (code.startsWith(QLatin1String("??")) ? QChar(QLatin1Char('U'))
                                               : code.trimmed().at(0).toUpper());
    if (b.isNull()) return {};
    if (b == QLatin1Char('M')) return t.color(ThemeKeys::gitModified);
    if (b == QLatin1Char('R')) return t.color(ThemeKeys::gitRenamed);
    if (b == QLatin1Char('A')) return t.color(ThemeKeys::gitAdded);
    if (b == QLatin1Char('U')) return t.color(ThemeKeys::gitUntracked);
    if (b == QLatin1Char('D')) return t.color(ThemeKeys::gitDeleted);
    if (b == QLatin1Char('C')) return t.color(ThemeKeys::gitConflict);
    if (mono) return t.color(ThemeKeys::gitUntracked);
    return t.color(ThemeKeys::gitModified);
}

QColor desaturate(const QColor &c) {
    if (!ThemeManager::instance().isMono()) return c;
    const int g = qGray(c.rgb());
    return QColor(g, g, g, c.alpha());
}
