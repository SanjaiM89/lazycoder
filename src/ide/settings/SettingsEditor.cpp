#include "ide/settings/SettingsEditor.h"
#include "ide/core/Settings.h"
#include "core/paths.h"
#include "core/theme.h"
#include "ide/ui/Icons.h"
#include "ide/ui/Theme.h"
#include "ide/ui/ThemeManager.h"
#include "ide/ui/ThemeRegistry.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <iterator>

namespace {

bool sameVariant(const QVariant &a, const QVariant &b)
{
    if (a.typeId() == QMetaType::Bool || b.typeId() == QMetaType::Bool)
        return a.toBool() == b.toBool();
    if (a.typeId() == QMetaType::Int || a.typeId() == QMetaType::LongLong
        || b.typeId() == QMetaType::Int || b.typeId() == QMetaType::LongLong)
        return a.toInt() == b.toInt();
    return a.toString() == b.toString();
}

} // namespace

SettingsEditor::SettingsEditor(AppSettings *settings, QWidget *parent)
    : QWidget(parent), m_settings(settings) {
    setObjectName(QStringLiteral("ideSettingsEditor"));
    setAttribute(Qt::WA_StyledBackground, true);
    buildCatalog();
    buildUi();
    selectCategory(QStringLiteral("commonlyUsed"));
}

QStringList SettingsEditor::categories() const
{
    return {QStringLiteral("commonlyUsed"), QStringLiteral("editor"), QStringLiteral("workbench"),
            QStringLiteral("window"), QStringLiteral("features"), QStringLiteral("application"),
            QStringLiteral("security"), QStringLiteral("extensions"), QStringLiteral("accounts")};
}

QString SettingsEditor::categoryDisplayName(const QString &key) const
{
    if (key == QStringLiteral("commonlyUsed")) return QStringLiteral("Commonly Used");
    if (key == QStringLiteral("editor")) return QStringLiteral("Text Editor");
    if (key == QStringLiteral("workbench")) return QStringLiteral("Workbench");
    if (key == QStringLiteral("window")) return QStringLiteral("Window");
    if (key == QStringLiteral("features")) return QStringLiteral("Features");
    if (key == QStringLiteral("application")) return QStringLiteral("Application");
    if (key == QStringLiteral("security")) return QStringLiteral("Security");
    if (key == QStringLiteral("extensions")) return QStringLiteral("Extensions");
    if (key == QStringLiteral("accounts")) return QStringLiteral("Accounts");
    return key;
}

QString SettingsEditor::categoryKeyForDisplay(const QString &display) const
{
    const QString lower = display.trimmed().toLower();
    for (const QString &key : categories()) {
        if (categoryDisplayName(key).toLower() == lower || key.toLower() == lower)
            return key;
    }
    if (lower == QStringLiteral("account") || lower == QStringLiteral("profile"))
        return QStringLiteral("accounts");
    if (lower == QStringLiteral("texteditor") || lower == QStringLiteral("text editor"))
        return QStringLiteral("editor");
    if (lower == QStringLiteral("common") || lower == QStringLiteral("commonly used"))
        return QStringLiteral("commonlyUsed");
    return QString();
}

