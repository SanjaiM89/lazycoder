#include "ide/ui/ThemeRegistry.h"

#include "core/theme.h"

#include <QDir>
#include <QStandardPaths>

namespace {

QColor alpha(const QColor &c, int a)
{
    QColor out = c;
    out.setAlpha(a);
    return out;
}

ThemeDefinition buildFromLazyCoder(bool dark)
{
    const lazycoder::Theme t = dark ? lazycoder::Theme::charcoalDark()
                                    : lazycoder::Theme::charcoalLight();
    ThemeDefinition d;
    d.id = dark ? QStringLiteral("lazycoder-dark") : QStringLiteral("lazycoder-light");
    d.name = dark ? QStringLiteral("LazyCoder Dark") : QStringLiteral("LazyCoder Light");
    d.family = QStringLiteral("LazyCoder");
    d.type = dark ? ThemeType::Dark : ThemeType::Light;
    d.order = dark ? 0 : 1;

    auto put = [&d](const QString &key, const QColor &c) { d.colors.insert(key, c); };
    put(ThemeKeys::windowBackground, t.bgBase);
    put(ThemeKeys::windowForeground, t.textPrimary);
    put(ThemeKeys::text, t.textPrimary);
    put(ThemeKeys::secondaryText, t.textSecondary);
    put(ThemeKeys::disabledText, t.textMuted);
    put(ThemeKeys::border, t.border);
    put(ThemeKeys::divider, t.borderSecondary);
    put(ThemeKeys::accent, t.violet);
    put(ThemeKeys::accentHover, t.violetHover);
    put(ThemeKeys::accentPressed, t.violetGradientEnd);
    put(ThemeKeys::focus, t.violetFocus);
    put(ThemeKeys::accentForeground, t.violetFg);

    put(ThemeKeys::editorBackground, t.bgBase);
    put(ThemeKeys::editorForeground, t.textPrimary);
    put(ThemeKeys::editorBorder, t.border);
    put(ThemeKeys::currentLine, t.bgSubtle);
    put(ThemeKeys::selection, t.selection);
    put(ThemeKeys::inactiveSelection, alpha(t.selection, 90));
    put(ThemeKeys::lineNumber, t.textMuted);
    put(ThemeKeys::activeLineNumber, t.textSecondary);
    put(ThemeKeys::whitespace, t.borderTertiary);
    put(ThemeKeys::indentGuide, t.borderTertiary);
    put(ThemeKeys::indentGuideActive, t.borderStrong);
    put(ThemeKeys::foldMarker, t.textMuted);
    put(ThemeKeys::foldMarkerHover, t.textPrimary);

    put(ThemeKeys::tabBackground, t.bgBase);
    put(ThemeKeys::tabForeground, t.textSecondary);
    put(ThemeKeys::activeTabBackground, t.bgContainer);
    put(ThemeKeys::activeTabForeground, t.textPrimary);
    put(ThemeKeys::inactiveTabBackground, t.bgBase);
    put(ThemeKeys::inactiveTabForeground, t.textSecondary);
    put(ThemeKeys::tabBorder, t.border);
    put(ThemeKeys::tabHover, t.bgHover);
    put(ThemeKeys::tabCloseForeground, t.textSecondary);
    put(ThemeKeys::tabCloseHover, t.bgHover);
    put(ThemeKeys::modifiedIndicator, t.violet);

    put(ThemeKeys::sidebarBackground, t.bgContainer);
    put(ThemeKeys::sidebarForeground, t.textPrimary);
    put(ThemeKeys::sidebarHover, t.bgHover);
    put(ThemeKeys::sidebarSelected, t.violetSoft);
    put(ThemeKeys::sidebarBorder, t.border);
    put(ThemeKeys::sectionHeader, t.textMuted);
    put(ThemeKeys::activityBarBackground, t.bgSubtle);
    put(ThemeKeys::activityBarForeground, t.textSecondary);
    put(ThemeKeys::activityBarActive, t.violet);

    put(ThemeKeys::treeBackground, t.bgContainer);
    put(ThemeKeys::treeForeground, t.textPrimary);
    put(ThemeKeys::treeHover, t.bgHover);
    put(ThemeKeys::treeSelected, t.violetSoft);
    put(ThemeKeys::treeModified, t.violet);
    put(ThemeKeys::treeAdded, t.success);
    put(ThemeKeys::treeDeleted, t.danger);
    put(ThemeKeys::treeRenamed, t.info);

    put(ThemeKeys::gitAdded, t.success);
    put(ThemeKeys::gitModified, t.warning);
    put(ThemeKeys::gitDeleted, t.danger);
    put(ThemeKeys::gitRenamed, t.info);
    put(ThemeKeys::gitUntracked, t.success);
    put(ThemeKeys::gitConflict, t.danger);

    put(ThemeKeys::terminalBackground, t.codeBg);
    put(ThemeKeys::terminalForeground, t.textPrimary);
    put(ThemeKeys::terminalCursor, t.violet);
    put(ThemeKeys::terminalSelection, t.selection);

    put(ThemeKeys::buttonBackground, t.bgContainer);
    put(ThemeKeys::buttonForeground, t.textPrimary);
    put(ThemeKeys::buttonHover, t.bgActive);
    put(ThemeKeys::buttonPressed, t.bgMuted);
    put(ThemeKeys::inputBackground, t.bgInset);
    put(ThemeKeys::inputForeground, t.textPrimary);
    put(ThemeKeys::inputBorder, t.border);
    put(ThemeKeys::inputFocus, t.violet);
    put(ThemeKeys::menuBackground, t.bgElevated);
    put(ThemeKeys::menuForeground, t.textPrimary);
    put(ThemeKeys::menuHover, t.bgHover);
    put(ThemeKeys::menuSelected, t.violetSoft);
    put(ThemeKeys::scrollbarBackground, Qt::transparent);
    put(ThemeKeys::scrollbarHandle, t.scrollbar);
    put(ThemeKeys::scrollbarHandleHover, t.textMuted);
    put(ThemeKeys::tooltipBackground, t.bgElevated);
    put(ThemeKeys::tooltipForeground, t.textPrimary);
    put(ThemeKeys::statusBarBackground, t.bgContainer);
    put(ThemeKeys::statusBarForeground, t.textSecondary);

    put(ThemeKeys::error, t.danger);
    put(ThemeKeys::warning, t.warning);
    put(ThemeKeys::information, t.info);
    put(ThemeKeys::hint, t.textMuted);

    const QColor comment = dark ? QColor(QStringLiteral("#858585")) : QColor(QStringLiteral("#6b7280"));
    const QColor keyword = dark ? QColor(QStringLiteral("#fcc773")) : QColor(QStringLiteral("#9a5b00"));
    const QColor string = dark ? QColor(QStringLiteral("#a5d6a7")) : QColor(QStringLiteral("#1b7f3b"));
    const QColor number = dark ? QColor(QStringLiteral("#f08a3c")) : QColor(QStringLiteral("#b45309"));
    const QColor function = dark ? QColor(QStringLiteral("#7cc4ff")) : QColor(QStringLiteral("#1d4ed8"));
    const QColor type = dark ? QColor(QStringLiteral("#4ec9b0")) : QColor(QStringLiteral("#267f99"));
    const QColor tag = dark ? QColor(QStringLiteral("#ff7b72")) : QColor(QStringLiteral("#b91c1c"));
    const QColor preprocessor = dark ? QColor(QStringLiteral("#c586c0")) : QColor(QStringLiteral("#8b3fb8"));
    const QColor builtin = dark ? QColor(QStringLiteral("#569cd6")) : QColor(QStringLiteral("#0550ae"));
    put(ThemeKeys::comment, comment);
    put(ThemeKeys::keyword, keyword);
    put(ThemeKeys::string, string);
    put(ThemeKeys::number, number);
    put(ThemeKeys::function, function);
    put(ThemeKeys::method, function);
    put(ThemeKeys::type, type);
    put(ThemeKeys::interface, type);
    put(ThemeKeys::variable, t.textPrimary);
    put(ThemeKeys::constant, number);
    put(ThemeKeys::property, t.textSecondary);
    put(ThemeKeys::parameter, t.textPrimary);
    put(ThemeKeys::operator_, t.textSecondary);
    put(ThemeKeys::punctuation, t.textTertiary);
    put(ThemeKeys::preprocessor, preprocessor);
    put(ThemeKeys::annotation, keyword);
    put(ThemeKeys::decorator, keyword);
    put(ThemeKeys::builtin, builtin);
    put(ThemeKeys::regex, string);
    put(ThemeKeys::escapeSequence, number);
    put(ThemeKeys::tag, tag);
    put(ThemeKeys::attribute, keyword);

    put(ThemeKeys::diffAddedBackground, t.successSoft);
    put(ThemeKeys::diffRemovedBackground, t.dangerSoft);
    put(ThemeKeys::editorGroupBorder, t.border);
    put(ThemeKeys::editorGroupBackground, t.bgLayout);
    return d;
}

} // namespace

