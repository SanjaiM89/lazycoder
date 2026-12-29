#include "ide/ui/ThemeDefinition.h"

#include <QJsonDocument>
#include <QJsonObject>

const QString ThemeKeys::windowBackground = QStringLiteral("windowBackground");
const QString ThemeKeys::windowForeground = QStringLiteral("windowForeground");
const QString ThemeKeys::text = QStringLiteral("text");
const QString ThemeKeys::secondaryText = QStringLiteral("secondaryText");
const QString ThemeKeys::disabledText = QStringLiteral("disabledText");
const QString ThemeKeys::border = QStringLiteral("border");
const QString ThemeKeys::divider = QStringLiteral("divider");
const QString ThemeKeys::accent = QStringLiteral("accent");
const QString ThemeKeys::accentHover = QStringLiteral("accentHover");
const QString ThemeKeys::accentPressed = QStringLiteral("accentPressed");
const QString ThemeKeys::focus = QStringLiteral("focus");
const QString ThemeKeys::accentForeground = QStringLiteral("accentForeground");

const QString ThemeKeys::editorBackground = QStringLiteral("editorBackground");
const QString ThemeKeys::editorForeground = QStringLiteral("editorForeground");
const QString ThemeKeys::editorBorder = QStringLiteral("editorBorder");
const QString ThemeKeys::currentLine = QStringLiteral("currentLine");
const QString ThemeKeys::selection = QStringLiteral("selection");
const QString ThemeKeys::inactiveSelection = QStringLiteral("inactiveSelection");
const QString ThemeKeys::lineNumber = QStringLiteral("lineNumber");
const QString ThemeKeys::activeLineNumber = QStringLiteral("activeLineNumber");
const QString ThemeKeys::whitespace = QStringLiteral("whitespace");
const QString ThemeKeys::indentGuide = QStringLiteral("indentGuide");
const QString ThemeKeys::indentGuideActive = QStringLiteral("indentGuideActive");
const QString ThemeKeys::foldMarker = QStringLiteral("foldMarker");
const QString ThemeKeys::foldMarkerHover = QStringLiteral("foldMarkerHover");

const QString ThemeKeys::tabBackground = QStringLiteral("tabBackground");
const QString ThemeKeys::tabForeground = QStringLiteral("tabForeground");
const QString ThemeKeys::activeTabBackground = QStringLiteral("activeTabBackground");
const QString ThemeKeys::activeTabForeground = QStringLiteral("activeTabForeground");
const QString ThemeKeys::inactiveTabBackground = QStringLiteral("inactiveTabBackground");
const QString ThemeKeys::inactiveTabForeground = QStringLiteral("inactiveTabForeground");
const QString ThemeKeys::tabBorder = QStringLiteral("tabBorder");
const QString ThemeKeys::tabHover = QStringLiteral("tabHover");
const QString ThemeKeys::tabCloseForeground = QStringLiteral("tabCloseForeground");
const QString ThemeKeys::tabCloseHover = QStringLiteral("tabCloseHover");
const QString ThemeKeys::modifiedIndicator = QStringLiteral("modifiedIndicator");

const QString ThemeKeys::sidebarBackground = QStringLiteral("sidebarBackground");
const QString ThemeKeys::sidebarForeground = QStringLiteral("sidebarForeground");
const QString ThemeKeys::sidebarHover = QStringLiteral("sidebarHover");
const QString ThemeKeys::sidebarSelected = QStringLiteral("sidebarSelected");
const QString ThemeKeys::sidebarBorder = QStringLiteral("sidebarBorder");
const QString ThemeKeys::sectionHeader = QStringLiteral("sectionHeader");
const QString ThemeKeys::activityBarBackground = QStringLiteral("activityBarBackground");
const QString ThemeKeys::activityBarForeground = QStringLiteral("activityBarForeground");
const QString ThemeKeys::activityBarActive = QStringLiteral("activityBarActive");

const QString ThemeKeys::treeBackground = QStringLiteral("treeBackground");
const QString ThemeKeys::treeForeground = QStringLiteral("treeForeground");
const QString ThemeKeys::treeHover = QStringLiteral("treeHover");
const QString ThemeKeys::treeSelected = QStringLiteral("treeSelected");
const QString ThemeKeys::treeModified = QStringLiteral("treeModified");
const QString ThemeKeys::treeAdded = QStringLiteral("treeAdded");
const QString ThemeKeys::treeDeleted = QStringLiteral("treeDeleted");
const QString ThemeKeys::treeRenamed = QStringLiteral("treeRenamed");