void SettingsEditor::buildCatalog()
{
    auto genericGet = [](const QString &id, const QVariant &def) {
        return [id, def](AppSettings *s) { return s->setting(id, def); };
    };
    auto genericSet = [](const QString &id) {
        return [id](AppSettings *s, const QVariant &v) { s->setSetting(id, v); };
    };
    auto addDef = [this](SettingDef d) {
        if (d.id.isEmpty()) return;
        m_indexById.insert(d.id, m_defs.size());
        m_defs.append(std::move(d));
    };
    auto boolDef = [&](const QString &id, const QString &title, const QString &desc,
                       const QString &cat, const QString &sub, bool def, bool common = false,
                       const QStringList &tags = {}) {
        SettingDef d;
        d.id = id; d.title = title; d.description = desc; d.category = cat; d.subcategory = sub;
        d.type = SettingDef::Bool; d.defaultValue = def; d.common = common; d.tags = tags;
        d.getter = genericGet(id, def);
        d.setter = genericSet(id);
        return d;
    };
    auto intDef = [&](const QString &id, const QString &title, const QString &desc,
                      const QString &cat, const QString &sub, int def, int min, int max,
                      int step = 1, const QString &suffix = {}, bool common = false,
                      const QStringList &tags = {}) {
        SettingDef d;
        d.id = id; d.title = title; d.description = desc; d.category = cat; d.subcategory = sub;
        d.type = SettingDef::Int; d.defaultValue = def; d.min = min; d.max = max; d.step = step;
        d.suffix = suffix; d.common = common; d.tags = tags;
        d.getter = genericGet(id, def);
        d.setter = genericSet(id);
        return d;
    };
    auto strDef = [&](const QString &id, const QString &title, const QString &desc,
                      const QString &cat, const QString &sub, const QString &def,
                      bool common = false, const QStringList &tags = {}) {
        SettingDef d;
        d.id = id; d.title = title; d.description = desc; d.category = cat; d.subcategory = sub;
        d.type = SettingDef::String; d.defaultValue = def; d.common = common; d.tags = tags;
        d.getter = genericGet(id, def);
        d.setter = genericSet(id);
        return d;
    };
    auto enumDef = [&](const QString &id, const QString &title, const QString &desc,
                       const QString &cat, const QString &sub, const QStringList &options,
                       const QString &def, bool common = false, const QStringList &tags = {},
                       const QStringList &labels = {}) {
        SettingDef d;
        d.id = id; d.title = title; d.description = desc; d.category = cat; d.subcategory = sub;
        d.type = SettingDef::Enum; d.defaultValue = def; d.options = options; d.optionLabels = labels;
        d.common = common; d.tags = tags;
        d.getter = genericGet(id, def);
        d.setter = genericSet(id);
        return d;
    };

    const QString te = QStringLiteral("Text Editor");
    const QString wb = QStringLiteral("Workbench");
    const QString win = QStringLiteral("Window");
    const QString feat = QStringLiteral("Features");
    const QString app = QStringLiteral("Application");
    const QString sec = QStringLiteral("Security");
    const QString ext = QStringLiteral("Extensions");
    const QString acc = QStringLiteral("Accounts");

    // Text Editor > Font / Editor / Minimap.
    {
        SettingDef d = intDef(QStringLiteral("editor.fontSize"), QStringLiteral("Font Size"),
                              QStringLiteral("Controls the font size of the editor in points."),
                              te, QStringLiteral("Font"), 11, 8, 28, 1, QStringLiteral(" pt"), true,
                              {QStringLiteral("font"), QStringLiteral("text"), QStringLiteral("size")});
        d.getter = [](AppSettings *s) { return s->editorFontSize(); };
        d.setter = [](AppSettings *s, const QVariant &v) { s->setEditorFontSize(v.toInt()); };
        addDef(d);
    }
    addDef(strDef(QStringLiteral("editor.fontFamily"), QStringLiteral("Font Family"),
                  QStringLiteral("Controls the font family used in the editor."),
                  te, QStringLiteral("Font"), QStringLiteral("JetBrains Mono"), true,
                  {QStringLiteral("font"), QStringLiteral("mono"), QStringLiteral("typeface")}));
    addDef(enumDef(QStringLiteral("editor.fontWeight"), QStringLiteral("Font Weight"),
                   QStringLiteral("Controls the font weight of editor text."), te, QStringLiteral("Font"),
                   {QStringLiteral("normal"), QStringLiteral("medium"), QStringLiteral("bold")},
                   QStringLiteral("normal"), false, {QStringLiteral("font"), QStringLiteral("weight")}));
    addDef(boolDef(QStringLiteral("editor.fontLigatures"), QStringLiteral("Font Ligatures"),
                   QStringLiteral("Enables programming ligatures such as -> and <=."),
                   te, QStringLiteral("Font"), false, false, {QStringLiteral("font"), QStringLiteral("ligature")}));
    addDef(intDef(QStringLiteral("editor.letterSpacing"), QStringLiteral("Letter Spacing"),
                  QStringLiteral("Controls the letter spacing in pixels."), te, QStringLiteral("Font"),
                  0, -2, 6, 1, QStringLiteral(" px"), false, {QStringLiteral("font"), QStringLiteral("spacing")}));
    {
        SettingDef d = intDef(QStringLiteral("editor.tabSize"), QStringLiteral("Tab Size"),
                              QStringLiteral("The number of spaces a tab is equal to."), te,
                              QStringLiteral("Editor"), 4, 1, 8, 1, QStringLiteral(" spaces"), true,
                              {QStringLiteral("indent"), QStringLiteral("tab"), QStringLiteral("spaces")});
        d.getter = [](AppSettings *s) { return s->editorIndentSize(); };
        d.setter = [](AppSettings *s, const QVariant &v) { s->setEditorIndentSize(v.toInt()); };
        addDef(d);
    }
    addDef(boolDef(QStringLiteral("editor.insertSpaces"), QStringLiteral("Insert Spaces"),
                   QStringLiteral("Insert spaces when pressing Tab."),
                   te, QStringLiteral("Editor"), true, true, {QStringLiteral("indent"), QStringLiteral("tab")}));
    addDef(boolDef(QStringLiteral("editor.autoIndent"), QStringLiteral("Auto Indent"),
                   QStringLiteral("Automatically indent new lines based on language and brackets."),
                   te, QStringLiteral("Editor"), true));
    addDef(enumDef(QStringLiteral("editor.wordWrap"), QStringLiteral("Word Wrap"),
                   QStringLiteral("Controls how lines should wrap when they exceed the editor width."),
                   te, QStringLiteral("Editor"), {QStringLiteral("off"), QStringLiteral("on")},
                   QStringLiteral("off"), true, {QStringLiteral("wrap"), QStringLiteral("line")}));
    addDef(enumDef(QStringLiteral("editor.renderWhitespace"), QStringLiteral("Render Whitespace"),
                   QStringLiteral("Controls how whitespace characters are rendered in the editor."),
                   te, QStringLiteral("Editor"), {QStringLiteral("none"), QStringLiteral("boundary"), QStringLiteral("all")},
                   QStringLiteral("none"), false, {QStringLiteral("whitespace"), QStringLiteral("spaces")}));
    addDef(enumDef(QStringLiteral("editor.lineNumbers"), QStringLiteral("Line Numbers"),
                   QStringLiteral("Controls the display of line numbers."), te, QStringLiteral("Editor"),
                   {QStringLiteral("on"), QStringLiteral("off"), QStringLiteral("relative")},
                   QStringLiteral("on"), true, {QStringLiteral("gutter"), QStringLiteral("numbers")}));
    addDef(enumDef(QStringLiteral("editor.renderLineHighlight"), QStringLiteral("Highlight Active Line"),
                   QStringLiteral("Controls how the current line is highlighted."), te, QStringLiteral("Editor"),
                   {QStringLiteral("none"), QStringLiteral("gutter"), QStringLiteral("line"), QStringLiteral("all")},
                   QStringLiteral("line"), true, {QStringLiteral("current"), QStringLiteral("highlight")}));
    addDef(boolDef(QStringLiteral("editor.matchBrackets"), QStringLiteral("Highlight Matching Brackets"),
                   QStringLiteral("Highlight the matching bracket when the cursor is next to a bracket."),
                   te, QStringLiteral("Editor"), true, true, {QStringLiteral("bracket"), QStringLiteral("pair")}));
    addDef(boolDef(QStringLiteral("editor.autoClosingBrackets"), QStringLiteral("Auto Closing Brackets"),
                   QStringLiteral("Automatically close brackets and quotes as you type."), te,
                   QStringLiteral("Editor"), true, false, {QStringLiteral("bracket"), QStringLiteral("quote")}));
    addDef(boolDef(QStringLiteral("editor.minimap.enabled"), QStringLiteral("Minimap"),
                   QStringLiteral("Controls whether the editor shows a code minimap on the right edge."),
                   te, QStringLiteral("Minimap"), true, true, {QStringLiteral("overview"), QStringLiteral("map")}));
    addDef(boolDef(QStringLiteral("editor.guides.indentation"), QStringLiteral("Indentation Guides"),
                   QStringLiteral("Render vertical guides at each indentation level."), te,
                   QStringLiteral("Guides"), true));
    addDef(boolDef(QStringLiteral("editor.quickSuggestions"), QStringLiteral("Quick Suggestions"),
                   QStringLiteral("Show word and language suggestions while typing."), te,
                   QStringLiteral("Suggestions"), true, false, {QStringLiteral("autocomplete"), QStringLiteral("intellisense")}));
    addDef(boolDef(QStringLiteral("editor.smoothScrolling"), QStringLiteral("Smooth Scrolling"),
                   QStringLiteral("Animate scrolling when using the mouse wheel."), te,
                   QStringLiteral("Scrolling"), true));
    addDef(boolDef(QStringLiteral("editor.mouseWheelZoom"), QStringLiteral("Mouse Wheel Zoom"),
                   QStringLiteral("Zoom the editor font when holding Ctrl and using the mouse wheel."), te,
                   QStringLiteral("Scrolling"), false, false, {QStringLiteral("zoom"), QStringLiteral("wheel")}));
    addDef(boolDef(QStringLiteral("editor.find.seedSearchStringFromSelection"),
                   QStringLiteral("Seed Find from Selection"),
                   QStringLiteral("Seed the Find input with the editor's current selection."), te,
                   QStringLiteral("Find"), true, false, {QStringLiteral("find"), QStringLiteral("search"), QStringLiteral("selection")}));
    addDef(boolDef(QStringLiteral("editor.find.loop"), QStringLiteral("Find Loops"),
                   QStringLiteral("Wrap around when reaching the end or start of the document while searching."),
                   te, QStringLiteral("Find"), true, false,
                   {QStringLiteral("find"), QStringLiteral("search"), QStringLiteral("wrap")}));

    // Workbench.
    QStringList themeIds, themeNames;
    for (const ThemeDefinition &t : ThemeRegistry::instance().all()) {
        themeIds << t.id;
        themeNames << t.name;
    }
    {
        SettingDef d = enumDef(QStringLiteral("workbench.colorTheme"), QStringLiteral("Color Theme"),
                               QStringLiteral("Specifies the color theme used in the workbench."), acc,
                               QStringLiteral("Appearance"), themeIds, QStringLiteral("lazycoder-dark"), true,
                               {QStringLiteral("theme"), QStringLiteral("dark"), QStringLiteral("light")}, themeNames);
        d.getter = [](AppSettings *s) { return s->theme(); };
        d.setter = [](AppSettings *s, const QVariant &v) {
            const QString id = v.toString();
            if (id != QStringLiteral("lazycoder-dark") && id != QStringLiteral("lazycoder-light")
                && !ThemeRegistry::instance().byId(id).valid()) return;
            s->setTheme(id);
            applyTheme(id);
        };
        addDef(d);
    }
    addDef(enumDef(QStringLiteral("workbench.sideBar.location"), QStringLiteral("Side Bar Location"),
                   QStringLiteral("Controls the location of the primary side bar."), acc,
                   QStringLiteral("Appearance"), {QStringLiteral("left"), QStringLiteral("right")},
                   QStringLiteral("left"), true, {QStringLiteral("sidebar"), QStringLiteral("explorer")}));
    addDef(enumDef(QStringLiteral("workbench.activityBar.location"), QStringLiteral("Activity Bar Location"),
                   QStringLiteral("Controls the visibility of the activity bar."), acc,
                   QStringLiteral("Appearance"), {QStringLiteral("default"), QStringLiteral("hidden")},
                   QStringLiteral("default"), false, {QStringLiteral("rail"), QStringLiteral("icons")}));
    addDef(boolDef(QStringLiteral("workbench.statusBar.visible"), QStringLiteral("Status Bar Visible"),
                   QStringLiteral("Show or hide the bottom status bar."), acc,
                   QStringLiteral("Appearance"), true, true));
    addDef(enumDef(QStringLiteral("workbench.editor.showTabs"), QStringLiteral("Show Tabs"),
                   QStringLiteral("Controls whether editor tabs are shown."), wb,
                   QStringLiteral("Editors"), {QStringLiteral("multiple"), QStringLiteral("none")},
                   QStringLiteral("multiple"), false, {QStringLiteral("tabs"), QStringLiteral("editor")}));
    addDef(intDef(QStringLiteral("workbench.tree.indent"), QStringLiteral("Tree Indent"),
                  QStringLiteral("Controls the indentation of the explorer tree in pixels."), acc,
                  QStringLiteral("Appearance"), 12, 4, 32, 1, QStringLiteral(" px"), false,
                  {QStringLiteral("explorer"), QStringLiteral("tree")}));
    addDef(enumDef(QStringLiteral("workbench.startupEditor"), QStringLiteral("Startup Editor"),
                   QStringLiteral("Controls which editor is shown at startup when no files are restored."),
                   wb, QStringLiteral("Editors"), {QStringLiteral("welcomePage"), QStringLiteral("none")},
                   QStringLiteral("welcomePage"), false, {QStringLiteral("welcome"), QStringLiteral("startup")}));
    addDef(enumDef(QStringLiteral("workbench.reduceMotion"), QStringLiteral("Reduce Motion"),
                   QStringLiteral("Disable workbench animations when set to on."), acc,
                   QStringLiteral("Appearance"), {QStringLiteral("auto"), QStringLiteral("on"), QStringLiteral("off")},
                   QStringLiteral("auto"), false, {QStringLiteral("animation"), QStringLiteral("accessibility")}));
    addDef(boolDef(QStringLiteral("breadcrumbs.enabled"), QStringLiteral("Breadcrumbs"),
                   QStringLiteral("Enable breadcrumbs navigation above the editor."), wb,
                   QStringLiteral("Breadcrumbs"), true, true, {QStringLiteral("path"), QStringLiteral("navigation")}));

    // Window.
    addDef(enumDef(QStringLiteral("window.menuBarVisibility"), QStringLiteral("Menu Bar Visibility"),
                   QStringLiteral("Controls the visibility of the menu bar."), acc,
                   QStringLiteral("Appearance"), {QStringLiteral("visible"), QStringLiteral("hidden")},
                   QStringLiteral("visible"), false, {QStringLiteral("menu")}));
    addDef(enumDef(QStringLiteral("window.restoreWindows"), QStringLiteral("Restore Windows"),
                   QStringLiteral("Reopen the files and folder from the last session on startup."), win,
                   QStringLiteral("Session"), {QStringLiteral("all"), QStringLiteral("none")},
                   QStringLiteral("all"), false, {QStringLiteral("session"), QStringLiteral("restore")}));
    {
        SettingDef d = intDef(QStringLiteral("window.zoomLevel"), QStringLiteral("Zoom Level"),
                              QStringLiteral("Adjust the zoom level of the workbench UI."), acc,
                              QStringLiteral("Appearance"), 0, -3, 8, 1, QString(), true,
                              {QStringLiteral("zoom"), QStringLiteral("scale"), QStringLiteral("ui")});
        d.getter = [](AppSettings *s) { return s->uiFontDelta(); };
        d.setter = [](AppSettings *s, const QVariant &v) { s->setUiFontDelta(v.toInt()); };
        addDef(d);
    }

    // Features > Files / Explorer / Search / Terminal / Git.
    {
        SettingDef d = enumDef(QStringLiteral("files.autoSave"), QStringLiteral("Auto Save"),
                               QStringLiteral("Controls auto save of dirty editors."), feat,
                               QStringLiteral("Files"),
                               {QStringLiteral("off"), QStringLiteral("afterDelay"), QStringLiteral("onFocusChange"),
                                QStringLiteral("onWindowChange")},
                               QStringLiteral("off"), true, {QStringLiteral("save"), QStringLiteral("files")});
        d.getter = [](AppSettings *s) { return s->filesAutoSave(); };
        d.setter = [](AppSettings *s, const QVariant &v) { s->setFilesAutoSave(v.toString()); };
        addDef(d);
    }
    {
        SettingDef d = intDef(QStringLiteral("files.autoSaveDelay"), QStringLiteral("Auto Save Delay"),
                              QStringLiteral("Controls the delay in milliseconds after which a dirty editor is saved."),
                              feat, QStringLiteral("Files"), 1000, 100, 10000, 100, QStringLiteral(" ms"), false,
                              {QStringLiteral("save"), QStringLiteral("delay")});
        d.getter = [](AppSettings *s) { return s->filesAutoSaveDelay(); };
        d.setter = [](AppSettings *s, const QVariant &v) { s->setFilesAutoSaveDelay(v.toInt()); };
        addDef(d);
    }
    {
        SettingDef d = boolDef(QStringLiteral("files.autoSaveWorkspaceFilesOnly"), QStringLiteral("Auto Save Workspace Files Only"),
                               QStringLiteral("Only auto save files that are inside the open folder."), feat,
                               QStringLiteral("Files"), false);
        d.getter = [](AppSettings *s) { return s->filesAutoSaveWorkspaceFilesOnly(); };
        d.setter = [](AppSettings *s, const QVariant &v) { s->setFilesAutoSaveWorkspaceFilesOnly(v.toBool()); };
        addDef(d);
    }
    {
        SettingDef d = boolDef(QStringLiteral("files.autoSaveWhenNoErrors"), QStringLiteral("Auto Save When No Errors"),
                               QStringLiteral("Skip auto save when the file has errors."), feat,
                               QStringLiteral("Files"), false);
        d.getter = [](AppSettings *s) { return s->filesAutoSaveWhenNoErrors(); };
        d.setter = [](AppSettings *s, const QVariant &v) { s->setFilesAutoSaveWhenNoErrors(v.toBool()); };
        addDef(d);
    }
    addDef(boolDef(QStringLiteral("files.trimTrailingWhitespace"), QStringLiteral("Trim Trailing Whitespace"),
                   QStringLiteral("Trim trailing whitespace when saving a file."), feat,
                   QStringLiteral("Files"), false, false, {QStringLiteral("save"), QStringLiteral("whitespace")}));
    addDef(boolDef(QStringLiteral("files.insertFinalNewline"), QStringLiteral("Insert Final Newline"),
                   QStringLiteral("Insert a final newline at the end of the file when saving."), feat,
                   QStringLiteral("Files"), false, false, {QStringLiteral("save"), QStringLiteral("newline")}));
    addDef(boolDef(QStringLiteral("explorer.confirmDelete"), QStringLiteral("Confirm Delete"),
                   QStringLiteral("Ask for confirmation before deleting files or folders from the explorer."),
                   feat, QStringLiteral("Explorer"), true, false, {QStringLiteral("delete"), QStringLiteral("explorer")}));
    addDef(boolDef(QStringLiteral("search.smartCase"), QStringLiteral("Smart Case"),
                   QStringLiteral("Search case-insensitively unless the query contains uppercase characters."),
                   feat, QStringLiteral("Search"), true, false, {QStringLiteral("case"), QStringLiteral("find")}));
    addDef(boolDef(QStringLiteral("search.useIgnoreFiles"), QStringLiteral("Use Ignore Files"),
                   QStringLiteral("Respect .gitignore and ignore files when searching."), feat,
                   QStringLiteral("Search"), true, false, {QStringLiteral("ignore"), QStringLiteral("gitignore")}));
    addDef(intDef(QStringLiteral("terminal.integrated.fontSize"), QStringLiteral("Terminal Font Size"),
                  QStringLiteral("Controls the font size of the integrated terminal in points."), feat,
                  QStringLiteral("Terminal"), 10, 8, 28, 1, QStringLiteral(" pt"), true,
                  {QStringLiteral("terminal"), QStringLiteral("font")}));
    addDef(strDef(QStringLiteral("terminal.integrated.fontFamily"), QStringLiteral("Terminal Font Family"),
                  QStringLiteral("Controls the font family of the integrated terminal."), feat,
                  QStringLiteral("Terminal"), QStringLiteral("JetBrains Mono"), false,
                  {QStringLiteral("terminal"), QStringLiteral("font")}));
    addDef(intDef(QStringLiteral("terminal.integrated.scrollback"), QStringLiteral("Terminal Scrollback"),
                  QStringLiteral("Controls the maximum number of lines kept in the terminal scrollback buffer."),
                  feat, QStringLiteral("Terminal"), 12000, 1000, 100000, 1000, QStringLiteral(" lines"), false,
                  {QStringLiteral("terminal"), QStringLiteral("history")}));
    addDef(boolDef(QStringLiteral("git.enabled"), QStringLiteral("Git Enabled"),
                   QStringLiteral("Enable Git source control features and decorations."), feat,
                   QStringLiteral("Git"), true, true, {QStringLiteral("scm"), QStringLiteral("source control")}));
    addDef(boolDef(QStringLiteral("git.autorefresh"), QStringLiteral("Git Auto Refresh"),
                   QStringLiteral("Automatically refresh the source control view when files change."),
                   feat, QStringLiteral("Git"), true, false, {QStringLiteral("scm"), QStringLiteral("refresh")}));

    // Application.
    addDef(enumDef(QStringLiteral("telemetry.telemetryLevel"), QStringLiteral("Telemetry Level"),
                   QStringLiteral("Controls the level of telemetry sent by the application. LazyCoder keeps this local."),
                   app, QStringLiteral("Telemetry"),
                   {QStringLiteral("off"), QStringLiteral("crash"), QStringLiteral("error"), QStringLiteral("all")},
                   QStringLiteral("off"), false, {QStringLiteral("privacy"), QStringLiteral("usage")}));

    // Security.
    addDef(boolDef(QStringLiteral("security.workspace.trust.enabled"), QStringLiteral("Workspace Trust"),
                   QStringLiteral("Require explicit trust before enabling workspace features."), sec,
                   QStringLiteral("Workspace Trust"), true, false,
                   {QStringLiteral("trust"), QStringLiteral("security"), QStringLiteral("workspace")}));

    // Extensions.
    addDef(boolDef(QStringLiteral("extensions.ignoreRecommendations"), QStringLiteral("Ignore Recommendations"),
                   QStringLiteral("Do not show extension recommendations for files in this workspace."),
                   ext, QStringLiteral("Recommendations"), false, false,
                   {QStringLiteral("extensions"), QStringLiteral("suggestions")}));
}

