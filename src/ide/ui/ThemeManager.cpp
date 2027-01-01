#include "ide/ui/ThemeManager.h"
#include "ide/ui/ThemeRegistry.h"

#include "core/theme.h"

#include <QApplication>
#include <QPalette>

namespace {

QString N(const QColor &c)
{
    if (c.alpha() < 255)
        return QStringLiteral("rgba(%1,%2,%3,%4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alpha());
    return c.name(QColor::HexRgb);
}

QColor lift(const QColor &c, int amount = 10)
{
    return amount >= 0 ? c.lighter(100 + amount) : c.darker(100 - amount);
}

} // namespace

ThemeManager &ThemeManager::instance()
{
    static ThemeManager mgr;
    return mgr;
}

ThemeManager::ThemeManager(QObject *parent) : QObject(parent)
{
    syncFromDesktop();
    QObject::connect(&lazycoder::ThemeManager::instance(), &lazycoder::ThemeManager::changed,
                     this, [this] { syncFromDesktop(); });
}

void ThemeManager::syncFromDesktop()
{
    const bool dark = lazycoder::ThemeManager::instance().isDark();
    m_active = ThemeRegistry::fromLazyCoder(dark);
    m_sheetCache.clear();
    Q_EMIT themeChanged(m_active.id);
}

void ThemeManager::setTheme(const QString &id)
{
    if (id == QStringLiteral("lazycoder-light") || id == QStringLiteral("charcoal-light")) {
        lazycoder::ThemeManager::instance().setTheme(QStringLiteral("charcoal-light"));
        return;
    }
    if (id == QStringLiteral("lazycoder-dark") || id == QStringLiteral("charcoal-dark")) {
        lazycoder::ThemeManager::instance().setTheme(QStringLiteral("charcoal-dark"));
        return;
    }
    const ThemeDefinition user = ThemeRegistry::instance().byId(id);
    if (user.valid()) {
        m_active = user;
        m_sheetCache.clear();
        Q_EMIT themeChanged(m_active.id);
    }
}

void ThemeManager::loadUserThemes()
{
    ThemeRegistry::instance().loadFrom(ThemeRegistry::userThemeDirectory());
}

QColor ThemeManager::color(const QString &key) const
{
    const QColor c = m_active.color(key);
    return c.isValid() ? c : QColor(0x80, 0x80, 0x80);
}

QString ThemeManager::cssColor(const QColor &c)
{
    return N(c);
}

QString ThemeManager::cssColor(const QString &key) const
{
    return N(color(key));
}

void ThemeManager::refresh(int uiDelta)
{
    Q_UNUSED(uiDelta);
    m_sheetCache.clear();
    Q_EMIT themeChanged(m_active.id);
}

QPalette ThemeManager::palette() const
{
    QPalette p;
    p.setColor(QPalette::Window, color(ThemeKeys::windowBackground));
    p.setColor(QPalette::WindowText, color(ThemeKeys::windowForeground));
    p.setColor(QPalette::Base, color(ThemeKeys::editorBackground));
    p.setColor(QPalette::AlternateBase, color(ThemeKeys::sidebarBackground));
    p.setColor(QPalette::Text, color(ThemeKeys::editorForeground));
    p.setColor(QPalette::Button, color(ThemeKeys::buttonBackground));
    p.setColor(QPalette::ButtonText, color(ThemeKeys::buttonForeground));
    p.setColor(QPalette::BrightText, color(ThemeKeys::error));
    p.setColor(QPalette::Highlight, color(ThemeKeys::selection));
    p.setColor(QPalette::HighlightedText, color(ThemeKeys::windowForeground));
    p.setColor(QPalette::Link, color(ThemeKeys::accent));
    p.setColor(QPalette::ToolTipBase, color(ThemeKeys::tooltipBackground));
    p.setColor(QPalette::ToolTipText, color(ThemeKeys::tooltipForeground));
    p.setColor(QPalette::PlaceholderText, color(ThemeKeys::disabledText));
    p.setColor(QPalette::Mid, color(ThemeKeys::border));
    return p;
}

QColor ThemeManager::terminalColor(int index) const
{
    if (index < 0 || index > 7) return {};
    const bool dark = isDark();
    static const char *fgDark[8] = {"#3C3C3C", "#E06C75", "#98C379", "#E5C07B",
                                    "#61AFEF", "#C678DD", "#56B6C2", "#DCDFE4"};
    static const char *fgLight[8] = {"#333333", "#C42828", "#1B7F3B", "#9A6B00",
                                     "#2470B3", "#8E44AD", "#0E7C8A", "#555555"};
    return QColor(QLatin1String(dark ? fgDark[index] : fgLight[index]));
}

QString ThemeManager::styleSheetFor(const QString &, int uiDelta) const
{
    return styleSheet(uiDelta);
}

QString ThemeManager::styleSheet(int uiDelta) const
{
    const QString key = m_active.id + QLatin1Char('#') + QString::number(uiDelta);
    if (m_sheetCache.contains(key)) return m_sheetCache.value(key);

    const int base = 13 + uiDelta;
    const int small = 12 + uiDelta;
    const int tiny = qMax(8, 10 + uiDelta);
    const int big = 14 + uiDelta;
    const QColor win = color(ThemeKeys::windowBackground);
    const QColor text = color(ThemeKeys::text);
    const QColor secondary = color(ThemeKeys::secondaryText);
    const QColor disabled = color(ThemeKeys::disabledText);
    const QColor border = color(ThemeKeys::border);
    const QColor divider = color(ThemeKeys::divider);
    const QColor accent = color(ThemeKeys::accent);
    const QColor accentFg = color(ThemeKeys::accentForeground);
    const QColor focus = color(ThemeKeys::focus);
    const QColor editor = color(ThemeKeys::editorBackground);
    const QColor sidebar = color(ThemeKeys::sidebarBackground);
    const QColor activityBg = color(ThemeKeys::activityBarBackground);
    const QColor activityFg = color(ThemeKeys::activityBarForeground);
    const QColor activityActive = color(ThemeKeys::activityBarActive);
    const QColor tabBg = color(ThemeKeys::tabBackground);
    const QColor tabActiveBg = color(ThemeKeys::activeTabBackground);
    const QColor tabActiveFg = color(ThemeKeys::activeTabForeground);
    const QColor tabFg = color(ThemeKeys::tabForeground);
    const QColor tabHover = color(ThemeKeys::tabHover);
    const QColor tree = color(ThemeKeys::treeBackground);
    const QColor treeFg = color(ThemeKeys::treeForeground);
    const QColor treeHover = color(ThemeKeys::treeHover);
    const QColor treeSel = color(ThemeKeys::treeSelected);
    const QColor btn = color(ThemeKeys::buttonBackground);
    const QColor btnFg = color(ThemeKeys::buttonForeground);
    const QColor btnHover = color(ThemeKeys::buttonHover);
    const QColor btnPressed = color(ThemeKeys::buttonPressed);
    const QColor inputBg = color(ThemeKeys::inputBackground);
    const QColor inputFg = color(ThemeKeys::inputForeground);
    const QColor inputBorder = color(ThemeKeys::inputBorder);
    const QColor menuBg = color(ThemeKeys::menuBackground);
    const QColor menuFg = color(ThemeKeys::menuForeground);
    const QColor menuHover = color(ThemeKeys::menuHover);
    const QColor menuSel = color(ThemeKeys::menuSelected);
    const QColor statusBg = color(ThemeKeys::statusBarBackground);
    const QColor statusFg = color(ThemeKeys::statusBarForeground);
    const QColor sbar = color(ThemeKeys::scrollbarHandle);
    const QColor sbarHover = color(ThemeKeys::scrollbarHandleHover);
    const QColor sel = color(ThemeKeys::selection);
    const QColor tipBg = color(ThemeKeys::tooltipBackground);
    const QColor tipFg = color(ThemeKeys::tooltipForeground);

    QString s;
    s += QStringLiteral(
        "QWidget { color: %1; font-family: \"Inter\", \"Noto Sans\", \"Segoe UI\", sans-serif; font-size: %2px; }\n"
        "* { outline: 0; }\n"
        "#idePage { background: %3; }\n"
        "QMainWindow, QDialog { background: %3; color: %1; }\n")
             .arg(N(text)).arg(base).arg(N(win));
    s += QStringLiteral("QMenuBar { background: %1; color: %2; border-bottom: 1px solid %3; padding: 2px 6px; }\n")
             .arg(N(win), N(secondary), N(divider));
    s += QStringLiteral("QMenuBar::item { padding: 4px 9px; border-radius: 6px; background: transparent; }\n");
    s += QStringLiteral("QMenuBar::item:selected { background: %1; color: %2; }\n").arg(N(menuHover), N(text));
    s += QStringLiteral("QMenu { background: %1; color: %2; border: 1px solid %3; border-radius: 10px; padding: 5px; }\n")
             .arg(N(menuBg), N(menuFg), N(border));
    s += QStringLiteral("QMenu::item { padding: 6px 24px 6px 12px; border-radius: 6px; }\n");
    s += QStringLiteral("QMenu::item:selected { background: %1; color: %2; }\n").arg(N(menuSel), N(text));
    s += QStringLiteral("QMenu::separator { height: 1px; background: %1; margin: 4px 8px; }\n").arg(N(divider));

    s += QStringLiteral("QTabWidget::pane { border: none; background: %1; }\n").arg(N(editor));
    s += QStringLiteral("QTabWidget { border: none; background: %1; }\n").arg(N(win));
    s += QStringLiteral("QTabBar { background: %1; border: none; }\n").arg(N(tabBg));
    s += QStringLiteral("QTabBar::tab { background: %1; color: %2; padding: 6px 10px; min-width: 0; border: none; border-bottom: 2px solid transparent; font-size: %3px; }\n")
             .arg(N(tabBg), N(tabFg)).arg(small);
    s += QStringLiteral("QTabBar::tab:selected { background: %1; color: %2; border-bottom: 2px solid %3; }\n")
             .arg(N(tabActiveBg), N(tabActiveFg), N(accent));
    s += QStringLiteral("QTabBar::tab:hover:!selected { background: %1; color: %2; }\n").arg(N(tabHover), N(text));
    s += QStringLiteral("QTabBar::close-button { image: url(:/resources/tab-close.png); background: transparent; border: none; border-radius: 5px; padding: 2px; }\n");
    s += QStringLiteral("QTabBar::close-button:hover { image: url(:/resources/tab-close-hover.png); background: %1; }\n").arg(N(tabHover));

    // VS Code-style editor group chrome: content-sized tabs on top, active tab
    // matching the editor surface with an accent top border, and editor actions
    // on the right. The breadcrumb is painted by each CodeEditor below its tab.
    s += QStringLiteral("QTabWidget[editorPane=\"true\"] { background: %1; }\n").arg(N(sidebar));
    s += QStringLiteral("QTabWidget[editorPane=\"true\"]::pane { border: none; background: %1; }\n").arg(N(editor));
    s += QStringLiteral("QTabBar#editorTabBar { background: %1; border: none; qproperty-drawBase: 0; }\n").arg(N(sidebar));
    s += QStringLiteral("QTabBar#editorTabBar::tab { background: %1; color: %2; padding: 5px 8px 5px 9px; min-width: 0; margin: 0; border: none; border-right: 1px solid %3; border-top: 2px solid transparent; font-size: %4px; }\n")
             .arg(N(sidebar), N(tabFg), N(color(ThemeKeys::tabBorder))).arg(small);
    s += QStringLiteral("QTabBar#editorTabBar::tab:selected { background: %1; color: %2; border-top: 2px solid %3; border-right: 1px solid %4; }\n")
             .arg(N(editor), N(tabActiveFg), N(accent), N(color(ThemeKeys::tabBorder)));
    s += QStringLiteral("QTabBar#editorTabBar::tab:hover:!selected { background: %1; color: %2; }\n")
             .arg(N(tabHover), N(text));
    s += QStringLiteral("QTabBar#editorTabBar::close-button { image: url(:/resources/tab-close.png); background: transparent; border: none; border-radius: 4px; padding: 1px; }\n");
    s += QStringLiteral("QTabBar#editorTabBar::close-button:hover { image: url(:/resources/tab-close-hover.png); background: %1; }\n").arg(N(tabHover));
    s += QStringLiteral("QWidget#editorCornerActions { background: %1; }\n").arg(N(sidebar));
    s += QStringLiteral("QToolButton#editorActionButton { background: transparent; border: none; border-radius: 4px; padding: 3px; }\n");
    s += QStringLiteral("QToolButton#editorActionButton:hover { background: %1; }\n").arg(N(tabHover));

    s += QStringLiteral("QTreeView, QListView, QListWidget, QTableView, QTableWidget { background: %1; color: %2; border: none; outline: none; }\n")
             .arg(N(tree), N(treeFg));
    s += QStringLiteral("QTreeView::item, QListView::item, QListWidget::item { padding: 3px 6px; border-radius: 6px; margin: 1px 3px; color: %1; }\n").arg(N(treeFg));
    s += QStringLiteral("QTreeView::item:hover, QListView::item:hover, QListWidget::item:hover { background: %1; }\n").arg(N(treeHover));
    s += QStringLiteral("QTreeView::item:selected, QListView::item:selected, QListWidget::item:selected { background: %1; color: %2; }\n")
             .arg(N(treeSel), N(text));
    s += QStringLiteral("QTreeView::branch { background: %1; }\n").arg(N(tree));
    s += QStringLiteral("QTreeView#explorer { background: %1; color: %2; border: none; outline: 0; }\n")
             .arg(N(sidebar), N(color(ThemeKeys::sidebarForeground)));
    s += QStringLiteral("QTreeView#explorer::item { padding: 2px 6px; border-radius: 0; margin: 0; color: %1; }\n")
             .arg(N(color(ThemeKeys::sidebarForeground)));
    s += QStringLiteral("QTreeView#explorer::item:hover { background: %1; }\n").arg(N(color(ThemeKeys::sidebarHover)));
    s += QStringLiteral("QTreeView#explorer::item:selected { background: %1; color: %2; }\n")
             .arg(N(treeSel), N(text));
    s += QStringLiteral("QTreeView#explorer::branch { background: %1; }\n").arg(N(sidebar));
    s += QStringLiteral("QTreeView#explorer::branch:has-children:!has-siblings:closed, QTreeView#explorer::branch:closed:has-children:has-siblings { image: url(:/resources/tree-chevron-right.png); }\n");
    s += QStringLiteral("QTreeView#explorer::branch:open:has-children:!has-siblings, QTreeView#explorer::branch:open:has-children:has-siblings { image: url(:/resources/tree-chevron-down.png); }\n");

    s += QStringLiteral("QPushButton { background: %1; color: %2; border: 1px solid %3; padding: 5px 12px; border-radius: 8px; font-weight: 500; font-size: %4px; }\n")
             .arg(N(btn), N(btnFg), N(border)).arg(small);
    s += QStringLiteral("QPushButton:hover { background: %1; border-color: %2; }\n").arg(N(btnHover), N(focus));
    s += QStringLiteral("QPushButton:pressed { background: %1; }\n").arg(N(btnPressed));
    s += QStringLiteral("QPushButton:disabled { color: %1; background: %2; border-color: %3; }\n").arg(N(disabled), N(btn), N(divider));
    s += QStringLiteral("QPushButton:default, QPushButton#idePrimaryButton { background: %1; color: %2; border: none; font-weight: 600; }\n")
             .arg(N(accent), N(accentFg));
    s += QStringLiteral("QPushButton:default:hover, QPushButton#idePrimaryButton:hover { background: %1; }\n")
             .arg(N(color(ThemeKeys::accentHover)));
    s += QStringLiteral("QToolButton { background: transparent; color: %1; border: none; border-radius: 6px; padding: 3px; }\n").arg(N(secondary));
    s += QStringLiteral("QToolButton:hover { background: %1; color: %2; }\n").arg(N(btnHover), N(text));
    s += QStringLiteral("QToolButton:checked { background: %1; color: %2; }\n").arg(N(treeSel), N(text));

    s += QStringLiteral("QLineEdit, QPlainTextEdit, QTextEdit, QComboBox, QSpinBox, QDoubleSpinBox { background: %1; color: %2; border: 1px solid %3; border-radius: 8px; padding: 4px 8px; selection-background-color: %4; selection-color: %5; }\n")
             .arg(N(inputBg), N(inputFg), N(inputBorder), N(sel), N(text));
    s += QStringLiteral("QLineEdit:focus, QPlainTextEdit:focus, QTextEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus { border-color: %1; }\n").arg(N(focus));
    s += QStringLiteral("QComboBox QAbstractItemView { background: %1; color: %2; border: 1px solid %3; border-radius: 8px; selection-background-color: %4; }\n")
             .arg(N(menuBg), N(menuFg), N(border), N(menuSel));
    s += QStringLiteral("QCheckBox, QRadioButton { color: %1; spacing: 7px; }\n").arg(N(text));
    s += QStringLiteral("QScrollBar:vertical { width: 9px; background: transparent; margin: 2px; }\n");
    s += QStringLiteral("QScrollBar::handle:vertical { background: %1; border-radius: 4px; min-height: 28px; }\n").arg(N(sbar));
    s += QStringLiteral("QScrollBar::handle:vertical:hover { background: %1; }\n").arg(N(sbarHover));
    s += QStringLiteral("QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }\n");
    s += QStringLiteral("QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }\n");
    s += QStringLiteral("QScrollBar:horizontal { height: 9px; background: transparent; margin: 2px; }\n");
    s += QStringLiteral("QScrollBar::handle:horizontal { background: %1; border-radius: 4px; min-width: 28px; }\n").arg(N(sbar));
    s += QStringLiteral("QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }\n");

    s += QStringLiteral("QStatusBar { background: %1; color: %2; border-top: 1px solid %3; font-size: %4px; }\n")
             .arg(N(statusBg), N(statusFg), N(divider)).arg(tiny);
    s += QStringLiteral("QStatusBar QLabel { color: %1; font-size: %2px; padding: 0 6px; }\n").arg(N(statusFg)).arg(tiny);
    s += QStringLiteral("QToolTip { background: %1; color: %2; border: 1px solid %3; border-radius: 6px; padding: 4px 7px; }\n")
             .arg(N(tipBg), N(tipFg), N(border));
    s += QStringLiteral("QSplitter::handle { background: %1; }\n").arg(N(divider));
    s += QStringLiteral("QSplitter::handle:hover { background: %1; }\n").arg(N(accent));
    s += QStringLiteral("QDockWidget { color: %1; titlebar-close-icon: none; titlebar-normal-icon: none; }\n").arg(N(text));
    s += QStringLiteral("QDockWidget::title { background: %1; color: %2; padding: 5px 8px; border-bottom: 1px solid %3; font-size: %4px; font-weight: 600; }\n")
             .arg(N(sidebar), N(secondary), N(divider)).arg(tiny);
    s += QStringLiteral("QLabel#ideActivityButton { background: transparent; color: %1; border: none; border-left: 2px solid transparent; border-radius: 0; padding: 8px 0; }\n").arg(N(activityFg));
    s += QStringLiteral("QLabel#ideActivityButton:hover { color: %1; }\n").arg(N(text));
    s += QStringLiteral("QPushButton#ideActivityButton { background: transparent; color: %1; border: none; border-left: 2px solid transparent; border-radius: 0; padding: 8px 0; }\n").arg(N(activityFg));
    s += QStringLiteral("QPushButton#ideActivityButton:hover { color: %1; background: %2; }\n").arg(N(text), N(tabHover));
    s += QStringLiteral("QPushButton#ideActivityButton:checked { color: %1; border-left: 2px solid %1; background: %2; }\n").arg(N(activityActive), N(tabHover));
    s += QStringLiteral("QWidget#ideActivityBar { background: %1; border-right: 1px solid %2; }\n").arg(N(activityBg), N(border));
    s += QStringLiteral("QWidget#ideSidebar { background: %1; border-right: 1px solid %2; }\n").arg(N(sidebar), N(border));
    s += QStringLiteral("QWidget#ideTopBar { background: %1; border-bottom: 1px solid %2; }\n").arg(N(win), N(divider));
    s += QStringLiteral("QWidget#ideEditorArea { background: %1; }\n").arg(N(editor));
    s += QStringLiteral("QWidget#ideStatusBar { background: %1; border-top: 1px solid %2; }\n").arg(N(statusBg), N(divider));
    s += QStringLiteral("QWidget#ideStatusBar QLabel { color: %1; font-size: %2px; padding: 0 5px; }\n").arg(N(statusFg)).arg(qMax(9, 11 + uiDelta));
    s += QStringLiteral("QToolButton#ideLanguageInstallHint { background: transparent; border: 1px solid %1; border-radius: 5px; color: %1; font-size: %2px; padding: 0 6px; }\n").arg(N(accent)).arg(tiny);
    s += QStringLiteral("QToolButton#ideLanguageInstallHint:hover { background: %1; color: %2; }\n").arg(N(accent), N(accentFg));
    s += QStringLiteral("QToolButton#ideActivityButton { background: transparent; color: %1; border: none; border-left: 2px solid transparent; border-radius: 0; padding: 8px 0; }\n").arg(N(activityFg));
    s += QStringLiteral("QToolButton#ideActivityButton:hover { color: %1; background: %2; }\n").arg(N(text), N(tabHover));
    s += QStringLiteral("QToolButton#ideActivityButton:checked { color: %1; border-left: 2px solid %1; background: %2; }\n").arg(N(activityActive), N(tabHover));
    s += QStringLiteral("QPushButton#ideAccountButton { background: transparent; border: none; color: %1; padding: 4px 8px; border-radius: 6px; font-size: %2px; }\n").arg(N(secondary)).arg(small);
    s += QStringLiteral("QPushButton#ideOpenAgentPanelButton { background: transparent; border: 1px solid %1; color: %1; padding: 4px 10px; border-radius: 6px; font-size: %2px; font-weight: 500; }\n").arg(N(accent)).arg(small);
    s += QStringLiteral("QToolButton#ideWindowButton { background: transparent; border: none; border-radius: 8px; padding: 4px; }\n");
    s += QStringLiteral("QToolButton#ideWindowButton:hover { background: %1; }\n").arg(N(tabHover));
    s += QStringLiteral("QToolButton#ideLayoutPrimaryButton, QToolButton#ideLayoutPanelButton, QToolButton#ideLayoutSecondaryButton { background: transparent; border: none; border-radius: 5px; padding: 3px; }\n");
    s += QStringLiteral("QToolButton#ideLayoutPrimaryButton:hover, QToolButton#ideLayoutPanelButton:hover, QToolButton#ideLayoutSecondaryButton:hover { background: %1; }\n").arg(N(tabHover));
    s += QStringLiteral("QPushButton#ideAccountButton:hover { background: %1; color: %2; }\n").arg(N(tabHover), N(text));
    s += QStringLiteral("QPushButton#ideOpenAgentPanelButton:hover { background: %1; color: %2; }\n").arg(N(accent), N(accentFg));
    s += QStringLiteral("QLabel#ideWorkspaceLabel { color: %1; font-weight: 600; font-size: %2px; }\n").arg(N(text)).arg(small);
    s += QStringLiteral("QWidget#ideSidebarHeader { background: %1; }\n").arg(N(sidebar));
    s += QStringLiteral("QWidget#ideTopBar QMenuBar { background: transparent; border: none; padding: 0; }\n");
    s += QStringLiteral("QTabWidget#panelTabs::pane { border-top: 1px solid %1; background: %2; }\n").arg(N(divider), N(sidebar));
    s += QStringLiteral("QWidget#ideWelcome { background: %1; }\n").arg(N(editor));
    s += QStringLiteral("QLabel#welcomeTitle { color: %1; }\n").arg(N(text));
    s += QStringLiteral("QLabel#welcomeSub { color: %1; font-size: %2px; }\n").arg(N(secondary)).arg(small);
    s += QStringLiteral("QLabel#shortcutKey { font-size: %1px; }\n").arg(tiny);
    s += QStringLiteral("QWidget#idePanel { background: %1; border-top: 1px solid %2; }\n").arg(N(sidebar), N(border));
    s += QStringLiteral("QLabel#ideSectionTitle { color: %1; font-size: %2px; font-weight: 600; }\n").arg(N(secondary)).arg(qMax(10, 11 + uiDelta));
    s += QStringLiteral("QLabel#ideMuted { color: %1; font-size: %2px; }\n").arg(N(disabled)).arg(tiny);
    s += QStringLiteral("QFrame#ideCard { background: %1; border: 1px solid %2; border-radius: 10px; }\n").arg(N(btn), N(border));
    s += QStringLiteral("QWidget#ideAiChatDock { background: %1; border-left: 1px solid %2; }\n").arg(N(editor), N(border));
    s += QStringLiteral("QWidget#ideAiChatHeader { background: %1; border-bottom: 1px solid %2; }\n").arg(N(sidebar), N(divider));
    s += QStringLiteral("QLabel#ideAiChatSub { color: %1; font-size: %2px; }\n").arg(N(secondary)).arg(tiny);
    s += QStringLiteral("QPushButton#ideAiChatAction { background: transparent; border: 1px solid %1; border-radius: 6px; padding: 3px 9px; color: %2; font-size: %3px; }\n").arg(N(border), N(secondary)).arg(small);
    s += QStringLiteral("QPushButton#ideAiChatAction:hover { background: %1; color: %2; }\n").arg(N(tabHover), N(text));
    s += QStringLiteral("QToolButton#ideAiChatClose { background: transparent; border: none; border-radius: 6px; padding: 4px; }\n");
    s += QStringLiteral("QToolButton#ideAiChatClose:hover { background: %1; }\n").arg(N(tabHover));
    s += QStringLiteral("QLabel#ideAiChatEmptyTitle { color: %1; font-size: %2px; font-weight: 600; }\n").arg(N(text)).arg(big);
    s += QStringLiteral("QLabel#ideAiChatEmptySub { color: %1; font-size: %2px; }\n").arg(N(secondary)).arg(small);

    // VS Code-style activity bar: full-height hit targets, quiet icons, and a
    // 2px accent rail marking the active view instead of rounded pills.
    s += QStringLiteral("QToolButton#ideActivityButton { margin: 0; padding: 0; border: none; border-left: 2px solid transparent; border-radius: 0; background: transparent; color: %1; }\n").arg(N(activityFg));
    s += QStringLiteral("QToolButton#ideActivityButton:hover { background: %1; color: %2; }\n").arg(N(tabHover), N(text));
    s += QStringLiteral("QToolButton#ideActivityButton:checked { background: transparent; color: %1; border-left: 2px solid %1; }\n").arg(N(activityActive));
    // VS Code-style embedded Settings editor.
    s += QStringLiteral("QWidget#ideSettingsEditor { background: %1; }\n").arg(N(editor));
    s += QStringLiteral("QWidget#settingsHeader { background: %1; border-bottom: 1px solid %2; }\n").arg(N(editor), N(divider));
    s += QStringLiteral("QLineEdit#settingsSearch { background: %1; color: %2; border: 1px solid %3; border-radius: 6px; padding: 5px 10px; font-size: %4px; }\n")
             .arg(N(inputBg), N(inputFg), N(inputBorder)).arg(small);
    s += QStringLiteral("QLineEdit#settingsSearch:focus { border-color: %1; }\n").arg(N(focus));
    s += QStringLiteral("QLabel#settingsScopeLabel { background: %1; color: %2; border-radius: 10px; padding: 3px 9px; font-size: %3px; }\n")
             .arg(N(treeSel), N(text)).arg(tiny);
    s += QStringLiteral("QToolButton#settingsHeaderButton { background: transparent; border: none; border-radius: 6px; padding: 4px; }\n");
    s += QStringLiteral("QToolButton#settingsHeaderButton:hover, QToolButton#settingsHeaderButton:checked { background: %1; }\n").arg(N(tabHover));
    s += QStringLiteral("QWidget#settingsBody { background: %1; }\n").arg(N(editor));
    s += QStringLiteral("QListWidget#settingsCategoryList { background: %1; border: none; border-right: 1px solid %2; padding: 8px 6px; outline: 0; font-size: %3px; }\n")
             .arg(N(sidebar), N(border)).arg(small);
    s += QStringLiteral("QListWidget#settingsCategoryList::item { color: %1; padding: 8px 10px; border-radius: 6px; margin: 1px 0; }\n").arg(N(secondary));
    s += QStringLiteral("QListWidget#settingsCategoryList::item:hover { background: %1; color: %2; }\n").arg(N(tabHover), N(text));
    s += QStringLiteral("QListWidget#settingsCategoryList::item:selected { background: %1; color: %2; border-left: 2px solid %3; }\n")
             .arg(N(treeSel), N(text), N(accent));
    s += QStringLiteral("QScrollArea#settingsScroll, QWidget#settingsContent, QWidget#settingsJsonPage { background: %1; border: none; }\n").arg(N(editor));
    s += QStringLiteral("QLabel#settingsGroupHeader { color: %1; font-size: %2px; font-weight: 600; padding: 14px 0 4px 0; }\n")
             .arg(N(text)).arg(base + 4);
    s += QStringLiteral("QLabel#settingsSubHeader { color: %1; font-size: %2px; font-weight: 600; padding: 12px 0 2px 0; }\n")
             .arg(N(secondary)).arg(small);
    s += QStringLiteral("QWidget[settingRow=\"true\"] { border-bottom: 1px solid %1; }\n").arg(N(divider));
    s += QStringLiteral("QLabel#settingTitle { color: %1; font-size: %2px; font-weight: 500; }\n").arg(N(text)).arg(base);
    s += QStringLiteral("QLabel#settingDescription { color: %1; font-size: %2px; }\n").arg(N(secondary)).arg(small);
    s += QStringLiteral("QLabel#settingIdLabel { color: %1; font-family: 'JetBrains Mono', monospace; font-size: %2px; }\n")
             .arg(N(disabled)).arg(tiny);
    s += QStringLiteral("QLabel#settingModifiedDot { color: %1; font-size: %2px; }\n").arg(N(accent)).arg(small);
    s += QStringLiteral("QLabel#settingScopeBadge { color: %1; background: %2; border-radius: 5px; padding: 1px 5px; font-size: %3px; }\n")
             .arg(N(secondary), N(btn)).arg(tiny);
    s += QStringLiteral("QToolButton#settingResetButton { background: transparent; border: 1px solid %1; border-radius: 5px; padding: 2px; }\n").arg(N(border));
    s += QStringLiteral("QToolButton#settingResetButton:hover { background: %1; border-color: %2; }\n").arg(N(tabHover), N(accent));
    s += QStringLiteral("QLabel#settingsSearchSummary, QLabel#settingsEmptyState { color: %1; font-size: %2px; padding: 8px 0 4px 0; }\n")
             .arg(N(secondary)).arg(small);
    s += QStringLiteral("QFrame#settingsAccountCard { background: %1; border: 1px solid %2; border-radius: 10px; }\n").arg(N(btn), N(border));
    s += QStringLiteral("QLabel#settingsAccountAvatar { background: %1; color: %2; border-radius: 22px; font-size: 18px; font-weight: 600; }\n")
             .arg(N(accent), N(accentFg));
    s += QStringLiteral("QLabel#settingsAccountName { color: %1; font-size: %2px; font-weight: 600; }\n").arg(N(text)).arg(base + 1);
    s += QStringLiteral("QLabel#settingsAccountDetail { color: %1; font-size: %2px; }\n").arg(N(secondary)).arg(small);
    s += QStringLiteral("QLabel#settingsSyncStatus { color: %1; font-size: %2px; }\n").arg(N(disabled)).arg(tiny);
    s += QStringLiteral("QPlainTextEdit#settingsJsonEditor { background: %1; color: %2; border: 1px solid %3; border-radius: 6px; padding: 8px; }\n")
             .arg(N(inputBg), N(inputFg), N(inputBorder));
    s += QStringLiteral("QLabel#settingsJsonStatus { color: %1; font-size: %2px; }\n").arg(N(secondary)).arg(small);
    s += QStringLiteral("QWidget#ideSettingsEditor QCheckBox::indicator { width: 16px; height: 16px; }\n");
    // VS Code-style sidebar tabs, marketplace, and bottom-right suggestion toast.
    s += QStringLiteral("QTabWidget#scmTabs::pane { border: none; background: transparent; }\n");
    s += QStringLiteral("QTabBar#scmTabBar, QTabBar#zedExtensionsTabs { background: transparent; border: none; qproperty-drawBase: 0; }\n");
    s += QStringLiteral("QTabBar#scmTabBar::tab, QTabBar#zedExtensionsTabs::tab { background: transparent; color: %1; padding: 7px 6px; min-width: 0; border: none; border-bottom: 2px solid transparent; font-weight: 500; font-size: %2px; }\n")
             .arg(N(secondary)).arg(small);
    s += QStringLiteral("QTabBar#scmTabBar::tab:selected, QTabBar#zedExtensionsTabs::tab:selected { color: %1; border-bottom: 2px solid %2; font-weight: 600; }\n")
             .arg(N(text), N(accent));
    s += QStringLiteral("QTabBar#scmTabBar::tab:hover:!selected, QTabBar#zedExtensionsTabs::tab:hover:!selected { color: %1; background: %2; }\n")
             .arg(N(text), N(tabHover));
    s += QStringLiteral("QWidget#zedExtensionsPanel { background: transparent; }\n");
    s += QStringLiteral("QLineEdit#zedMarketplaceSearch { background: %1; color: %2; border: 1px solid %3; border-radius: 6px; padding: 5px 8px; font-size: %4px; }\n")
             .arg(N(inputBg), N(inputFg), N(inputBorder)).arg(small);
    s += QStringLiteral("QLineEdit#zedMarketplaceSearch:focus { border-color: %1; }\n").arg(N(focus));
    s += QStringLiteral("QComboBox#zedCategoryFilter { padding: 4px 8px; border-radius: 6px; font-size: %1px; }\n").arg(small);
    s += QStringLiteral("QListWidget#zedMarketplaceList, QListWidget#zedExtensionsList { background: transparent; border: none; outline: 0; padding: 0; }\n");
    s += QStringLiteral("QListWidget#zedMarketplaceList::item, QListWidget#zedExtensionsList::item { border: none; padding: 0; margin: 0; background: transparent; color: %1; }\n")
             .arg(N(treeFg));
    s += QStringLiteral("QTextBrowser#zedMarketplaceDetail, QTextBrowser#zedExtensionDetail { background: %1; color: %2; border: 1px solid %3; border-radius: 6px; padding: 6px 8px; font-size: %4px; }\n")
             .arg(N(tree), N(treeFg), N(border)).arg(small);
    s += QStringLiteral("QPushButton#zedMarketplaceInstallButton, QPushButton#extensionSuggestionInstall { background: %1; color: %2; border: none; border-radius: 6px; padding: 5px 14px; font-weight: 600; font-size: %3px; }\n")
             .arg(N(accent), N(accentFg)).arg(small);
    s += QStringLiteral("QPushButton#zedMarketplaceInstallButton:hover, QPushButton#extensionSuggestionInstall:hover { background: %1; }\n")
             .arg(N(color(ThemeKeys::accentHover)));
    s += QStringLiteral("QPushButton#zedMarketplaceInstallButton:disabled, QPushButton#extensionSuggestionInstall:disabled { background: %1; color: %2; }\n")
             .arg(N(btn), N(disabled));
    s += QStringLiteral("QPushButton#zedInstallFolderButton, QPushButton#zedInstallWasmButton, QPushButton#zedToggleButton, QPushButton#zedUninstallButton { padding: 4px 8px; border-radius: 6px; font-size: %1px; }\n").arg(small);
    s += QStringLiteral("QPushButton#zedRescanButton { padding: 0; border-radius: 6px; }\n");
    s += QStringLiteral("QLabel#zedExtensionsStatus, QLabel#zedMarketplaceStatus { color: %1; font-size: %2px; }\n")
             .arg(N(secondary)).arg(small);
    s += QStringLiteral("QLabel#zedMarketplaceStatus[error=\"true\"] { color: #e06c75; }\n");
    s += QStringLiteral("QLabel#zedExtensionsErrors { color: #e06c75; font-size: 11px; }\n");
    s += QStringLiteral("QLabel#zedMarketplaceCount { color: %1; font-size: %2px; }\n").arg(N(disabled)).arg(tiny);
    s += QStringLiteral("QPushButton#extensionSuggestionDismiss { background: transparent; border: 1px solid %1; color: %2; border-radius: 8px; padding: 6px 12px; }\n")
             .arg(N(border), N(secondary));
    s += QStringLiteral("QPushButton#extensionSuggestionDismiss:hover { background: %1; color: %2; }\n").arg(N(btnHover), N(text));
    s += QStringLiteral("QWidget#extensionSuggestionToast { background: %1; border: 1px solid %2; border-radius: 14px; }\n")
             .arg(N(menuBg), N(border));
    s += QStringLiteral("QLabel#extensionSuggestionTitle { color: %1; font-size: %2px; font-weight: 600; }\n").arg(N(text)).arg(big);
    s += QStringLiteral("QLabel#extensionSuggestionBody { color: %1; font-size: %2px; }\n").arg(N(secondary)).arg(small);
    s += QStringLiteral("QLabel#extensionSuggestionStatus { color: %1; font-size: %2px; }\n").arg(N(secondary)).arg(small);
    s += QStringLiteral("QLabel#extensionSuggestionStatus[error=\"true\"] { color: #e06c75; }\n");
    s += QStringLiteral("QToolButton#extensionSuggestionClose { border-radius: 6px; }\n");
    s += QStringLiteral("QToolButton#extensionSuggestionClose:hover { background: %1; }\n").arg(N(tabHover));
    s += QStringLiteral("QProgressBar#extensionSuggestionProgress, QProgressBar#zedMarketplaceProgress { background: %1; border: 1px solid %2; border-radius: 6px; text-align: center; color: %3; font-size: %4px; }\n")
             .arg(N(inputBg), N(border), N(text)).arg(tiny);
    s += QStringLiteral("QProgressBar#extensionSuggestionProgress::chunk, QProgressBar#zedMarketplaceProgress::chunk { background: %1; border-radius: 5px; }\n")
             .arg(N(accent));

    // VS Code-style panel toolbar controls (terminal split button, output, problems).
    s += QStringLiteral("QToolButton#ideTermAction, QToolButton#ideTermDropBtn, QToolButton#panelToolbarButton { background: transparent; color: %1; border: none; border-radius: 4px; padding: 3px 4px; min-height: 20px; }\n")
             .arg(N(secondary));
    s += QStringLiteral("QToolButton#ideTermAction:hover, QToolButton#ideTermDropBtn:hover, QToolButton#panelToolbarButton:hover { background: %1; color: %2; }\n")
             .arg(N(tabHover), N(text));
    s += QStringLiteral("QToolButton#ideTermAction:checked, QToolButton#panelToolbarButton:checked { background: %1; color: %2; }\n")
             .arg(N(treeSel), N(text));
    s += QStringLiteral("QToolButton#ideTermDropBtn::menu-indicator { image: none; width: 0px; }\n");
    s += QStringLiteral("QWidget#ideTermSplitGroup { background: transparent; border: none; }\n");
    s += QStringLiteral("QWidget#ideTermSplitGroup:hover { background: %1; border-radius: 4px; }\n").arg(N(tabHover));
    s += QStringLiteral("QToolButton#ideTermSplitMain, QToolButton#ideTermSplitArrow { background: transparent; border: none; border-radius: 4px; padding: 3px; min-height: 20px; }\n");
    s += QStringLiteral("QToolButton#ideTermSplitMain:hover, QToolButton#ideTermSplitArrow:hover { background: %1; }\n").arg(N(btnHover));
    s += QStringLiteral("QToolButton#ideTermSplitArrow::menu-indicator { image: none; width: 0px; }\n");
    s += QStringLiteral("QToolButton#editorRunButton { background: transparent; border: none; border-radius: 4px; padding: 3px; }\n");
    s += QStringLiteral("QToolButton#editorRunButton:hover { background: %1; }\n").arg(N(tabHover));

    m_sheetCache.insert(key, s);
    return s;
}