const QString ThemeKeys::gitAdded = QStringLiteral("gitAdded");
const QString ThemeKeys::gitModified = QStringLiteral("gitModified");
const QString ThemeKeys::gitDeleted = QStringLiteral("gitDeleted");
const QString ThemeKeys::gitRenamed = QStringLiteral("gitRenamed");
const QString ThemeKeys::gitUntracked = QStringLiteral("gitUntracked");
const QString ThemeKeys::gitConflict = QStringLiteral("gitConflict");

const QString ThemeKeys::terminalBackground = QStringLiteral("terminalBackground");
const QString ThemeKeys::terminalForeground = QStringLiteral("terminalForeground");
const QString ThemeKeys::terminalCursor = QStringLiteral("terminalCursor");
const QString ThemeKeys::terminalSelection = QStringLiteral("terminalSelection");

const QString ThemeKeys::buttonBackground = QStringLiteral("buttonBackground");
const QString ThemeKeys::buttonForeground = QStringLiteral("buttonForeground");
const QString ThemeKeys::buttonHover = QStringLiteral("buttonHover");
const QString ThemeKeys::buttonPressed = QStringLiteral("buttonPressed");
const QString ThemeKeys::inputBackground = QStringLiteral("inputBackground");
const QString ThemeKeys::inputForeground = QStringLiteral("inputForeground");
const QString ThemeKeys::inputBorder = QStringLiteral("inputBorder");
const QString ThemeKeys::inputFocus = QStringLiteral("inputFocus");
const QString ThemeKeys::menuBackground = QStringLiteral("menuBackground");
const QString ThemeKeys::menuForeground = QStringLiteral("menuForeground");
const QString ThemeKeys::menuHover = QStringLiteral("menuHover");
const QString ThemeKeys::menuSelected = QStringLiteral("menuSelected");
const QString ThemeKeys::scrollbarBackground = QStringLiteral("scrollbarBackground");
const QString ThemeKeys::scrollbarHandle = QStringLiteral("scrollbarHandle");
const QString ThemeKeys::scrollbarHandleHover = QStringLiteral("scrollbarHandleHover");
const QString ThemeKeys::tooltipBackground = QStringLiteral("tooltipBackground");
const QString ThemeKeys::tooltipForeground = QStringLiteral("tooltipForeground");
const QString ThemeKeys::statusBarBackground = QStringLiteral("statusBarBackground");
const QString ThemeKeys::statusBarForeground = QStringLiteral("statusBarForeground");

const QString ThemeKeys::error = QStringLiteral("error");
const QString ThemeKeys::warning = QStringLiteral("warning");
const QString ThemeKeys::information = QStringLiteral("information");
const QString ThemeKeys::hint = QStringLiteral("hint");

const QString ThemeKeys::comment = QStringLiteral("comment");
const QString ThemeKeys::keyword = QStringLiteral("keyword");
const QString ThemeKeys::string = QStringLiteral("string");
const QString ThemeKeys::number = QStringLiteral("number");
const QString ThemeKeys::function = QStringLiteral("function");
const QString ThemeKeys::method = QStringLiteral("method");
const QString ThemeKeys::type = QStringLiteral("type");
const QString ThemeKeys::interface = QStringLiteral("interface");
const QString ThemeKeys::variable = QStringLiteral("variable");
const QString ThemeKeys::constant = QStringLiteral("constant");
const QString ThemeKeys::property = QStringLiteral("property");
const QString ThemeKeys::parameter = QStringLiteral("parameter");
const QString ThemeKeys::operator_ = QStringLiteral("operator");
const QString ThemeKeys::punctuation = QStringLiteral("punctuation");
const QString ThemeKeys::preprocessor = QStringLiteral("preprocessor");
const QString ThemeKeys::annotation = QStringLiteral("annotation");
const QString ThemeKeys::decorator = QStringLiteral("decorator");
const QString ThemeKeys::builtin = QStringLiteral("builtin");
const QString ThemeKeys::regex = QStringLiteral("regex");
const QString ThemeKeys::escapeSequence = QStringLiteral("escapeSequence");
const QString ThemeKeys::tag = QStringLiteral("tag");
const QString ThemeKeys::attribute = QStringLiteral("attribute");

const QString ThemeKeys::diffAddedBackground = QStringLiteral("diffAddedBackground");
const QString ThemeKeys::diffRemovedBackground = QStringLiteral("diffRemovedBackground");
const QString ThemeKeys::editorGroupBorder = QStringLiteral("editorGroupBorder");
const QString ThemeKeys::editorGroupBackground = QStringLiteral("editorGroupBackground");