void SettingsEditor::buildUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    buildHeader();
    root->addWidget(findChild<QWidget *>(QStringLiteral("settingsHeader")));

    auto *body = new QWidget(this);
    body->setObjectName(QStringLiteral("settingsBody"));
    auto *bodyLayout = new QHBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);
    root->addWidget(body, 1);

    m_categories = new QListWidget(body);
    m_categories->setObjectName(QStringLiteral("settingsCategoryList"));
    m_categories->setFixedWidth(180);
    m_categories->setFrameShape(QFrame::NoFrame);
    m_categories->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    struct Cat { const char *key; const char *label; const char *icon; };
    const Cat cats[] = {
        {"commonlyUsed", "Commonly Used", "star-filled"},
        {"editor", "Text Editor", "code"},
        {"workbench", "Workbench", "panel-left"},
        {"window", "Window", "monitor"},
        {"features", "Features", "plug"},
        {"application", "Application", "cpu"},
        {"security", "Security", "shield"},
        {"extensions", "Extensions", "grid"},
        {"accounts", "Accounts", "user"},
    };
    for (const Cat &cat : cats) {
        auto *item = new QListWidgetItem(iconFor(QString::fromLatin1(cat.icon)),
                                         QString::fromLatin1(cat.label), m_categories);
        item->setData(Qt::UserRole, QString::fromLatin1(cat.key));
        item->setSizeHint(QSize(0, 34));
    }
    bodyLayout->addWidget(m_categories);
    connect(m_categories, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0) return;
        const QString key = m_categories->item(row)->data(Qt::UserRole).toString();
        if (m_search && !m_search->text().trimmed().isEmpty()) {
            m_search->clear();
        }
        m_category = key;
        rebuildContent();
    });

    m_rightStack = new QStackedWidget(body);
    m_rightStack->setObjectName(QStringLiteral("settingsRightStack"));
    bodyLayout->addWidget(m_rightStack, 1);

    m_scroll = new QScrollArea(m_rightStack);
    m_scroll->setObjectName(QStringLiteral("settingsScroll"));
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_content = new QWidget(m_scroll);
    m_content->setObjectName(QStringLiteral("settingsContent"));
    m_contentLayout = new QVBoxLayout(m_content);
    m_contentLayout->setContentsMargins(20, 14, 20, 24);
    m_contentLayout->setSpacing(0);
    m_scroll->setWidget(m_content);
    m_rightStack->addWidget(m_scroll);

    m_jsonPage = new QWidget(m_rightStack);
    m_jsonPage->setObjectName(QStringLiteral("settingsJsonPage"));
    auto *jl = new QVBoxLayout(m_jsonPage);
    jl->setContentsMargins(20, 16, 20, 20);
    jl->setSpacing(8);
    auto *jhead = new QHBoxLayout();
    auto *jtitle = new QLabel(QStringLiteral("Settings (JSON)"), m_jsonPage);
    jtitle->setObjectName(QStringLiteral("settingsGroupHeader"));
    jhead->addWidget(jtitle);
    jhead->addStretch(1);
    auto *jback = new QPushButton(QStringLiteral("Back to Settings"), m_jsonPage);
    jback->setObjectName(QStringLiteral("settingsJsonBackButton"));
    connect(jback, &QPushButton::clicked, this, [this] { showJsonView(false); });
    jhead->addWidget(jback);
    auto *japply = new QPushButton(QStringLiteral("Apply JSON"), m_jsonPage);
    japply->setObjectName(QStringLiteral("settingsJsonApplyButton"));
    connect(japply, &QPushButton::clicked, this, [this] {
        QString error;
        if (!applyJsonText(m_jsonEdit->toPlainText(), &error)) {
            if (m_jsonStatus) m_jsonStatus->setText(error.isEmpty() ? QStringLiteral("Invalid JSON") : error);
        } else if (m_jsonStatus) {
            m_jsonStatus->setText(QStringLiteral("Settings applied"));
        }
    });
    jhead->addWidget(japply);
    jl->addLayout(jhead);
    m_jsonEdit = new QPlainTextEdit(m_jsonPage);
    m_jsonEdit->setObjectName(QStringLiteral("settingsJsonEditor"));
    m_jsonEdit->setLineWrapMode(QPlainTextEdit::NoWrap);
    QFont jf = lazycoder::codeFont(11);
    jf.setPointSize(11);
    m_jsonEdit->setFont(jf);
    jl->addWidget(m_jsonEdit, 1);
    m_jsonStatus = new QLabel(m_jsonPage);
    m_jsonStatus->setObjectName(QStringLiteral("settingsJsonStatus"));
    jl->addWidget(m_jsonStatus);
    m_rightStack->addWidget(m_jsonPage);
    m_rightStack->setCurrentIndex(0);

    auto *findShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+F")), this);
    findShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(findShortcut, &QShortcut::activated, this, &SettingsEditor::focusSearch);
}