ThemeRegistry &ThemeRegistry::instance()
{
    static ThemeRegistry reg;
    return reg;
}

ThemeDefinition ThemeRegistry::fromLazyCoder(bool dark)
{
    return buildFromLazyCoder(dark);
}

QVector<ThemeDefinition> ThemeRegistry::all() const
{
    QVector<ThemeDefinition> out{buildFromLazyCoder(true), buildFromLazyCoder(false)};
    for (const ThemeDefinition &t : m_userThemes) out.append(t);
    return out;
}

ThemeDefinition ThemeRegistry::byId(const QString &id) const
{
    if (id == QStringLiteral("lazycoder-light") || id == QStringLiteral("charcoal-light"))
        return buildFromLazyCoder(false);
    if (id == QStringLiteral("lazycoder-dark") || id == QStringLiteral("charcoal-dark"))
        return buildFromLazyCoder(true);
    for (const ThemeDefinition &t : m_userThemes)
        if (t.id == id) return t;
    return {};
}

QStringList ThemeRegistry::families() const
{
    return QStringList{QStringLiteral("LazyCoder")};
}

QVector<ThemeDefinition> ThemeRegistry::inFamily(const QString &family) const
{
    if (family != QStringLiteral("LazyCoder")) return {};
    return {buildFromLazyCoder(true), buildFromLazyCoder(false)};
}

void ThemeRegistry::loadFrom(const QString &)
{
}

bool ThemeRegistry::registerUserTheme(const ThemeDefinition &theme)
{
    if (!theme.valid()) return false;
    for (ThemeDefinition &existing : m_userThemes) {
        if (existing.id == theme.id) {
            existing = theme;
            return true;
        }
    }
    m_userThemes.append(theme);
    return true;
}

QString ThemeRegistry::userThemeDirectory()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
        + QStringLiteral("/ide-themes");
}

bool ThemeRegistry::validate(const ThemeDefinition &theme, QStringList *missing)
{
    QStringList lack;
    for (const QString &key : ThemeKeys::all())
        if (!theme.has(key) || !theme.color(key).isValid()) lack.append(key);
    if (missing) *missing = lack;
    return lack.isEmpty();
}