QStringList ThemeKeys::all() {
    static const QStringList keys = {
        windowBackground, windowForeground, text, secondaryText, disabledText,
        border, divider, accent, accentHover, accentPressed, focus, accentForeground,
        editorBackground, editorForeground, editorBorder, currentLine, selection,
        inactiveSelection, lineNumber, activeLineNumber, whitespace, indentGuide,
        indentGuideActive, foldMarker, foldMarkerHover,
        tabBackground, tabForeground, activeTabBackground, activeTabForeground,
        inactiveTabBackground, inactiveTabForeground, tabBorder, tabHover,
        tabCloseForeground, tabCloseHover, modifiedIndicator,
        sidebarBackground, sidebarForeground, sidebarHover, sidebarSelected,
        sidebarBorder, sectionHeader, activityBarBackground, activityBarForeground,
        activityBarActive,
        treeBackground, treeForeground, treeHover, treeSelected, treeModified,
        treeAdded, treeDeleted, treeRenamed,
        gitAdded, gitModified, gitDeleted, gitRenamed, gitUntracked, gitConflict,
        terminalBackground, terminalForeground, terminalCursor, terminalSelection,
        buttonBackground, buttonForeground, buttonHover, buttonPressed,
        inputBackground, inputForeground, inputBorder, inputFocus,
        menuBackground, menuForeground, menuHover, menuSelected,
        scrollbarBackground, scrollbarHandle, scrollbarHandleHover,
        tooltipBackground, tooltipForeground, statusBarBackground,
        statusBarForeground,
        error, warning, information, hint,
        comment, keyword, string, number, function, method, type, interface,
        variable, constant, property, parameter, operator_, punctuation,
        preprocessor, annotation, decorator, builtin, regex, escapeSequence,
        tag, attribute,
        diffAddedBackground, diffRemovedBackground,
    };
    return keys;
}

ThemeDefinition ThemeDefinition::merged(const QMap<QString, QColor> &overrides) const {
    ThemeDefinition out = *this;
    for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it)
        out.colors.insert(it.key(), it.value());
    return out;
}

ThemeDefinition ThemeDefinition::fromJson(const QByteArray &json, QString *error) {
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error)
            *error = QStringLiteral("invalid theme JSON: %1").arg(parseError.errorString());
        return {};
    }
    const QJsonObject root = doc.object();
    ThemeDefinition t;
    t.id = root.value(QStringLiteral("id")).toString();
    t.name = root.value(QStringLiteral("name")).toString();
    t.family = root.value(QStringLiteral("family")).toString();
    t.order = root.value(QStringLiteral("order")).toInt();
    const QString type = root.value(QStringLiteral("type")).toString();
    if (type == QStringLiteral("light")) t.type = ThemeType::Light;
    else if (type == QStringLiteral("hcDark")) t.type = ThemeType::HighContrastDark;
    else if (type == QStringLiteral("hcLight")) t.type = ThemeType::HighContrastLight;
    else t.type = ThemeType::Dark;

    const QJsonObject colors = root.value(QStringLiteral("colors")).toObject();
    for (auto it = colors.constBegin(); it != colors.constEnd(); ++it) {
        const QString value = it.value().toString();
        if (value.isEmpty()) continue;
        const QColor c(value);
        if (c.isValid()) t.colors.insert(it.key(), c);
    }
    const QJsonObject meta = root.value(QStringLiteral("meta")).toObject();
    for (auto it = meta.constBegin(); it != meta.constEnd(); ++it)
        t.meta.insert(it.key(), it.value().toString());

    if (t.id.isEmpty() && error) *error = QStringLiteral("theme has no id");
    if (t.name.isEmpty()) t.name = t.id;
    if (t.family.isEmpty()) t.family = QStringLiteral("Custom");
    return t;
}

QByteArray ThemeDefinition::toJson() const {
    QJsonObject out;
    QJsonObject colorObj;
    for (auto it = this->colors.constBegin(); it != this->colors.constEnd(); ++it)
        colorObj.insert(it.key(), it.value().name(QColor::HexRgb));
    const char *type = "dark";
    switch (this->type) {
    case ThemeType::Light: type = "light"; break;
    case ThemeType::HighContrastDark: type = "hcDark"; break;
    case ThemeType::HighContrastLight: type = "hcLight"; break;
    case ThemeType::Dark: break;
    }
    out.insert(QStringLiteral("id"), id);
    out.insert(QStringLiteral("name"), name);
    out.insert(QStringLiteral("family"), family);
    out.insert(QStringLiteral("type"), QString::fromLatin1(type));
    out.insert(QStringLiteral("order"), order);
    out.insert(QStringLiteral("colors"), colorObj);
    return QJsonDocument(out).toJson(QJsonDocument::Indented);
}