void SettingsEditor::buildHeader()
{
    auto *header = new QWidget(this);
    header->setObjectName(QStringLiteral("settingsHeader"));
    auto *hl = new QHBoxLayout(header);
    hl->setContentsMargins(18, 10, 12, 10);
    hl->setSpacing(8);

    m_search = new QLineEdit(header);
    m_search->setObjectName(QStringLiteral("settingsSearch"));
    m_search->setPlaceholderText(QStringLiteral("Search settings"));
    m_search->setClearButtonEnabled(true);
    m_search->addAction(iconFor(QStringLiteral("search")), QLineEdit::LeadingPosition);
    m_search->setMinimumWidth(240);
    hl->addWidget(m_search, 1);
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString &) { rebuildContent(); });

    auto *scope = new QLabel(QStringLiteral("User"), header);
    scope->setObjectName(QStringLiteral("settingsScopeLabel"));
    scope->setToolTip(QStringLiteral("User settings apply to every workspace"));
    hl->addWidget(scope);

    m_keyButton = new QToolButton(header);
    m_keyButton->setObjectName(QStringLiteral("settingsHeaderButton"));
    m_keyButton->setIcon(iconFor(QStringLiteral("key")));
    m_keyButton->setIconSize(QSize(16, 16));
    m_keyButton->setToolTip(QStringLiteral("Keyboard Shortcuts"));
    m_keyButton->setFixedSize(28, 28);
    connect(m_keyButton, &QToolButton::clicked, this, &SettingsEditor::openKeybindingsRequested);
    hl->addWidget(m_keyButton);

    m_jsonButton = new QToolButton(header);
    m_jsonButton->setObjectName(QStringLiteral("settingsHeaderButton"));
    m_jsonButton->setIcon(iconFor(QStringLiteral("code")));
    m_jsonButton->setIconSize(QSize(16, 16));
    m_jsonButton->setCheckable(true);
    m_jsonButton->setToolTip(QStringLiteral("Open Settings (JSON)"));
    m_jsonButton->setFixedSize(28, 28);
    connect(m_jsonButton, &QToolButton::toggled, this, &SettingsEditor::showJsonView);
    hl->addWidget(m_jsonButton);
}

