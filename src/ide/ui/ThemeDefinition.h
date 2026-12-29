#pragma once
#include <QColor>
#include <QMap>
#include <QString>
#include <QStringList>

// A theme is pure data: a flat map of semantic colour keys to values. Nothing
// in the UI knows which theme is active; it asks for "editorBackground" or
// "gitAdded" and the active theme answers.
//
// The key set lives in ThemeKeys (see themeKeys()). Keeping it flat and
// string-keyed is deliberate: a theme can be loaded from JSON without any C++
// change, which is what makes adding a new theme a data-only operation.

enum class ThemeType { Dark, Light, HighContrastDark, HighContrastLight };

struct ThemeDefinition {
    QString id;          // stable key used in settings ("vscode-dark-plus")
    QString name;        // display name ("Dark+")
    QString family;      // grouping in the picker ("VS Code" / "JetBrains")
    ThemeType type = ThemeType::Dark;
    // Ordered so the picker can list themes in a deliberate order rather than
    // hash order.
    int order = 0;

    QMap<QString, QColor> colors;
    // Optional metadata (e.g. "basedOn" for a derived theme).
    QMap<QString, QString> meta;

    bool valid() const { return !id.isEmpty() && !colors.isEmpty(); }
    bool isDark() const {
        return type == ThemeType::Dark || type == ThemeType::HighContrastDark;
    }
    bool isHighContrast() const {
        return type == ThemeType::HighContrastDark || type == ThemeType::HighContrastLight;
    }

    // Falls back to `fallback` when the theme does not define the key, so a
    // partial theme (or a future key added to the app) never yields a colour
    // that Qt silently interprets as black.
    QColor color(const QString &key, const QColor &fallback = QColor()) const {
        const auto it = colors.constFind(key);
        if (it != colors.constEnd()) return it.value();
        return fallback;
    }
    bool has(const QString &key) const { return colors.contains(key); }

    // JSON round-trip. Unknown keys are preserved so a theme authored outside
    // the app is not silently trimmed.
    static ThemeDefinition fromJson(const QByteArray &json, QString *error = nullptr);
    QByteArray toJson() const;

    // Applies `overrides` on top of this theme. Used for inheritance between
    // bundled themes (e.g. a variant that only changes a few keys).
    ThemeDefinition merged(const QMap<QString, QColor> &overrides) const;
};

// The complete set of semantic keys the application consumes. Kept in one
// place so adding a colour is a single edit plus a fallback.
class ThemeKeys {
public:
    // General chrome.
    static const QString windowBackground, windowForeground, text, secondaryText,
        disabledText, border, divider, accent, accentHover, accentPressed, focus,
        accentForeground;
    // Editor surface.
    static const QString editorBackground, editorForeground, editorBorder,
        currentLine, selection, inactiveSelection, lineNumber, activeLineNumber,
        whitespace, indentGuide, indentGuideActive, foldMarker, foldMarkerHover;
    // Tabs.
    static const QString tabBackground, tabForeground, activeTabBackground,
        activeTabForeground, inactiveTabBackground, inactiveTabForeground,
        tabBorder, tabHover, tabCloseForeground, tabCloseHover, modifiedIndicator;
    // Sidebar / explorer.
    static const QString sidebarBackground, sidebarForeground, sidebarHover,
        sidebarSelected, sidebarBorder, sectionHeader, activityBarBackground,
        activityBarForeground, activityBarActive;
    static const QString treeBackground, treeForeground, treeHover, treeSelected,
        treeModified, treeAdded, treeDeleted, treeRenamed;
    // Git status.
    static const QString gitAdded, gitModified, gitDeleted, gitRenamed,
        gitUntracked, gitConflict;
    // Terminal.
    static const QString terminalBackground, terminalForeground, terminalCursor,
        terminalSelection;
    // Controls.
    static const QString buttonBackground, buttonForeground, buttonHover,
        buttonPressed, inputBackground, inputForeground, inputBorder, inputFocus,
        menuBackground, menuForeground, menuHover, menuSelected,
        scrollbarBackground, scrollbarHandle, scrollbarHandleHover,
        tooltipBackground, tooltipForeground, statusBarBackground,
        statusBarForeground;
    // Diagnostics.
    static const QString error, warning, information, hint;
    // Syntax.
    static const QString comment, keyword, string, number, function, method,
        type, interface, variable, constant, property, parameter, operator_,
        punctuation, preprocessor, annotation, decorator, builtin, regex,
        escapeSequence, tag, attribute;
    // Diff.
    static const QString diffAddedBackground, diffRemovedBackground;
    // Editor group (split) surface.
    static const QString editorGroupBorder, editorGroupBackground;

    // Every key, for validation and for the loader's "unknown key" check.
    static QStringList all();
};