void SettingsEditor::clearLayout(QLayout *layout)
{
    while (QLayoutItem *item = layout->takeAt(0)) {
        if (QWidget *w = item->widget()) delete w;
        if (QLayout *child = item->layout()) clearLayout(child);
        delete item;
    }
}

int SettingsEditor::indexForId(const QString &id) const
{
    return m_indexById.value(id, -1);
}

QStringList SettingsEditor::settingIds() const
{
    QStringList out;
    for (const SettingDef &d : m_defs) out.append(d.id);
    return out;
}

QVariant SettingsEditor::value(const QString &id) const
{
    const int idx = indexForId(id);
    if (idx < 0 || !m_defs[idx].getter) return {};
    return m_defs[idx].getter(m_settings);
}

bool SettingsEditor::setValue(const QString &id, const QVariant &value)
{
    const int idx = indexForId(id);
    if (idx < 0) return false;
    const SettingDef &def = m_defs[idx];
    if (def.type == SettingDef::Enum && !def.options.contains(value.toString())) return false;
    if (def.setter) def.setter(m_settings, value);
    const QVariant stored = def.getter ? def.getter(m_settings) : value;
    const auto rowIt = m_rows.constFind(id);
    if (rowIt != m_rows.constEnd() && rowIt->control) {
        QSignalBlocker blocker(rowIt->control);
        if (auto *cb = qobject_cast<QCheckBox *>(rowIt->control)) cb->setChecked(stored.toBool());
        else if (auto *sb = qobject_cast<QSpinBox *>(rowIt->control)) sb->setValue(stored.toInt());
        else if (auto *le = qobject_cast<QLineEdit *>(rowIt->control)) le->setText(stored.toString());
        else if (auto *combo = qobject_cast<QComboBox *>(rowIt->control)) {
            const int pos = combo->findData(stored.toString());
            combo->setCurrentIndex(pos >= 0 ? pos : combo->findText(stored.toString()));
        }
    }
    refreshRowModified(id);
    emit settingChanged(id, stored);
    return true;
}

bool SettingsEditor::resetValue(const QString &id)
{
    const int idx = indexForId(id);
    if (idx < 0) return false;
    return setValue(id, m_defs[idx].defaultValue);
}

QString SettingsEditor::currentCategory() const
{
    return m_category;
}

QString SettingsEditor::searchText() const
{
    return m_search ? m_search->text() : QString();
}

void SettingsEditor::setSearchText(const QString &text)
{
    if (m_search) m_search->setText(text);
}

void SettingsEditor::focusSearch()
{
    if (m_rightStack) m_rightStack->setCurrentIndex(0);
    if (m_jsonButton) {
        QSignalBlocker b(m_jsonButton);
        m_jsonButton->setChecked(false);
    }
    if (m_search) {
        m_search->setFocus(Qt::OtherFocusReason);
        m_search->selectAll();
    }
}

void SettingsEditor::selectCategory(const QString &category)
{
    const QString key = categoryKeyForDisplay(category);
    const QString chosen = key.isEmpty() ? QStringLiteral("commonlyUsed") : key;
    if (m_search && !m_search->text().isEmpty()) {
        QSignalBlocker blocker(m_search);
        m_search->clear();
    }
    if (m_categories) {
        for (int i = 0; i < m_categories->count(); ++i) {
            if (m_categories->item(i)->data(Qt::UserRole).toString() == chosen) {
                QSignalBlocker blocker(m_categories);
                m_categories->setCurrentRow(i);
                break;
            }
        }
    }
    m_category = chosen;
    rebuildContent();
}

QVector<int> SettingsEditor::filteredIndices() const
{
    QVector<int> out;
    const QString query = m_search ? m_search->text().trimmed().toLower() : QString();
    if (!query.isEmpty()) {
        const QStringList tokens = query.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        for (int i = 0; i < m_defs.size(); ++i) {
            const SettingDef &d = m_defs[i];
            const QString hay = (d.id + QLatin1Char(' ') + d.title + QLatin1Char(' ') + d.description
                                 + QLatin1Char(' ') + d.category + QLatin1Char(' ') + d.subcategory
                                 + QLatin1Char(' ') + d.tags.join(QLatin1Char(' '))).toLower();
            bool all = true;
            for (const QString &token : tokens) {
                if (!hay.contains(token)) { all = false; break; }
            }
            if (all) out.append(i);
        }
        return out;
    }
    if (m_category == QStringLiteral("commonlyUsed")) {
        for (int i = 0; i < m_defs.size(); ++i)
            if (m_defs[i].common) out.append(i);
        return out;
    }
    if (m_category == QStringLiteral("accounts")) return out;
    const QString display = categoryDisplayName(m_category);
    for (int i = 0; i < m_defs.size(); ++i)
        if (m_defs[i].category == display) out.append(i);
    return out;
}

void SettingsEditor::rebuildContent()
{
    if (!m_contentLayout) return;
    clearLayout(m_contentLayout);
    m_rows.clear();
    m_accountPage = nullptr;
    m_accountAvatar = nullptr;
    m_accountNameLabel = nullptr;
    m_accountDetailLabel = nullptr;
    m_accountActionButton = nullptr;
    m_accountSignOutButton = nullptr;
    m_accountStatus = nullptr;
    m_syncStatus = nullptr;
    m_trustStatus = nullptr;
    m_trustButton = nullptr;

    const QString query = m_search ? m_search->text().trimmed() : QString();
    if (query.isEmpty() && m_category == QStringLiteral("accounts")) {
        buildAccountPage();
        return;
    }

    const QVector<int> indices = filteredIndices();
    if (!query.isEmpty()) {
        auto *summary = new QLabel(QStringLiteral("%1 settings found for \"%2\"")
                                       .arg(indices.size()).arg(query), m_content);
        summary->setObjectName(QStringLiteral("settingsSearchSummary"));
        summary->setWordWrap(true);
        m_contentLayout->addWidget(summary);
    }
    if (indices.isEmpty()) {
        auto *empty = new QLabel(QStringLiteral("No settings found. Try a different search."), m_content);
        empty->setObjectName(QStringLiteral("settingsEmptyState"));
        empty->setWordWrap(true);
        m_contentLayout->addWidget(empty);
        m_contentLayout->addStretch(1);
        return;
    }

    QStringList categoryOrder;
    QHash<QString, QVector<int>> byCategory;
    for (int idx : indices) {
        const QString &category = m_defs[idx].category;
        if (!byCategory.contains(category)) categoryOrder.append(category);
        byCategory[category].append(idx);
    }
    for (const QString &category : categoryOrder) {
        auto *group = new QLabel(category, m_content);
        group->setObjectName(QStringLiteral("settingsGroupHeader"));
        m_contentLayout->addWidget(group);
        const QVector<int> catIndices = byCategory.value(category);
        if (query.isEmpty()) {
            QStringList subOrder;
            QHash<QString, QVector<int>> bySub;
            for (int idx : catIndices) {
                const QString &sub = m_defs[idx].subcategory;
                if (!bySub.contains(sub)) subOrder.append(sub);
                bySub[sub].append(idx);
            }
            for (const QString &subName : subOrder) {
                if (!subName.isEmpty()) {
                    auto *sub = new QLabel(subName, m_content);
                    sub->setObjectName(QStringLiteral("settingsSubHeader"));
                    m_contentLayout->addWidget(sub);
                }
                for (int idx : bySub.value(subName)) m_contentLayout->addWidget(buildRow(idx));
            }
        } else {
            for (int idx : catIndices) m_contentLayout->addWidget(buildRow(idx));
        }
    }
    m_contentLayout->addStretch(1);
    if (m_scroll) m_scroll->verticalScrollBar()->setValue(0);
}

QWidget *SettingsEditor::buildRow(int index)
{
    const SettingDef &def = m_defs[index];
    const QVariant current = def.getter ? def.getter(m_settings) : def.defaultValue;
    const bool modified = !sameVariant(current, def.defaultValue);

    auto *row = new QWidget(m_content);
    row->setObjectName(QStringLiteral("setting_") + def.id);
    row->setProperty("settingRow", true);
    row->setProperty("settingId", def.id);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 10, 0, 10);
    layout->setSpacing(12);

    auto *left = new QVBoxLayout();
    left->setContentsMargins(0, 0, 0, 0);
    left->setSpacing(3);
    auto *titleRow = new QHBoxLayout();
    titleRow->setContentsMargins(0, 0, 0, 0);
    titleRow->setSpacing(6);
    auto *dot = new QLabel(QStringLiteral("●"), row);
    dot->setObjectName(QStringLiteral("settingModifiedDot"));
    dot->setFixedWidth(10);
    dot->setVisible(modified);
    titleRow->addWidget(dot);
    auto *title = new QLabel(def.title, row);
    title->setObjectName(QStringLiteral("settingTitle"));
    title->setWordWrap(true);
    titleRow->addWidget(title, 1);
    left->addLayout(titleRow);

    auto *desc = new QLabel(def.description, row);
    desc->setObjectName(QStringLiteral("settingDescription"));
    desc->setWordWrap(true);
    left->addWidget(desc);
    auto *idLabel = new QLabel(def.id, row);
    idLabel->setObjectName(QStringLiteral("settingIdLabel"));
    left->addWidget(idLabel);
    layout->addLayout(left, 1);

    QWidget *control = nullptr;
    switch (def.type) {
    case SettingDef::Bool: {
        auto *cb = new QCheckBox(row);
        cb->setChecked(current.toBool());
        cb->setFixedWidth(90);
        connect(cb, &QCheckBox::toggled, this, [this, index](bool on) { commitValue(index, on); });
        control = cb;
        break;
    }
    case SettingDef::Int: {
        auto *sb = new QSpinBox(row);
        sb->setRange(def.min, def.max);
        sb->setSingleStep(def.step);
        sb->setSuffix(def.suffix);
        sb->setValue(current.toInt());
        sb->setFixedWidth(150);
        connect(sb, QOverload<int>::of(&QSpinBox::valueChanged), this,
                [this, index](int v) { commitValue(index, v); });
        control = sb;
        break;
    }
    case SettingDef::String: {
        auto *le = new QLineEdit(row);
        le->setText(current.toString());
        le->setFixedWidth(150);
        connect(le, &QLineEdit::textChanged, this, [this, index](const QString &text) {
            commitValue(index, text);
        });
        control = le;
        break;
    }
    case SettingDef::Enum: {
        auto *combo = new QComboBox(row);
        const QStringList labels = def.optionLabels.size() == def.options.size() ? def.optionLabels : def.options;
        for (int i = 0; i < def.options.size(); ++i)
            combo->addItem(i < labels.size() ? labels.at(i) : def.options.at(i), def.options.at(i));
        int pos = combo->findData(current.toString());
        if (pos < 0) pos = combo->findText(current.toString());
        if (pos >= 0) combo->setCurrentIndex(pos);
        combo->setFixedWidth(150);
        connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, index, combo](int) {
            commitValue(index, combo->currentData().toString());
        });
        control = combo;
        break;
    }
    }
    control->setObjectName(QStringLiteral("settingControl_") + def.id);
    layout->addWidget(control, 0, Qt::AlignTop);

    auto *reset = new QToolButton(row);
    reset->setObjectName(QStringLiteral("settingResetButton"));
    reset->setIcon(iconFor(QStringLiteral("rotate-ccw")));
    reset->setIconSize(QSize(14, 14));
    reset->setFixedSize(26, 26);
    reset->setToolTip(QStringLiteral("Reset Setting"));
    reset->setVisible(modified);
    connect(reset, &QToolButton::clicked, this, [this, id = def.id] { resetValue(id); });
    layout->addWidget(reset, 0, Qt::AlignTop);

    RowRefs refs;
    refs.id = def.id;
    refs.control = control;
    refs.dot = dot;
    refs.reset = reset;
    m_rows.insert(def.id, refs);
    return row;
}

void SettingsEditor::commitValue(int index, const QVariant &value)
{
    if (index < 0 || index >= m_defs.size()) return;
    const SettingDef &def = m_defs[index];
    if (def.type == SettingDef::Enum && !def.options.contains(value.toString())) return;
    if (def.setter) def.setter(m_settings, value);
    const QVariant stored = def.getter ? def.getter(m_settings) : value;
    refreshRowModified(def.id);
    emit settingChanged(def.id, stored);
}

void SettingsEditor::refreshRowModified(const QString &id)
{
    const int idx = indexForId(id);
    if (idx < 0) return;
    const SettingDef &def = m_defs[idx];
    const QVariant current = def.getter ? def.getter(m_settings) : def.defaultValue;
    const bool modified = !sameVariant(current, def.defaultValue);
    const auto it = m_rows.constFind(id);
    if (it == m_rows.constEnd()) return;
    if (it->dot) it->dot->setVisible(modified);
    if (it->reset) it->reset->setVisible(modified);
}

void SettingsEditor::buildAccountPage()
{
    auto *page = new QWidget(m_content);
    page->setObjectName(QStringLiteral("settingsAccountPage"));
    auto *pl = new QVBoxLayout(page);
    pl->setContentsMargins(0, 0, 0, 0);
    pl->setSpacing(12);
    m_accountPage = page;

    auto *title = new QLabel(QStringLiteral("Accounts"), page);
    title->setObjectName(QStringLiteral("settingsGroupHeader"));
    pl->addWidget(title);
    auto *sub = new QLabel(QStringLiteral("Manage your LazyCoder account, settings sync, and workspace trust."), page);
    sub->setObjectName(QStringLiteral("settingsDescription"));
    sub->setWordWrap(true);
    pl->addWidget(sub);

    auto *card = new QFrame(page);
    card->setObjectName(QStringLiteral("settingsAccountCard"));
    auto *cl = new QVBoxLayout(card);
    cl->setContentsMargins(16, 16, 16, 16);
    cl->setSpacing(12);
    auto *cardTop = new QHBoxLayout();
    cardTop->setSpacing(14);
    m_accountAvatar = new QLabel(card);
    m_accountAvatar->setObjectName(QStringLiteral("settingsAccountAvatar"));
    m_accountAvatar->setFixedSize(44, 44);
    m_accountAvatar->setAlignment(Qt::AlignCenter);
    cardTop->addWidget(m_accountAvatar);
    auto *names = new QVBoxLayout();
    names->setContentsMargins(0, 0, 0, 0);
    names->setSpacing(2);
    m_accountNameLabel = new QLabel(card);
    m_accountNameLabel->setObjectName(QStringLiteral("settingsAccountName"));
    m_accountDetailLabel = new QLabel(card);
    m_accountDetailLabel->setObjectName(QStringLiteral("settingsAccountDetail"));
    m_accountDetailLabel->setWordWrap(true);
    m_accountDetailLabel->setMinimumWidth(0);
    names->addWidget(m_accountNameLabel);
    names->addWidget(m_accountDetailLabel);
    cardTop->addLayout(names, 1);
    cl->addLayout(cardTop);
    auto *cardActions = new QHBoxLayout();
    cardActions->setSpacing(8);
    m_accountActionButton = new QPushButton(card);
    m_accountActionButton->setObjectName(QStringLiteral("settingsAccountActionButton"));
    connect(m_accountActionButton, &QPushButton::clicked, this, &SettingsEditor::signInRequested);
    cardActions->addWidget(m_accountActionButton);
    m_accountSignOutButton = new QPushButton(QStringLiteral("Sign Out"), card);
    m_accountSignOutButton->setObjectName(QStringLiteral("settingsAccountSignOutButton"));
    connect(m_accountSignOutButton, &QPushButton::clicked, this, &SettingsEditor::signOutRequested);
    cardActions->addWidget(m_accountSignOutButton);
    cardActions->addStretch(1);
    cl->addLayout(cardActions);
    pl->addWidget(card);

    auto *syncSection = new QLabel(QStringLiteral("Settings Sync"), page);
    syncSection->setObjectName(QStringLiteral("settingsSubHeader"));
    pl->addWidget(syncSection);
    auto *syncRow = new QWidget(page);
    syncRow->setProperty("settingRow", true);
    auto *sl = new QHBoxLayout(syncRow);
    sl->setContentsMargins(0, 10, 0, 10);
    auto *syncLeft = new QVBoxLayout();
    syncLeft->setSpacing(3);
    auto *syncTitle = new QLabel(QStringLiteral("Turn on Settings Sync"), syncRow);
    syncTitle->setObjectName(QStringLiteral("settingTitle"));
    syncLeft->addWidget(syncTitle);
    auto *syncDesc = new QLabel(QStringLiteral("Save a local snapshot of your settings that can be restored on another device."), syncRow);
    syncDesc->setObjectName(QStringLiteral("settingDescription"));
    syncDesc->setWordWrap(true);
    syncLeft->addWidget(syncDesc);
    m_syncStatus = new QLabel(syncRow);
    m_syncStatus->setObjectName(QStringLiteral("settingsSyncStatus"));
    syncLeft->addWidget(m_syncStatus);
    sl->addLayout(syncLeft, 1);
    auto *syncCheck = new QCheckBox(syncRow);
    syncCheck->setObjectName(QStringLiteral("settingsSyncToggle"));
    syncCheck->setChecked(m_settings->setting(QStringLiteral("settings.sync.enabled"), false).toBool());
    syncCheck->setFixedWidth(200);
    connect(syncCheck, &QCheckBox::toggled, this, [this](bool on) {
        m_settings->setSetting(QStringLiteral("settings.sync.enabled"), on);
        emit settingChanged(QStringLiteral("settings.sync.enabled"), on);
        if (m_syncStatus)
            m_syncStatus->setText(on ? QStringLiteral("Settings Sync is on")
                                     : QStringLiteral("Settings Sync is off"));
    });
    sl->addWidget(syncCheck, 0, Qt::AlignTop);
    pl->addWidget(syncRow);
    auto *syncActions = new QHBoxLayout();
    auto *syncNow = new QPushButton(QStringLiteral("Sync Now"), page);
    syncNow->setObjectName(QStringLiteral("settingsSyncNowButton"));
    connect(syncNow, &QPushButton::clicked, this, &SettingsEditor::syncNow);
    syncActions->addWidget(syncNow);
    syncActions->addStretch(1);
    pl->addLayout(syncActions);

    auto *trustSection = new QLabel(QStringLiteral("Workspace Trust"), page);
    trustSection->setObjectName(QStringLiteral("settingsSubHeader"));
    pl->addWidget(trustSection);
    auto *trustRow = new QWidget(page);
    trustRow->setProperty("settingRow", true);
    auto *tl = new QHBoxLayout(trustRow);
    tl->setContentsMargins(0, 10, 0, 10);
    auto *trustLeft = new QVBoxLayout();
    trustLeft->setSpacing(3);
    auto *trustTitle = new QLabel(QStringLiteral("Trusted Workspace"), trustRow);
    trustTitle->setObjectName(QStringLiteral("settingTitle"));
    trustLeft->addWidget(trustTitle);
    m_trustStatus = new QLabel(trustRow);
    m_trustStatus->setObjectName(QStringLiteral("settingDescription"));
    m_trustStatus->setWordWrap(true);
    m_trustStatus->setMinimumWidth(0);
    trustLeft->addWidget(m_trustStatus);
    tl->addLayout(trustLeft, 1);
    m_trustButton = new QPushButton(trustRow);
    m_trustButton->setObjectName(QStringLiteral("settingsTrustButton"));
    connect(m_trustButton, &QPushButton::clicked, this, [this] {
        if (m_workspaceRoot.isEmpty()) return;
        const bool trusted = !m_settings->isTrusted(m_workspaceRoot);
        m_settings->setTrusted(m_workspaceRoot, trusted);
        emit workspaceTrustChanged(m_workspaceRoot, trusted);
        updateAccountUi();
    });
    tl->addWidget(m_trustButton, 0, Qt::AlignTop);
    pl->addWidget(trustRow);

    auto *more = new QLabel(QStringLiteral("Related"), page);
    more->setObjectName(QStringLiteral("settingsSubHeader"));
    pl->addWidget(more);
    auto *moreRow = new QVBoxLayout();
    moreRow->setSpacing(8);
    auto *agent = new QPushButton(QStringLiteral("Agent Panel Settings"), page);
    agent->setObjectName(QStringLiteral("settingsOpenAgentButton"));
    agent->setToolTip(QStringLiteral("Open the separate agent panel settings (models, permissions, appearance)"));
    connect(agent, &QPushButton::clicked, this, &SettingsEditor::agentSettingsRequested);
    moreRow->addWidget(agent, 0, Qt::AlignLeft);
    auto *keys = new QPushButton(QStringLiteral("Keyboard Shortcuts"), page);
    keys->setObjectName(QStringLiteral("settingsOpenKeybindingsButton"));
    connect(keys, &QPushButton::clicked, this, &SettingsEditor::openKeybindingsRequested);
    moreRow->addWidget(keys, 0, Qt::AlignLeft);
    auto *json = new QPushButton(QStringLiteral("Open Settings (JSON)"), page);
    json->setObjectName(QStringLiteral("settingsOpenJsonButton"));
    connect(json, &QPushButton::clicked, this, [this] {
        if (m_jsonButton) m_jsonButton->setChecked(true);
        showJsonView(true);
    });
    moreRow->addWidget(json, 0, Qt::AlignLeft);
    pl->addLayout(moreRow);

    QVector<int> appearanceIndices;
    for (int i = 0; i < m_defs.size(); ++i)
        if (m_defs.at(i).category == QStringLiteral("Accounts")) appearanceIndices.append(i);
    if (!appearanceIndices.isEmpty()) {
        auto *appearanceHeader = new QLabel(QStringLiteral("Appearance"), page);
        appearanceHeader->setObjectName(QStringLiteral("settingsSubHeader"));
        pl->addWidget(appearanceHeader);
        for (int idx : appearanceIndices) pl->addWidget(buildRow(idx));
    }
    pl->addStretch(1);

    m_contentLayout->addWidget(page);
    updateAccountUi();
}

void SettingsEditor::updateAccountUi()
{
    if (!m_accountPage) return;
    const QString display = m_accountSignedIn
        ? (m_accountName.trimmed().isEmpty() ? QStringLiteral("LazyCoder Account") : m_accountName.trimmed())
        : QStringLiteral("Not signed in");
    if (m_accountAvatar) {
        const QString initial = m_accountSignedIn && !display.isEmpty()
            ? display.left(1).toUpper() : QStringLiteral("?");
        m_accountAvatar->setText(initial);
    }
    if (m_accountNameLabel) m_accountNameLabel->setText(display);
    if (m_accountDetailLabel) {
        m_accountDetailLabel->setText(m_accountSignedIn
            ? (m_accountDetail.trimmed().isEmpty() ? QStringLiteral("Signed in to LazyCoder") : m_accountDetail.trimmed())
            : QStringLiteral("Sign in with your LazyCoder account to sync settings and extensions."));
    }
    if (m_accountActionButton) {
        m_accountActionButton->setText(m_accountSignedIn ? QStringLiteral("Manage Account") : QStringLiteral("Sign in"));
    }
    if (m_accountSignOutButton) m_accountSignOutButton->setVisible(m_accountSignedIn);
    if (m_syncStatus) {
        const bool sync = m_settings->setting(QStringLiteral("settings.sync.enabled"), false).toBool();
        const QString last = m_settings->setting(QStringLiteral("settings.sync.lastSync"), QString()).toString();
        m_syncStatus->setText(sync
            ? (last.isEmpty() ? QStringLiteral("Settings Sync is on") : QStringLiteral("Last synced %1").arg(last))
            : QStringLiteral("Settings Sync is off"));
    }
    if (m_trustStatus) {
        if (m_workspaceRoot.isEmpty()) {
            m_trustStatus->setText(QStringLiteral("Open a folder to manage workspace trust."));
            m_trustStatus->setToolTip(QString());
        } else {
            const bool trusted = m_settings->isTrusted(m_workspaceRoot);
            const QString folder = QFileInfo(m_workspaceRoot).fileName();
            m_trustStatus->setText(QStringLiteral("%1 · %2")
                                       .arg(folder.isEmpty() ? QDir::toNativeSeparators(m_workspaceRoot) : folder,
                                            trusted ? QStringLiteral("Trusted") : QStringLiteral("Restricted mode")));
            m_trustStatus->setToolTip(QDir::toNativeSeparators(m_workspaceRoot));
        }
    }
    if (m_trustButton) {
        m_trustButton->setVisible(!m_workspaceRoot.isEmpty());
        m_trustButton->setText(!m_workspaceRoot.isEmpty() && m_settings->isTrusted(m_workspaceRoot)
                                   ? QStringLiteral("Revoke Trust") : QStringLiteral("Trust Workspace"));
    }
}

void SettingsEditor::setAccountInfo(const QString &name, const QString &detail, bool signedIn)
{
    m_accountName = name;
    m_accountDetail = detail;
    m_accountSignedIn = signedIn;
    updateAccountUi();
}

void SettingsEditor::setWorkspace(const QString &root)
{
    m_workspaceRoot = root;
    updateAccountUi();
}

void SettingsEditor::refresh()
{
    retheme();
    rebuildContent();
}

void SettingsEditor::retheme()
{
    static const char *catIcons[] = {
        "star-filled", "code", "panel-left", "monitor", "plug", "cpu", "shield", "grid", "user"
    };
    if (m_categories) {
        for (int i = 0; i < m_categories->count() && i < int(std::size(catIcons)); ++i)
            m_categories->item(i)->setIcon(iconFor(QString::fromLatin1(catIcons[i])));
    }
    if (m_search) {
        const QList<QAction *> actions = m_search->actions();
        if (!actions.isEmpty()) actions.first()->setIcon(iconFor(QStringLiteral("search")));
    }
    if (m_keyButton) m_keyButton->setIcon(iconFor(QStringLiteral("key")));
    if (m_jsonButton) m_jsonButton->setIcon(iconFor(QStringLiteral("code")));
    for (QToolButton *reset : findChildren<QToolButton *>(QStringLiteral("settingResetButton")))
        reset->setIcon(iconFor(QStringLiteral("rotate-ccw")));
    update();
}

void SettingsEditor::showJsonView(bool show)
{
    if (!m_rightStack) return;
    if (m_jsonButton) {
        QSignalBlocker blocker(m_jsonButton);
        m_jsonButton->setChecked(show);
    }
    if (show) {
        refreshJsonText();
        m_rightStack->setCurrentIndex(1);
    } else {
        m_rightStack->setCurrentIndex(0);
    }
}

void SettingsEditor::refreshJsonText()
{
    if (!m_jsonEdit) return;
    QJsonObject obj;
    for (const SettingDef &d : m_defs) {
        if (!d.getter) continue;
        obj.insert(d.id, QJsonValue::fromVariant(d.getter(m_settings)));
    }
    m_jsonEdit->setPlainText(QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Indented)));
}

QString SettingsEditor::jsonText() const
{
    if (m_jsonEdit && m_rightStack && m_rightStack->currentIndex() == 1)
        return m_jsonEdit->toPlainText();
    QJsonObject obj;
    for (const SettingDef &d : m_defs) {
        if (d.getter) obj.insert(d.id, QJsonValue::fromVariant(d.getter(m_settings)));
    }
    return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Indented));
}

bool SettingsEditor::applyJsonText(const QString &text, QString *error)
{
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error) *error = QStringLiteral("Invalid JSON: %1").arg(parseError.errorString());
        return false;
    }
    const QJsonObject obj = doc.object();
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
        const int idx = indexForId(it.key());
        if (idx < 0) continue;
        const QVariant val = it.value().toVariant();
        const SettingDef &def = m_defs[idx];
        if (def.type == SettingDef::Int) setValue(it.key(), val.toInt());
        else if (def.type == SettingDef::Bool) setValue(it.key(), val.toBool());
        else setValue(it.key(), val.toString());
    }
    refreshJsonText();
    return true;
}

void SettingsEditor::syncNow()
{
    QJsonObject obj;
    obj.insert(QStringLiteral("version"), 1);
    obj.insert(QStringLiteral("syncedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    obj.insert(QStringLiteral("account"), m_accountSignedIn ? m_accountName : QString());
    QJsonObject values;
    for (const SettingDef &d : m_defs) {
        if (d.getter) values.insert(d.id, QJsonValue::fromVariant(d.getter(m_settings)));
    }
    obj.insert(QStringLiteral("settings"), values);
    const QString base = m_settings->settingsFile().isEmpty()
        ? lazycoder::paths::userDataDir()
        : QFileInfo(m_settings->settingsFile()).absolutePath();
    QDir().mkpath(base);
    const QString path = base + QStringLiteral("/settings-sync.json");
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
        f.close();
        const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
        m_settings->setSetting(QStringLiteral("settings.sync.lastSync"), stamp);
        m_settings->setSetting(QStringLiteral("settings.sync.enabled"), true);
        if (QCheckBox *toggle = findChild<QCheckBox *>(QStringLiteral("settingsSyncToggle"))) {
            QSignalBlocker blocker(toggle);
            toggle->setChecked(true);
        }
        if (m_syncStatus) {
            m_syncStatus->setText(QStringLiteral("Synced to %1").arg(QDir::toNativeSeparators(path)));
            m_syncStatus->setToolTip(QDir::toNativeSeparators(path));
        }
        emit settingChanged(QStringLiteral("settings.sync.enabled"), true);
        emit settingChanged(QStringLiteral("settings.sync.lastSync"), stamp);
    } else if (m_syncStatus) {
        m_syncStatus->setText(QStringLiteral("Could not write settings snapshot"));
    }
}
