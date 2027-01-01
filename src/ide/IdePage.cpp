#include "ide/IdePage.h"

#include "core/editorrecovery.h"
#include "../core/logger.h"
#include "core/paths.h"
#include "core/theme.h"
#include "ui/icons.h"
#include "ide/core/ChildEnv.h"
#include "ide/core/Settings.h"
#include "ide/debug/DapClient.h"
#include "ide/ext/ZedExtensionHost.h"
#include "ide/ext/ZedExtensionsPanel.h"
#include "ide/ext/ExtensionSuggestionToast.h"
#include "ide/languages/FormatterManager.h"
#include "ide/languages/LanguageRegistry.h"
#include "ide/lsp/BuiltInDiagnostics.h"
#include "ide/lsp/ServerManager.h"
#include "ide/settings/KeybindingsPage.h"
#include "ide/settings/SettingsEditor.h"
#include "ide/settings/SettingsPage.h"
#include "ide/tasks/CodeRunner.h"
#include "ide/tasks/TaskRunner.h"
#include "ide/terminal/TerminalPanel.h"
#include "ide/ui/CloseIconStyle.h"
#include "ide/ui/CodeEditor.h"
#include "ide/ui/CommandPalette.h"
#include "ide/ui/DiffViewer.h"
#include "ide/ui/ExplorerDelegate.h"
#include "ide/ui/GitArtifactPanel.h"
#include "ide/ui/GitPanel.h"
#include "ide/ui/GitStatus.h"
#include "ide/ui/GitWorktreePanel.h"
#include "ide/ui/GitWorktreeManager.h"
#include "ide/ui/Icons.h"
#include "ide/ui/OutputPanel.h"
#include "ide/ui/ProblemsPanel.h"
#include "ide/ui/SearchPanel.h"
#include "ide/ui/Snippets.h"
#include "ide/ui/Theme.h"
#include "ide/ui/ThemeManager.h"
#include "ide/ui/ThemeRegistry.h"
#include "ide/ui/TimelinePanel.h"
#include "ide/ui/WelcomePage.h"
#include "ui/filepreview.h"
#include "ui/fileviewer.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QFileSystemWatcher>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>
#include <QWindow>

namespace {

const char kExplorerMime[] = "application/x-lazycoder-explorer-paths";
const char kTabMime[] = "application/x-lazycoder-tab-path";

QStringList decodeExplorerPaths(const QMimeData *md)
{
    if (!md || !md->hasFormat(QString::fromLatin1(kExplorerMime))) return {};
    const QStringList raw = QString::fromUtf8(md->data(QString::fromLatin1(kExplorerMime)))
                                .split(QLatin1Char('\n'));
    QStringList out;
    for (const QString &p : raw) {
        const QString t = p.trimmed();
        if (!t.isEmpty()) out.append(t);
    }
    return out;
}

bool explorerIsEditing(QTreeView *view)
{
    const QList<QLineEdit *> edits = view->viewport()->findChildren<QLineEdit *>();
    for (QLineEdit *e : edits)
        if (e->isVisible()) return true;
    return false;
}

} // namespace

IdePage::IdePage(QWidget *parent, const QString &settingsFile)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("idePage"));
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_StyledBackground, true);

    m_settings = new AppSettings(this, settingsFile);
    m_projectRoot = m_settings->lastFolder();
    if (m_settings->setting(QStringLiteral("window.restoreWindows"), QStringLiteral("all")).toString()
        == QStringLiteral("none")) m_projectRoot.clear();
    m_editorFontSize = m_settings->editorFontSize();
    m_editorIndentSize = m_settings->editorIndentSize();
    m_uiDelta = m_settings->uiFontDelta();

    m_autoSaveTimer = new QTimer(this);
    m_autoSaveTimer->setSingleShot(true);
    connect(m_autoSaveTimer, &QTimer::timeout, this, &IdePage::saveDirtyEditors);
    m_recoveryTimer = new QTimer(this);
    m_recoveryTimer->setSingleShot(true);
    m_recoveryTimer->setInterval(1200);
    connect(m_recoveryTimer, &QTimer::timeout, this, &IdePage::saveRecoverySnapshots);
    m_diagTimer = new QTimer(this);
    m_diagTimer->setSingleShot(true);
    m_diagTimer->setInterval(450);
    connect(m_diagTimer, &QTimer::timeout, this, &IdePage::analyzeActiveFile);

    m_gitStatus = new GitStatus(this);
    m_servers = new LspServerManager(this);
    m_diagnostics = new BuiltInDiagnostics(this);
    m_snippets = new SnippetStore(this);
    m_extHost = new ZedExtensionHost(this);
    m_extHost->setSnippetStore(m_snippets);
    m_palette = new CommandPalette(this);
    m_watcher = new QFileSystemWatcher(this);
    m_tasks = new TaskRunner(this);
    m_codeRunner = new CodeRunner(this);
    m_dap = new DapClient(this);

    buildUi();
    setupShortcuts();
    setupConnections();
    updateTheme();
    applyEditorFontSize();
    reconfigureAutoSave();
    applyWorkbenchSettings();
    loadTasks();
    reloadExtensionContributions();

    if (!m_projectRoot.isEmpty() && QDir(m_projectRoot).exists())
        openFolderPath(m_projectRoot);
    else
        m_sideWrap->hide();

    m_extToast = new ExtensionSuggestionToast(this);
    connect(m_extToast, &ExtensionSuggestionToast::installRequested, this, [this](const QString &id) {
        if (m_extHost && !m_extHost->isInstalled(id)) m_extHost->installFromCatalog(id);
    });
    connect(m_extToast, &ExtensionSuggestionToast::dismissed, this, [this](const QString &id) {
        if (!id.isEmpty()) {
            m_promptedExtensions.insert(id);
            m_autoDismissedAtMs.remove(id);
            updateStatusBar();
        }
    });
    connect(m_extToast, &ExtensionSuggestionToast::autoDismissed, this, [this](const QString &id) {
        if (!id.isEmpty()) m_autoDismissedAtMs.insert(id, QDateTime::currentMSecsSinceEpoch());
    });

    restoreWorkbenchState();
    restoreRecoverySnapshots();
    showWelcomeIfEmpty();
}

IdePage::~IdePage()
{
    if (m_recoveryTimer) m_recoveryTimer->stop();
    if (m_diagTimer) m_diagTimer->stop();
    if (m_codeRunner) m_codeRunner->stop();
    if (!m_projectRoot.isEmpty()) saveProjectSession(m_projectRoot);
    saveRecoverySnapshots();
}

void IdePage::buildUi()
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    buildMenus();
    outer->addWidget(m_topBar);

    auto *body = new QWidget(this);
    body->setObjectName(QStringLiteral("ideBody"));
    auto *bodyLayout = new QHBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);

    buildActivityBar();
    bodyLayout->addWidget(m_activityBar);

    m_mainSplit = new QSplitter(Qt::Horizontal, body);
    m_mainSplit->setObjectName(QStringLiteral("ideMainSplit"));
    m_mainSplit->setChildrenCollapsible(false);
    m_mainSplit->setHandleWidth(1);
    bodyLayout->addWidget(m_mainSplit, 1);

    buildSidebar(m_mainSplit);
    buildEditorArea(m_mainSplit);
    buildAiChatDock();
    if (m_sideWrap) m_sideWrap->installEventFilter(this);
    if (m_panelWidget) m_panelWidget->installEventFilter(this);
    if (m_aiChatDock) m_aiChatDock->installEventFilter(this);
    m_mainSplit->setStretchFactor(0, 0);
    m_mainSplit->setStretchFactor(1, 1);
    m_mainSplit->setSizes({300, 1000});
    outer->addWidget(body, 1);

    buildStatusBar();
    outer->addWidget(m_statusBar);
}

void IdePage::buildMenus()
{
    m_topBar = new QWidget(this);
    m_topBar->setObjectName(QStringLiteral("ideTopBar"));
    m_topBar->setFixedHeight(36);
    auto *layout = new QHBoxLayout(m_topBar);
    layout->setContentsMargins(8, 0, 8, 0);
    layout->setSpacing(6);

    m_workspaceLabel = new QLabel(QStringLiteral("No Folder Opened"), m_topBar);
    m_workspaceLabel->setObjectName(QStringLiteral("ideWorkspaceLabel"));
    m_workspaceLabel->setAlignment(Qt::AlignCenter);
    m_workspaceLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_workspaceLabel->setProperty("fullWorkspaceText", QStringLiteral("No Folder Opened"));
    m_workspaceLabel->setToolTip(QStringLiteral("No folder opened"));

    m_menuBar = new QMenuBar(m_topBar);
    m_menuBar->setNativeMenuBar(false);
    m_menuBar->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    auto *bar = m_menuBar;

    m_fileMenu = bar->addMenu(QStringLiteral("&File"));
    m_fileMenu->addAction(QStringLiteral("Open Folder…"), this, &IdePage::openFolder);
    m_fileMenu->addAction(QStringLiteral("Open File…"), this, [this] {
        const QString path = QFileDialog::getOpenFileName(
            this, QStringLiteral("Open File"), m_projectRoot.isEmpty() ? QDir::homePath() : m_projectRoot);
        if (!path.isEmpty()) openFilePath(path);
    });
    m_fileMenu->addAction(QStringLiteral("Close Folder"), this, &IdePage::closeFolder);
    m_fileMenu->addSeparator();
    m_fileMenu->addAction(QStringLiteral("New File"), this, &IdePage::newFileHere);
    m_fileMenu->addAction(QStringLiteral("New Folder"), this, &IdePage::newFolderHere);
    m_fileMenu->addSeparator();
    m_fileMenu->addAction(QStringLiteral("Save"), this, &IdePage::saveCurrentTab);
    m_fileMenu->addAction(QStringLiteral("Save As…"), this, &IdePage::saveAsCurrentTab);
    m_fileMenu->addAction(QStringLiteral("Close Tab"), this, &IdePage::closeActiveTab);
    m_fileMenu->addAction(QStringLiteral("Close All Tabs"), this, &IdePage::closeAllEditorTabs);
    m_fileMenu->addSeparator();
    m_fileMenu->addAction(QStringLiteral("Settings…"), this, &IdePage::showSettings);
    m_fileMenu->addAction(QStringLiteral("Keyboard Shortcuts…"), this, &IdePage::showKeybindings);
    m_fileMenu->addSeparator();
    m_fileMenu->addAction(QStringLiteral("Open Agent Panel"), this, &IdePage::backRequested);

    m_editMenu = bar->addMenu(QStringLiteral("&Edit"));
    const auto editAction = [this](const QString &label, const char *slot, const QString &shortcut = {}) {
        QAction *action = m_editMenu->addAction(label);
        if (!shortcut.isEmpty()) action->setShortcut(QKeySequence(shortcut));
        connect(action, &QAction::triggered, this, [slot] {
            if (QWidget *focus = QApplication::focusWidget())
                QMetaObject::invokeMethod(focus, slot);
        });
        return action;
    };
    editAction(QStringLiteral("Undo"), "undo");
    editAction(QStringLiteral("Redo"), "redo");
    m_editMenu->addSeparator();
    editAction(QStringLiteral("Cut"), "cut");
    editAction(QStringLiteral("Copy"), "copy");
    editAction(QStringLiteral("Paste"), "paste");
    editAction(QStringLiteral("Select All"), "selectAll");
    m_editMenu->addSeparator();
    m_editMenu->addAction(QStringLiteral("Find"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->showFindWidget(false);
    });
    m_editMenu->addAction(QStringLiteral("Replace"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->showFindWidget(true);
    });
    m_editMenu->addAction(QStringLiteral("Find Next"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->findNext();
    });
    m_editMenu->addAction(QStringLiteral("Find Previous"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->findPrevious();
    });
    m_editMenu->addSeparator();
    QMenu *editorActions = m_editMenu->addMenu(QStringLiteral("Editor Actions"));
    editorActions->addAction(QStringLiteral("Toggle Line Comment"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->toggleLineComment();
    });
    editorActions->addAction(QStringLiteral("Toggle Block Comment"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->toggleBlockComment();
    });
    editorActions->addSeparator();
    editorActions->addAction(QStringLiteral("Duplicate Line Down"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->duplicateSelection(true);
    });
    editorActions->addAction(QStringLiteral("Duplicate Line Up"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->duplicateSelection(false);
    });
    editorActions->addAction(QStringLiteral("Move Line Up"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->moveLines(false);
    });
    editorActions->addAction(QStringLiteral("Move Line Down"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->moveLines(true);
    });
    editorActions->addAction(QStringLiteral("Delete Line"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->deleteLines();
    });
    editorActions->addAction(QStringLiteral("Insert Line Below"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->insertLineBelow();
    });
    editorActions->addAction(QStringLiteral("Insert Line Above"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->insertLineAbove();
    });
    editorActions->addSeparator();
    editorActions->addAction(QStringLiteral("Go to Matching Bracket"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->goToMatchingBracket();
    });
    editorActions->addAction(QStringLiteral("Transform to Uppercase"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->transformSelection(QStringLiteral("upper"));
    });
    editorActions->addAction(QStringLiteral("Transform to Lowercase"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->transformSelection(QStringLiteral("lower"));
    });
    editorActions->addAction(QStringLiteral("Transform to Title Case"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->transformSelection(QStringLiteral("title"));
    });
    editorActions->addAction(QStringLiteral("Sort Lines Ascending"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->sortSelectedLines(true);
    });
    editorActions->addAction(QStringLiteral("Sort Lines Descending"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->sortSelectedLines(false);
    });
    editorActions->addAction(QStringLiteral("Trim Trailing Whitespace"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->trimTrailingWhitespace();
    });
    editorActions->addSeparator();
    editorActions->addAction(QStringLiteral("Fold Region"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->foldAtCursor();
    });
    editorActions->addAction(QStringLiteral("Unfold Region"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->unfoldAtCursor();
    });
    editorActions->addAction(QStringLiteral("Fold All"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->foldAll();
    });
    editorActions->addAction(QStringLiteral("Unfold All"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->unfoldAll();
    });
    editorActions->addSeparator();
    editorActions->addAction(QStringLiteral("Expand Selection"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->expandSelection();
    });
    editorActions->addAction(QStringLiteral("Shrink Selection"), this, [this] {
        if (CodeEditor *ed = activeEditor()) ed->shrinkSelection();
    });
    m_editMenu->addSeparator();
    m_editMenu->addAction(QStringLiteral("Find in Files…"), this, &IdePage::showSearchPanel);
    m_editMenu->addAction(QStringLiteral("Go to Line…"), this, &IdePage::goToLine);

    m_viewMenu = bar->addMenu(QStringLiteral("&View"));
    m_viewMenu->addAction(QStringLiteral("Command Palette…"), this, &IdePage::showPalette);
    m_viewMenu->addAction(QStringLiteral("Quick Open…"), this, &IdePage::showQuickOpen);
    m_viewMenu->addAction(QStringLiteral("Go to Symbol…"), this, &IdePage::showSymbols);
    m_viewMenu->addAction(QStringLiteral("Go to Definition"), this, &IdePage::goToDefinition);
    m_viewMenu->addSeparator();
    m_viewMenu->addAction(QStringLiteral("Split Editor Right"), this, &IdePage::splitEditor);
    m_viewMenu->addAction(QStringLiteral("Toggle Sidebar"), this, &IdePage::toggleSidebar);
    m_viewMenu->addAction(QStringLiteral("Toggle Panel"), this, &IdePage::togglePanel);
    QMenu *movePanel = m_viewMenu->addMenu(QStringLiteral("Move Panel To"));
    movePanel->addAction(QStringLiteral("Left"), this, [this] { movePanelTo(Qt::LeftDockWidgetArea); });
    movePanel->addAction(QStringLiteral("Right"), this, [this] { movePanelTo(Qt::RightDockWidgetArea); });
    movePanel->addAction(QStringLiteral("Top"), this, [this] { movePanelTo(Qt::TopDockWidgetArea); });
    movePanel->addAction(QStringLiteral("Bottom"), this, [this] { movePanelTo(Qt::BottomDockWidgetArea); });
    QMenu *moveSide = m_viewMenu->addMenu(QStringLiteral("Move Sidebar To"));
    moveSide->addAction(QStringLiteral("Left"), this, [this] { moveSidebarRight(false); });
    moveSide->addAction(QStringLiteral("Right"), this, [this] { moveSidebarRight(true); });
    m_viewMenu->addSeparator();
    m_viewMenu->addAction(QStringLiteral("Problems"), this, &IdePage::showProblems);
    m_viewMenu->addAction(QStringLiteral("Output"), this, &IdePage::showOutput);
    m_viewMenu->addAction(QStringLiteral("Terminal"), this, &IdePage::showTerminal);
    m_viewMenu->addAction(QStringLiteral("Extensions"), this, &IdePage::showExtensionsPanel);
    m_aiChatViewAction = m_viewMenu->addAction(QStringLiteral("AI Chat"));
    connect(m_aiChatViewAction, &QAction::triggered, this, &IdePage::toggleAiChatPanel);
    m_aiChatViewAction->setVisible(false);
    m_viewMenu->addSeparator();
    m_viewMenu->addAction(QStringLiteral("Increase Text Size"), this, &IdePage::zoomTextIn);
    m_viewMenu->addAction(QStringLiteral("Decrease Text Size"), this, &IdePage::zoomTextOut);
    m_viewMenu->addAction(QStringLiteral("Increase UI Scale"), this, &IdePage::zoomUiIn);
    m_viewMenu->addAction(QStringLiteral("Decrease UI Scale"), this, &IdePage::zoomUiOut);
    m_viewMenu->addAction(QStringLiteral("Reset Zoom"), this, &IdePage::resetZoom);
    m_viewMenu->addSeparator();
    m_viewMenu->addAction(QStringLiteral("Run Task…"), this, &IdePage::runTask);

    m_goMenu = bar->addMenu(QStringLiteral("&Go"));
    m_goMenu->addAction(QStringLiteral("Go to File…"), this, &IdePage::showQuickOpen);
    m_goMenu->addAction(QStringLiteral("Go to Symbol…"), this, &IdePage::showSymbols);
    m_goMenu->addAction(QStringLiteral("Go to Definition"), this, &IdePage::goToDefinition);
    m_goMenu->addAction(QStringLiteral("Go to Line…"), this, &IdePage::goToLine);

    m_gitMenu = bar->addMenu(QStringLiteral("&Git"));
    m_gitMenu->addAction(QStringLiteral("Refresh"), this, &IdePage::refreshGit);
    m_gitMenu->addAction(QStringLiteral("Diff Current File"), this, &IdePage::showGitDiff);
    m_gitMenu->addAction(QStringLiteral("Source Control"), this, &IdePage::showSourceControl);
    m_gitMenu->addAction(QStringLiteral("Timeline"), this, [this] {
        showSourceControl();
        if (m_scmTabs) m_scmTabs->setCurrentWidget(m_timeline);
    });
    m_gitMenu->addAction(QStringLiteral("Branches"), this, [this] {
        showSourceControl();
        if (m_scmTabs && m_artifactPanel) m_scmTabs->setCurrentWidget(m_artifactPanel);
    });
    m_gitMenu->addAction(QStringLiteral("Worktrees"), this, [this] {
        showSourceControl();
        if (m_scmTabs) m_scmTabs->setCurrentWidget(m_worktreePanel);
    });

    m_extMenu = bar->addMenu(QStringLiteral("E&xtensions"));
    m_extMenu->addAction(QStringLiteral("Installed Extensions"), this, &IdePage::showExtensionsPanel);
    m_extMenu->addAction(QStringLiteral("Install Zed Extension Folder…"), this, [this] {
        showExtensionsPanel();
        QMetaObject::invokeMethod(m_extPanel, "installFolder");
    });
    m_extMenu->addAction(QStringLiteral("Install .wasm + extension.toml…"), this, [this] {
        showExtensionsPanel();
        QMetaObject::invokeMethod(m_extPanel, "installWasm");
    });
    m_extMenu->addAction(QStringLiteral("Rescan Extensions"), this, [this] {
        showExtensionsPanel();
        QMetaObject::invokeMethod(m_extPanel, "rescan");
    });

    m_helpMenu = bar->addMenu(QStringLiteral("&Help"));
    m_helpMenu->addAction(QStringLiteral("Keyboard Shortcuts"), this, &IdePage::showKeybindings);
    m_helpMenu->addAction(QStringLiteral("About LazyCoder IDE"), this, [this] {
        QMessageBox::information(this, QStringLiteral("About LazyCoder IDE"),
            QStringLiteral("LazyCoder IDE\n\nNative Qt 6 editor workbench. "
                           "Themes and optional website-token sign-in follow the LazyCoder desktop app. "
                           "Extensions use the Zed binary format: extension.toml + extension.wasm."));
    });

    layout->addWidget(bar);
    layout->addStretch(1);

    const auto makeLayoutToggle = [this, layout](const QString &objectName, const QString &tip,
                                                 const std::function<void()> &action) {
        auto *button = new QToolButton(m_topBar);
        button->setObjectName(objectName);
        button->setProperty("ideLayoutToggle", true);
        button->setCheckable(true);
        button->setAutoRaise(true);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedSize(28, 28);
        button->setIconSize(QSize(18, 18));
        button->setToolTip(tip);
        connect(button, &QToolButton::clicked, this, action);
        layout->addWidget(button);
        return button;
    };
    m_toggleSidebarButton = makeLayoutToggle(QStringLiteral("ideLayoutPrimaryButton"),
                                             QStringLiteral("Toggle Primary Side Bar (Ctrl+B)"),
                                             [this] { toggleSidebar(); });
    m_togglePanelButton = makeLayoutToggle(QStringLiteral("ideLayoutPanelButton"),
                                           QStringLiteral("Toggle Panel (Ctrl+J)"),
                                           [this] { togglePanel(); });
    m_toggleSecondaryButton = makeLayoutToggle(QStringLiteral("ideLayoutSecondaryButton"),
                                               QStringLiteral("Toggle Secondary Side Bar (Ctrl+Alt+B)"),
                                               [this] { toggleAiChatPanel(); });

    m_accountButton = new QPushButton(QStringLiteral("Sign in"), m_topBar);
    m_accountButton->setObjectName(QStringLiteral("ideAccountButton"));
    m_accountButton->setFlat(true);
    m_accountButton->setCursor(Qt::PointingHandCursor);
    m_accountButton->setToolTip(QStringLiteral("Account menu: settings and appearance"));
    m_accountMenu = new QMenu(this);
    m_accountMenu->setObjectName(QStringLiteral("ideAccountMenu"));
    connect(m_accountButton, &QPushButton::clicked, this, &IdePage::showAccountMenu);
    layout->addWidget(m_accountButton);

    m_openAgentPanelButton = new QPushButton(QStringLiteral("Open Agent Panel"), m_topBar);
    m_openAgentPanelButton->setObjectName(QStringLiteral("ideOpenAgentPanelButton"));
    m_openAgentPanelButton->setCursor(Qt::PointingHandCursor);
    m_openAgentPanelButton->setToolTip(QStringLiteral("Open Agent Panel (Ctrl+Shift+I)"));
    connect(m_openAgentPanelButton, &QPushButton::clicked, this, &IdePage::backRequested);
    layout->addWidget(m_openAgentPanelButton);

    const auto makeWindowButton = [this](const QString &iconName, const QString &tip) {
        auto *button = new QToolButton(m_topBar);
        button->setObjectName(QStringLiteral("ideWindowButton"));
        button->setIcon(iconFor(iconName));
        button->setIconSize(QSize(12, 12));
        button->setFixedSize(28, 28);
        button->setAutoRaise(true);
        button->setToolTip(tip);
        return button;
    };
    auto *minButton = makeWindowButton(QStringLiteral("window-minimize"), QStringLiteral("Minimize"));
    connect(minButton, &QToolButton::clicked, this, [this] { if (window()) window()->showMinimized(); });
    layout->addWidget(minButton);
    auto *maxButton = makeWindowButton(QStringLiteral("window-restore"), QStringLiteral("Maximize / Restore"));
    connect(maxButton, &QToolButton::clicked, this, [this] {
        if (!window()) return;
        if (window()->isMaximized()) window()->showNormal(); else window()->showMaximized();
    });
    layout->addWidget(maxButton);
    auto *closeButton = makeWindowButton(QStringLiteral("window-close"), QStringLiteral("Close"));
    connect(closeButton, &QToolButton::clicked, this, [this] { if (window()) window()->close(); });
    layout->addWidget(closeButton);

    m_topBar->installEventFilter(this);
    m_workspaceLabel->raise();
    updateWorkspaceLabelGeometry();
    updateLayoutToggleStates();
}

void IdePage::buildActivityBar()
{
    m_activityBar = new QWidget(this);
    m_activityBar->setObjectName(QStringLiteral("ideActivityBar"));
    m_activityBar->setFixedWidth(48);
    auto *layout = new QVBoxLayout(m_activityBar);
    layout->setContentsMargins(0, 4, 0, 4);
    layout->setSpacing(0);

    struct Act { const char *icon; const char *tip; int page; };
    const Act acts[] = {
        {"explorer", "Explorer (Ctrl+Shift+E)", 0},
        {"search", "Search (Ctrl+Shift+F)", 1},
        {"git", "Source Control (Ctrl+Shift+G)", 2},
        {"extensions", "Extensions (Ctrl+Shift+X)", 3},
    };
    for (const Act &act : acts) {
        auto *button = new QToolButton(m_activityBar);
        button->setObjectName(QStringLiteral("ideActivityButton"));
        button->setIcon(iconFor(QString::fromLatin1(act.icon)));
        button->setIconSize(QSize(24, 24));
        button->setToolTip(QString::fromLatin1(act.tip));
        button->setCheckable(true);
        button->setAutoRaise(true);
        button->setFixedSize(48, 48);
        button->setCursor(Qt::PointingHandCursor);
        button->setProperty("idePageIndex", act.page);
        layout->addWidget(button);
        m_activityButtons.append(button);
        if (act.page == 2) {
            m_scmBadge = new QLabel(button);
            m_scmBadge->setObjectName(QStringLiteral("scmActivityBadge"));
            m_scmBadge->setAlignment(Qt::AlignCenter);
            m_scmBadge->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            m_scmBadge->hide();
        }
        connect(button, &QToolButton::clicked, this, [this, act] { showActivityPage(act.page); });
    }
    m_aiChatActivity = new QToolButton(m_activityBar);
    m_aiChatActivity->setObjectName(QStringLiteral("ideActivityButton"));
    m_aiChatActivity->setProperty("ideAiChatActivity", true);
    m_aiChatActivity->setIcon(iconFor(QStringLiteral("sparkles")));
    m_aiChatActivity->setIconSize(QSize(24, 24));
    m_aiChatActivity->setToolTip(QStringLiteral("AI Chat (built in)"));
    m_aiChatActivity->setCheckable(true);
    m_aiChatActivity->setAutoRaise(true);
    m_aiChatActivity->setFixedSize(48, 48);
    m_aiChatActivity->setCursor(Qt::PointingHandCursor);
    layout->addWidget(m_aiChatActivity);
    connect(m_aiChatActivity, &QToolButton::clicked, this, [this] {
        setAiChatPanelVisible(m_aiChatActivity && m_aiChatActivity->isChecked());
    });
    layout->addStretch(1);

    m_problemsActivity = new QToolButton(m_activityBar);
    m_problemsActivity->setObjectName(QStringLiteral("ideActivityButton"));
    m_problemsActivity->setIcon(iconFor(QStringLiteral("problems")));
    m_problemsActivity->setIconSize(QSize(24, 24));
    m_problemsActivity->setToolTip(QStringLiteral("Problems"));
    m_problemsActivity->setAutoRaise(true);
    m_problemsActivity->setFixedSize(48, 48);
    m_problemsActivity->setCursor(Qt::PointingHandCursor);
    layout->addWidget(m_problemsActivity);
    connect(m_problemsActivity, &QToolButton::clicked, this, &IdePage::showProblems);

    m_accountActivity = new QToolButton(m_activityBar);
    m_accountActivity->setObjectName(QStringLiteral("ideActivityButton"));
    m_accountActivity->setProperty("ideAccountActivity", true);
    m_accountActivity->setIcon(iconFor(QStringLiteral("user")));
    m_accountActivity->setIconSize(QSize(24, 24));
    m_accountActivity->setToolTip(QStringLiteral("Accounts & Settings"));
    m_accountActivity->setAutoRaise(true);
    m_accountActivity->setFixedSize(48, 48);
    m_accountActivity->setCursor(Qt::PointingHandCursor);
    layout->addWidget(m_accountActivity);
    connect(m_accountActivity, &QToolButton::clicked, this, [this] {
        showSettingsCategory(QStringLiteral("accounts"));
    });

    m_settingsActivity = new QToolButton(m_activityBar);
    m_settingsActivity->setObjectName(QStringLiteral("ideActivityButton"));
    m_settingsActivity->setProperty("ideSettingsActivity", true);
    m_settingsActivity->setIcon(iconFor(QStringLiteral("settings")));
    m_settingsActivity->setIconSize(QSize(24, 24));
    m_settingsActivity->setToolTip(QStringLiteral("Settings"));
    m_settingsActivity->setAutoRaise(true);
    m_settingsActivity->setFixedSize(48, 48);
    m_settingsActivity->setCursor(Qt::PointingHandCursor);
    layout->addWidget(m_settingsActivity);
    connect(m_settingsActivity, &QToolButton::clicked, this, &IdePage::showSettings);
}

void IdePage::buildSidebar(QSplitter *mainSplit)
{
    m_sideWrap = new QWidget(mainSplit);
    m_sideWrap->setObjectName(QStringLiteral("ideSidebar"));
    m_sideWrap->setMinimumWidth(280);
    auto *layout = new QVBoxLayout(m_sideWrap);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *headerRow = new QWidget(m_sideWrap);
    headerRow->setObjectName(QStringLiteral("ideSidebarHeader"));
    auto *headerLayout = new QHBoxLayout(headerRow);
    headerLayout->setContentsMargins(10, 8, 6, 6);
    headerLayout->setSpacing(2);
    m_sideHeader = new QLabel(QStringLiteral("EXPLORER"), headerRow);
    m_sideHeader->setObjectName(QStringLiteral("ideSectionTitle"));
    headerLayout->addWidget(m_sideHeader, 1);
    auto *newFileButton = new QToolButton(headerRow);
    newFileButton->setIcon(iconFor(QStringLiteral("file-plus")));
    newFileButton->setToolTip(QStringLiteral("New File (Ctrl+N)"));
    newFileButton->setAutoRaise(true);
    newFileButton->setFixedSize(26, 26);
    newFileButton->setCursor(Qt::PointingHandCursor);
    connect(newFileButton, &QToolButton::clicked, this, &IdePage::newFileHere);
    auto *newFolderButton = new QToolButton(headerRow);
    newFolderButton->setIcon(iconFor(QStringLiteral("folder-plus")));
    newFolderButton->setToolTip(QStringLiteral("New Folder (Ctrl+Shift+N)"));
    newFolderButton->setAutoRaise(true);
    newFolderButton->setFixedSize(26, 26);
    newFolderButton->setCursor(Qt::PointingHandCursor);
    connect(newFolderButton, &QToolButton::clicked, this, &IdePage::newFolderHere);
    headerLayout->addWidget(newFileButton);
    headerLayout->addWidget(newFolderButton);
    layout->addWidget(headerRow);
    m_sidebar = new QStackedWidget(m_sideWrap);
    m_sidebar->setObjectName(QStringLiteral("ideSidebarStack"));
    layout->addWidget(m_sidebar, 1);
    connect(m_sidebar, &QStackedWidget::currentChanged, this, [this, newFileButton, newFolderButton](int page) {
        const bool explorer = page == 0;
        newFileButton->setVisible(explorer);
        newFolderButton->setVisible(explorer);
        if (m_sideHeader) {
            m_sideHeader->setText(page == 0 ? QStringLiteral("EXPLORER")
                                 : page == 1 ? QStringLiteral("SEARCH")
                                 : page == 2 ? QStringLiteral("SOURCE CONTROL")
                                             : QStringLiteral("EXTENSIONS"));
        }
    });

    m_fsModel = new QFileSystemModel(this);
    m_fsModel->setReadOnly(false);
    m_fsModel->setIconProvider(&m_icons);
    m_fsModel->setFilter(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden
                         | QDir::System | QDir::AllDirs);
    const QString initialRoot = m_projectRoot.isEmpty() ? QDir::rootPath() : m_projectRoot;
    m_fsModel->setRootPath(initialRoot);
    m_explorer = new QTreeView(m_sidebar);
    m_explorer->setObjectName(QStringLiteral("explorer"));
    m_explorer->setModel(m_fsModel);
    m_explorerDelegate = new ExplorerDelegate(m_explorer);
    m_explorer->setItemDelegate(m_explorerDelegate);
    m_explorer->setIconSize(QSize(16, 16));
    m_explorer->setIndentation(12);
    m_explorer->setUniformRowHeights(true);
    m_explorer->setAnimated(false);
    m_explorer->setCursor(Qt::PointingHandCursor);
    if (m_explorer->viewport()) m_explorer->viewport()->setCursor(Qt::PointingHandCursor);
    m_explorer->setRootIndex(m_projectRoot.isEmpty() ? QModelIndex() : m_fsModel->index(m_projectRoot));
    m_explorer->setHeaderHidden(true);
    m_explorer->setEditTriggers(QAbstractItemView::EditKeyPressed);
    for (int i = 1; i < m_fsModel->columnCount(); ++i) m_explorer->hideColumn(i);
    connect(m_explorer, &QTreeView::doubleClicked, this, &IdePage::openFile);
    m_explorer->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_explorer, &QTreeView::customContextMenuRequested, this, &IdePage::explorerMenu);
    m_explorer->viewport()->setAcceptDrops(true);
    m_explorer->viewport()->installEventFilter(this);
    connect(m_fsModel, &QFileSystemModel::directoryLoaded, this,
            [this](const QString &path) { hideDotGitRows(m_fsModel->index(path)); });
    connect(m_fsModel, &QFileSystemModel::rowsInserted, this,
            [this](const QModelIndex &parent, int, int) { hideDotGitRows(parent); });
    connect(m_fsModel, &QFileSystemModel::fileRenamed, this,
            [this](const QString &path, const QString &oldName, const QString &newName) {
                const QString oldPath = QDir(path).absoluteFilePath(oldName);
                const QString newPath = QDir(path).absoluteFilePath(newName);
                retargetOpenEditors(oldPath, newPath);
                refreshGitStatusMap();
            });
    auto *renameShortcut = new QShortcut(Qt::Key_F2, this);
    renameShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(renameShortcut, &QShortcut::activated, this, &IdePage::renameCurrent);

    m_search = new SearchPanel(m_sidebar);
    m_search->setRoot(m_projectRoot);
    connect(m_search, &SearchPanel::openResult, this,
            [this](const QString &f, int ln) { openPathAt(f, ln); });

    m_scmTabs = new QTabWidget(m_sidebar);
    m_scmTabs->setObjectName(QStringLiteral("scmTabs"));
    m_scmTabs->setDocumentMode(true);
    if (auto *scmBar = m_scmTabs->tabBar()) {
        scmBar->setObjectName(QStringLiteral("scmTabBar"));
        scmBar->setExpanding(true);
        scmBar->setUsesScrollButtons(false);
        scmBar->setElideMode(Qt::ElideNone);
        scmBar->setDrawBase(false);
    }
    m_git = new GitPanel(m_scmTabs);
    m_git->setRoot(m_projectRoot);
    connect(m_git, &GitPanel::changed, this, &IdePage::refreshGitStatusMap);
    connect(m_git, &GitPanel::diffRequested, this, [this](const QString &absPath, bool staged, bool untracked) {
        openGitDiffTab(absPath, staged, untracked);
    });
    connect(m_git, &GitPanel::openFileRequested, this, [this](const QString &absPath) {
        openFilePath(absPath);
    });
    connect(m_git, &GitPanel::revealInExplorerRequested, this, [this](const QString &absPath) {
        revealInExplorer(absPath);
    });
    connect(m_git, &GitPanel::countChanged, this, [this](int count) {
        updateScmBadge(count);
    });
    m_timeline = new TimelinePanel(m_scmTabs);
    m_timeline->setRoot(m_projectRoot);
    connect(m_timeline, &TimelinePanel::commitDiffRequested, this,
            [this](const QString &commit, const QString &parent, const QString &relPath) {
                openGitHistoryDiffTab(commit, parent, relPath);
            });
    connect(m_timeline, &TimelinePanel::repositoryChanged, this, [this] {
        refreshGitStatusMap();
        if (m_git) m_git->refresh();
        if (m_worktreePanel) m_worktreePanel->manager()->refresh();
        if (m_artifactPanel) m_artifactPanel->refresh();
    });
    m_artifactPanel = new GitArtifactPanel(m_scmTabs);
    m_artifactPanel->setRoot(m_projectRoot);
    connect(m_artifactPanel, &GitArtifactPanel::repositoryChanged, this, [this] {
        refreshGitStatusMap();
        if (m_git) m_git->refresh();
        if (m_worktreePanel) m_worktreePanel->manager()->refresh();
        if (m_timeline) m_timeline->refresh();
    });
    connect(m_artifactPanel, &GitArtifactPanel::openWorktreeRequested, this,
            [this](const QString &path) { openFolderPath(path); });
    m_worktreePanel = new GitWorktreePanel(m_scmTabs);
    m_worktreePanel->setRepositoryPath(m_projectRoot);
    connect(m_git, &GitPanel::changed, m_worktreePanel->manager(), &GitWorktreeManager::refresh);
    connect(m_worktreePanel, &GitWorktreePanel::openWorktreeRequested, this,
            [this](const QString &path, bool) { openFolderPath(path); });
    connect(m_worktreePanel, &GitWorktreePanel::sourceControlRequested, this, [this](const QString &path) {
        openFolderPath(path);
        showSourceControl();
        if (m_scmTabs) m_scmTabs->setCurrentWidget(m_git);
    });
    m_scmTabs->addTab(m_git, QStringLiteral("Git"));
    m_scmTabs->addTab(m_timeline, QStringLiteral("Timeline"));
    m_scmTabs->addTab(m_artifactPanel, QStringLiteral("Branches"));
    m_scmTabs->addTab(m_worktreePanel, QStringLiteral("Worktrees"));

    m_extPanel = new ZedExtensionsPanel(m_extHost, m_sidebar);
    m_extPanel->setEditorTabMode(true);
    connect(m_extPanel, &ZedExtensionsPanel::openExtensionRequested,
            this, &IdePage::openExtensionTab);

    m_sidebar->addWidget(m_explorer);
    m_sidebar->addWidget(m_search);
    m_sidebar->addWidget(m_scmTabs);
    m_sidebar->addWidget(m_extPanel);
    m_sidebar->setCurrentIndex(0);

    mainSplit->addWidget(m_sideWrap);
}

void IdePage::buildEditorArea(QSplitter *mainSplit)
{
    m_workspaceSplit = new QSplitter(Qt::Vertical, mainSplit);
    m_workspaceSplit->setObjectName(QStringLiteral("workspacePanelSplit"));
    m_workspaceSplit->setChildrenCollapsible(false);
    m_workspaceSplit->setHandleWidth(6);
    m_workspaceSplit->setStretchFactor(0, 1);
    m_workspaceSplit->setStretchFactor(1, 0);

    m_editorArea = new QWidget(m_workspaceSplit);
    m_editorArea->setObjectName(QStringLiteral("ideEditorArea"));
    auto *layout = new QVBoxLayout(m_editorArea);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_editorSplit = new QSplitter(Qt::Horizontal, m_editorArea);
    m_editorSplit->setObjectName(QStringLiteral("editorPaneSplit"));
    m_editorSplit->setChildrenCollapsible(false);
    m_editorSplit->setHandleWidth(1);
    layout->addWidget(m_editorSplit, 1);

    m_tabs = new QTabWidget(m_editorSplit);
    configureEditorPane(m_tabs, true);
    m_editorSplit->addWidget(m_tabs);
    m_editorSplit->setStretchFactor(0, 1);

    m_workspaceSplit->addWidget(m_editorArea);
    mainSplit->addWidget(m_workspaceSplit);
    mainSplit->setStretchFactor(1, 1);

    buildPanel();
    m_workspaceSplit->setSizes({620, 220});
    m_panelWidget->hide();
}

void IdePage::buildPanel()
{
    m_panelWidget = new QWidget(m_workspaceSplit);
    m_panelWidget->setObjectName(QStringLiteral("idePanel"));
    auto *layout = new QVBoxLayout(m_panelWidget);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_panelTabs = new QTabWidget(m_panelWidget);
    m_panelTabs->setObjectName(QStringLiteral("panelTabs"));
    m_panelTabs->setDocumentMode(true);
    m_panelTabs->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_panelTabs->tabBar(), &QTabBar::customContextMenuRequested, this,
            [this](const QPoint &pos) {
                QMenu menu(this);
                QAction *hide = menu.addAction(QStringLiteral("Hide Panel"));
                QMenu *move = menu.addMenu(QStringLiteral("Move Panel To"));
                QAction *left = move->addAction(QStringLiteral("Left"));
                QAction *right = move->addAction(QStringLiteral("Right"));
                QAction *top = move->addAction(QStringLiteral("Top"));
                QAction *bottom = move->addAction(QStringLiteral("Bottom"));
                QAction *chosen = menu.exec(m_panelTabs->tabBar()->mapToGlobal(pos));
                if (chosen == hide) togglePanel();
                else if (chosen == left) movePanelTo(Qt::LeftDockWidgetArea);
                else if (chosen == right) movePanelTo(Qt::RightDockWidgetArea);
                else if (chosen == top) movePanelTo(Qt::TopDockWidgetArea);
                else if (chosen == bottom) movePanelTo(Qt::BottomDockWidgetArea);
            });

    m_problems = new ProblemsPanel(m_panelTabs);
    m_problems->setWorkspaceRoot(m_projectRoot);
    m_output = new OutputPanel(m_panelTabs);
    m_terminal = new TerminalPanel(m_panelTabs, m_projectRoot);
    connect(m_terminal, &TerminalPanel::terminalAdded, this, [this] {
        if (m_panelTabs) m_panelTabs->setCurrentWidget(m_terminal);
        if (m_panelWidget) m_panelWidget->show();
    });
    m_panelTabs->addTab(m_problems, QStringLiteral("Problems"));
    m_panelTabs->addTab(m_output, QStringLiteral("Output"));
    m_panelTabs->addTab(m_terminal, QStringLiteral("Terminal"));
    m_panelTabs->setCurrentWidget(m_problems);
    layout->addWidget(m_panelTabs, 1);

    m_termActions = new QWidget(m_panelWidget);
    auto *actionsLayout = new QHBoxLayout(m_termActions);
    actionsLayout->setContentsMargins(0, 0, 6, 0);
    actionsLayout->setSpacing(3);

    // VS Code-style split button: separate "+" and "▾" halves so the dropdown
    // arrow never overlaps the plus icon.
    auto *splitGroup = new QWidget(m_termActions);
    splitGroup->setObjectName(QStringLiteral("ideTermSplitGroup"));
    auto *groupLayout = new QHBoxLayout(splitGroup);
    groupLayout->setContentsMargins(0, 0, 0, 0);
    groupLayout->setSpacing(0);
    auto *newTerm = new QToolButton(splitGroup);
    newTerm->setObjectName(QStringLiteral("ideTermSplitMain"));
    newTerm->setIcon(iconFor(QStringLiteral("plus")));
    newTerm->setIconSize(QSize(14, 14));
    newTerm->setFixedSize(22, 22);
    newTerm->setAutoRaise(true);
    newTerm->setCursor(Qt::PointingHandCursor);
    newTerm->setToolTip(QStringLiteral("New Terminal"));
    connect(newTerm, &QToolButton::clicked, this, [this] { m_terminal->newTerminal(); });

    auto *termDrop = new QToolButton(splitGroup);
    termDrop->setObjectName(QStringLiteral("ideTermSplitArrow"));
    termDrop->setIcon(iconFor(QStringLiteral("chevron-down")));
    termDrop->setIconSize(QSize(11, 11));
    termDrop->setFixedSize(16, 22);
    termDrop->setAutoRaise(true);
    termDrop->setCursor(Qt::PointingHandCursor);
    termDrop->setPopupMode(QToolButton::InstantPopup);
    termDrop->setToolTip(QStringLiteral("Launch Profile…"));
    auto *profiles = new QMenu(termDrop);
    for (const QString &profile : m_terminal->profileNames()) {
        QAction *action = profiles->addAction(iconFor(QStringLiteral("terminal")),
                                              QStringLiteral("New %1 terminal").arg(profile));
        connect(action, &QAction::triggered, this, [this, profile] { m_terminal->newTerminal(profile); });
    }
    termDrop->setMenu(profiles);
    groupLayout->addWidget(newTerm);
    groupLayout->addWidget(termDrop);

    auto *splitTerm = new QToolButton(m_termActions);
    splitTerm->setObjectName(QStringLiteral("ideTermAction"));
    splitTerm->setIcon(iconFor(QStringLiteral("split")));
    splitTerm->setIconSize(QSize(14, 14));
    splitTerm->setFixedSize(24, 22);
    splitTerm->setAutoRaise(true);
    splitTerm->setCursor(Qt::PointingHandCursor);
    splitTerm->setToolTip(QStringLiteral("Split Terminal"));
    connect(splitTerm, &QToolButton::clicked, this, [this] { m_terminal->splitCurrent(); });

    auto *killTerm = new QToolButton(m_termActions);
    killTerm->setObjectName(QStringLiteral("ideTermAction"));
    killTerm->setIcon(iconFor(QStringLiteral("trash")));
    killTerm->setIconSize(QSize(14, 14));
    killTerm->setFixedSize(24, 22);
    killTerm->setAutoRaise(true);
    killTerm->setCursor(Qt::PointingHandCursor);
    killTerm->setToolTip(QStringLiteral("Kill Active Terminal"));
    connect(killTerm, &QToolButton::clicked, this, [this] { m_terminal->killCurrent(); });

    actionsLayout->addWidget(splitGroup);
    actionsLayout->addWidget(splitTerm);
    actionsLayout->addWidget(killTerm);
    m_panelTabs->setCornerWidget(m_termActions, Qt::TopRightCorner);
    const auto syncTermActions = [this] {
        if (m_termActions && m_panelTabs) m_termActions->setVisible(m_panelTabs->currentWidget() == m_terminal);
    };
    syncTermActions();
    connect(m_panelTabs, &QTabWidget::currentChanged, this, syncTermActions);

    m_workspaceSplit->addWidget(m_panelWidget);
}

void IdePage::buildStatusBar()
{
    auto *bar = new QWidget(this);
    m_statusBar = bar;
    bar->setObjectName(QStringLiteral("ideStatusBar"));
    bar->setFixedHeight(22);
    auto *layout = new QHBoxLayout(bar);
    layout->setContentsMargins(10, 0, 8, 0);
    layout->setSpacing(10);
    m_branchLabel = new QLabel(bar);
    m_branchLabel->setObjectName(QStringLiteral("branchLabel"));
    m_problemsLabel = new QLabel(bar);
    m_problemsLabel->setObjectName(QStringLiteral("ideProblemsStatus"));
    m_problemsLabel->setCursor(Qt::PointingHandCursor);
    m_taskStatusLabel = new QLabel(bar);
    m_taskStatusLabel->setObjectName(QStringLiteral("ideTaskStatus"));
    m_languageLabel = new QLabel(bar);
    m_languageLabel->setObjectName(QStringLiteral("ideLanguageStatus"));
    m_languageInstallHint = new QToolButton(bar);
    m_languageInstallHint->setObjectName(QStringLiteral("ideLanguageInstallHint"));
    m_languageInstallHint->setCursor(Qt::PointingHandCursor);
    m_languageInstallHint->setAutoRaise(true);
    m_languageInstallHint->setFocusPolicy(Qt::NoFocus);
    m_languageInstallHint->hide();
    connect(m_languageInstallHint, &QToolButton::clicked, this, [this] {
        if (!m_extHost) return;
        auto *ed = activeEditor();
        if (!ed) return;
        const ExtensionCatalogEntry *entry = m_extHost->suggestionForFile(ed->filePath(), ed->toPlainText().left(8192));
        if (entry && !m_extHost->isInstalled(entry->id)) showExtensionSuggestion(*entry);
    });
    m_cursorLabel = new QLabel(bar);
    m_cursorLabel->setObjectName(QStringLiteral("ideCursorStatus"));
    layout->addWidget(m_branchLabel);
    layout->addWidget(m_problemsLabel);
    layout->addStretch(1);
    layout->addWidget(m_taskStatusLabel);
    layout->addWidget(m_cursorLabel);
    layout->addWidget(m_languageInstallHint);
    layout->addWidget(m_languageLabel);
}

void IdePage::setupShortcuts()
{
    auto add = [this](const QKeySequence &seq, const std::function<void()> &fn) {
        auto *shortcut = new QShortcut(seq, this);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, this, fn);
        return shortcut;
    };
    add(QKeySequence(QStringLiteral("Ctrl+Shift+P")), [this] { showPalette(); });
    add(QKeySequence(QStringLiteral("Ctrl+P")), [this] { showQuickOpen(); });
    add(QKeySequence(QStringLiteral("Ctrl+Shift+O")), [this] { showSymbols(); });
    add(QKeySequence(Qt::Key_F12), [this] { goToDefinition(); });
    add(QKeySequence(QKeySequence::Save), [this] { saveCurrentTab(); });
    add(QKeySequence(QStringLiteral("Ctrl+Shift+S")), [this] { saveAsCurrentTab(); });
    add(QKeySequence(QKeySequence::Close), [this] { closeActiveTab(); });
    add(QKeySequence(QKeySequence::NextChild), [this] { switchEditorTab(1); });
    add(QKeySequence(QKeySequence::PreviousChild), [this] { switchEditorTab(-1); });
    add(QKeySequence(QStringLiteral("Ctrl+B")), [this] { toggleSidebar(); });
    add(QKeySequence(QStringLiteral("Ctrl+J")), [this] { togglePanel(); });
    add(QKeySequence(QStringLiteral("Ctrl+Alt+B")), [this] { toggleAiChatPanel(); });
    add(QKeySequence(QStringLiteral("Ctrl+`")), [this] { showTerminal(); });
    add(QKeySequence(QStringLiteral("Ctrl+,")), [this] { showSettings(); });
    add(QKeySequence(QStringLiteral("Ctrl+Shift+F")), [this] { showSearchPanel(); });
    add(QKeySequence(QStringLiteral("Ctrl+Shift+G")), [this] { showSourceControl(); });
    add(QKeySequence(QStringLiteral("Ctrl+Shift+E")), [this] { showActivityPage(0); });
    add(QKeySequence(QStringLiteral("Ctrl+Shift+X")), [this] { showExtensionsPanel(); });
    add(QKeySequence(QStringLiteral("Ctrl+N")), [this] { newFileHere(); });
    add(QKeySequence(QStringLiteral("Ctrl+Shift+N")), [this] { newFolderHere(); });
    add(QKeySequence(QStringLiteral("Ctrl+=")), [this] { zoomTextIn(); });
    add(QKeySequence(QStringLiteral("Ctrl++")), [this] { zoomTextIn(); });
    add(QKeySequence(QStringLiteral("Ctrl+-")), [this] { zoomTextOut(); });
    add(QKeySequence(QStringLiteral("Ctrl+0")), [this] { resetZoom(); });
    add(QKeySequence(QStringLiteral("Ctrl+Shift+L")), [this] { goToLine(); });
    add(QKeySequence::Find, [this] { if (CodeEditor *ed = activeEditor()) ed->showFindWidget(false); });
    add(QKeySequence(QStringLiteral("Ctrl+H")), [this] { if (CodeEditor *ed = activeEditor()) ed->showFindWidget(true); });
    add(QKeySequence(Qt::Key_F3), [this] { if (CodeEditor *ed = activeEditor()) ed->findNext(); });
    add(QKeySequence(QStringLiteral("Shift+F3")), [this] { if (CodeEditor *ed = activeEditor()) ed->findPrevious(); });
    add(QKeySequence(QStringLiteral("Ctrl+/")), [this] { if (CodeEditor *ed = activeEditor()) ed->toggleLineComment(); });
    add(QKeySequence(QStringLiteral("Shift+Alt+A")), [this] { if (CodeEditor *ed = activeEditor()) ed->toggleBlockComment(); });
    add(QKeySequence(QStringLiteral("Shift+Alt+Down")), [this] { if (CodeEditor *ed = activeEditor()) ed->duplicateSelection(true); });
    add(QKeySequence(QStringLiteral("Shift+Alt+Up")), [this] { if (CodeEditor *ed = activeEditor()) ed->duplicateSelection(false); });
    add(QKeySequence(QStringLiteral("Alt+Down")), [this] { if (CodeEditor *ed = activeEditor()) ed->moveLines(true); });
    add(QKeySequence(QStringLiteral("Alt+Up")), [this] { if (CodeEditor *ed = activeEditor()) ed->moveLines(false); });
    add(QKeySequence(QStringLiteral("Ctrl+Shift+K")), [this] { if (CodeEditor *ed = activeEditor()) ed->deleteLines(); });
    add(QKeySequence(QStringLiteral("Ctrl+Return")), [this] { if (CodeEditor *ed = activeEditor()) ed->insertLineBelow(); });
    add(QKeySequence(QStringLiteral("Ctrl+Shift+Return")), [this] { if (CodeEditor *ed = activeEditor()) ed->insertLineAbove(); });
    add(QKeySequence(QStringLiteral("Ctrl+Shift+\\")), [this] { if (CodeEditor *ed = activeEditor()) ed->goToMatchingBracket(); });
    add(QKeySequence(QKeyCombination(Qt::CTRL | Qt::SHIFT, Qt::Key_BracketLeft)),
        [this] { if (CodeEditor *ed = activeEditor()) ed->foldAtCursor(); });
    add(QKeySequence(QKeyCombination(Qt::CTRL | Qt::SHIFT, Qt::Key_BracketRight)),
        [this] { if (CodeEditor *ed = activeEditor()) ed->unfoldAtCursor(); });
    add(QKeySequence(QKeyCombination(Qt::SHIFT | Qt::ALT, Qt::Key_Right)),
        [this] { if (CodeEditor *ed = activeEditor()) ed->expandSelection(); });
    add(QKeySequence(QKeyCombination(Qt::SHIFT | Qt::ALT, Qt::Key_Left)),
        [this] { if (CodeEditor *ed = activeEditor()) ed->shrinkSelection(); });
    add(QKeySequence(Qt::Key_F5), [this] { runTask(); });
    add(QKeySequence(QStringLiteral("Ctrl+Alt+N")), [this] { runActiveFile(); });
    add(QKeySequence(QStringLiteral("Ctrl+Shift+I")), [this] { emit backRequested(); });
}

void IdePage::setupConnections()
{
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this](const QString &) { updateTheme(); });
    connect(m_problems, &ProblemsPanel::openDiagnostic, this,
            [this](const QString &f, int ln, int col) { openPathAt(f, ln, col); });
    connect(m_problems, &ProblemsPanel::countChanged, this, [this](int n) {
        if (m_problemsLabel) m_problemsLabel->setText(n > 0 ? QStringLiteral("⚠ %1").arg(n) : QString());
        updateStatusBar();
    });
    connect(m_problems, &ProblemsPanel::reanalyzeRequested, this, &IdePage::analyzeActiveFile);
    connect(m_problems, &ProblemsPanel::fixAllWithAgentRequested, this,
            [this](const QList<Diagnostic> &items) { sendProblemsToAgent(items); });
    connect(m_servers, &LspServerManager::diagnostics, this, &IdePage::onLspDiagnostics);
    if (m_diagnostics) {
        connect(m_diagnostics, &BuiltInDiagnostics::diagnosticsReady, this,
                [this](const QString &file, const QList<QJsonObject> &items) {
                    onLspDiagnostics(QUrl::fromLocalFile(file).toString(), items);
                });
    }
    if (m_codeRunner) {
        connect(m_codeRunner, &CodeRunner::started, this, [this](const QString &) {
            if (m_output) m_output->setRunningStatus(true, QStringLiteral("Running…"));
            if (m_taskStatusLabel) m_taskStatusLabel->setText(QStringLiteral("Running code…"));
        });
        connect(m_codeRunner, &CodeRunner::output, this, [this](const QString &text, bool isErr) {
            if (!m_output) return;
            if (isErr) m_output->appendError(QStringLiteral("Run"), text);
            else m_output->append(QStringLiteral("Run"), text);
        });
        connect(m_codeRunner, &CodeRunner::finished, this, [this](bool ok, int code, qint64 ms) {
            const QString summary = QStringLiteral("[Done] exited with code=%1 in %2 ms\n").arg(code).arg(ms);
            if (m_output) {
                if (ok) m_output->append(QStringLiteral("Run"), summary);
                else m_output->appendError(QStringLiteral("Run"), summary);
                m_output->setRunningStatus(false, QStringLiteral("Exit %1 · %2 ms").arg(code).arg(ms));
            }
            if (m_taskStatusLabel) m_taskStatusLabel->clear();
        });
        connect(m_codeRunner, &CodeRunner::diagnosticsParsed, this,
                [this](const QString &file, const QList<QJsonObject> &items) {
                    onLspDiagnostics(QUrl::fromLocalFile(file).toString(), items);
                });
    }
    connect(m_servers, &LspServerManager::serverError, this, [this](const QString &text) {
        if (m_output) m_output->append(QStringLiteral("lsp"), text);
    });
    connect(m_servers, &LspServerManager::definitionTarget, this,
            [this](const QString &f, int ln, int col) { openPathAt(f, ln, col); });
    connect(m_servers, &LspServerManager::hoverResult, this, &IdePage::onHoverResult);
    connect(m_palette, &CommandPalette::openFilePicked, this, &IdePage::openFilePath);
    connect(m_palette, &CommandPalette::symbolPicked, this, [this](const QString &symbol) {
        CodeEditor *ed = activeEditor();
        if (!ed || symbol.isEmpty()) return;
        if (ed->find(symbol)) {
            ed->setFocus();
            ed->centerCursor();
        } else {
            QTextCursor c = ed->textCursor();
            c.movePosition(QTextCursor::Start);
            ed->setTextCursor(c);
            if (ed->find(symbol)) ed->centerCursor();
            ed->setFocus();
        }
    });
    connect(m_extHost, &ZedExtensionHost::installed, this, [this](const QString &id) {
        if (m_output) m_output->append(QStringLiteral("extensions"), QStringLiteral("installed ") + id);
        reloadExtensionContributions();
        updateStatusBar();
        if (m_extToast && m_extToast->currentId() == id) m_extToast->showSuccess(id);
    });
    connect(m_extHost, &ZedExtensionHost::uninstalled, this, [this](const QString &id) {
        if (m_output) m_output->append(QStringLiteral("extensions"), QStringLiteral("uninstalled ") + id);
        reloadExtensionContributions();
    });
    connect(m_extHost, &ZedExtensionHost::installError, this, [this](const QString &id, const QString &error) {
        if (m_output) m_output->append(QStringLiteral("extensions"), id + QStringLiteral(": ") + error);
        if (m_extToast && m_extToast->isInstalling() && id == m_extToast->currentId())
            m_extToast->showError(id, error);
    });
    connect(m_extHost, &ZedExtensionHost::installStarted, this, [this](const QString &id) {
        if (m_output) m_output->append(QStringLiteral("extensions"), QStringLiteral("installing ") + id);
    });
    connect(m_extHost, &ZedExtensionHost::installProgress, this,
            [this](const QString &id, int percent, const QString &stage) {
                if (m_extToast && m_extToast->isInstalling() && id == m_extToast->currentId())
                    m_extToast->showProgress(id, percent, stage);
            });
    connect(m_extHost, &ZedExtensionHost::contributionsChanged, this,
            [this] { updateAiChatAvailability(); });
    connect(m_tasks, &TaskRunner::output, this, [this](const QString &text) {
        if (m_output) m_output->append(QStringLiteral("tasks"), text);
    });
    connect(m_tasks, &TaskRunner::finished, this, [this](bool ok) {
        if (m_taskStatusLabel) m_taskStatusLabel->setText(ok ? QString() : QStringLiteral("Task failed"));
        if (m_output) m_output->append(QStringLiteral("tasks"), ok ? QStringLiteral("[task finished]") : QStringLiteral("[task failed]"));
    });
    connect(m_dap, &DapClient::output, this, [this](const QString &text) {
        if (m_output) m_output->append(QStringLiteral("debug"), text);
    });
    connect(m_dap, &DapClient::stopped, this, [this](const QString &reason) {
        if (m_output) m_output->append(QStringLiteral("debug"), QStringLiteral("stopped: ") + reason);
    });
    connect(m_dap, &DapClient::terminated, this, [this] {
        if (m_output) m_output->append(QStringLiteral("debug"), QStringLiteral("debug session terminated"));
    });
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString &) {
        if (m_settings->setting(QStringLiteral("git.autorefresh"), true).toBool()) refreshGitStatusMap();
    });
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget *, QWidget *) {
        if (m_settings->filesAutoSave() == QStringLiteral("onFocusChange")) saveDirtyEditors();
    });
    connect(qApp, &QApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationInactive) {
            const QString mode = m_settings->filesAutoSave();
            if (mode == QStringLiteral("onWindowChange") || mode == QStringLiteral("onFocusChange"))
                saveDirtyEditors();
        }
    });
}

void IdePage::updateTheme()
{
    const QString sheet = ThemeManager::instance().styleSheet(m_uiDelta);
    setStyleSheet(sheet);
    setPalette(ThemeManager::instance().palette());
    for (CodeEditor *ed : openEditors()) ed->retheme();
    if (m_settingsEditor) m_settingsEditor->retheme();
    for (QToolButton *button : m_activityButtons) {
        switch (button->property("idePageIndex").toInt()) {
        case 0: button->setIcon(iconFor(QStringLiteral("explorer"))); break;
        case 1: button->setIcon(iconFor(QStringLiteral("search"))); break;
        case 2: button->setIcon(iconFor(QStringLiteral("git"))); break;
        case 3: button->setIcon(iconFor(QStringLiteral("extensions"))); break;
        default: break;
        }
    }
    if (m_aiChatActivity) m_aiChatActivity->setIcon(iconFor(QStringLiteral("sparkles")));
    if (m_problemsActivity) m_problemsActivity->setIcon(iconFor(QStringLiteral("problems")));
    if (m_accountActivity) m_accountActivity->setIcon(iconFor(QStringLiteral("user")));
    if (m_settingsActivity) m_settingsActivity->setIcon(iconFor(QStringLiteral("settings")));
    if (m_settingsEditor) {
        if (QTabWidget *owner = paneForWidget(m_settingsEditor)) {
            const int idx = owner->indexOf(m_settingsEditor);
            if (idx >= 0) owner->setTabIcon(idx, iconFor(QStringLiteral("settings")));
        }
    }
    updateLayoutToggleStates();
    updateBreadcrumb();
    updateStatusBar();
    updateScmBadge(m_git ? m_git->changeCount() : 0);
}

void IdePage::setAccountInfo(const QString &name, const QString &detail, bool signedIn)
{
    m_accountSignedIn = signedIn;
    m_accountName = name;
    m_accountDetail = detail;
    if (m_accountButton) {
        m_accountButton->setText(signedIn ? (name.isEmpty() ? QStringLiteral("Account") : name)
                                          : QStringLiteral("Sign in"));
        m_accountButton->setToolTip(detail.isEmpty()
                                        ? (signedIn ? QStringLiteral("Account menu: settings and appearance")
                                                    : QStringLiteral("Account menu: sign in, settings and appearance"))
                                        : detail);
    }
    if (m_accountActivity) {
        m_accountActivity->setToolTip(signedIn
            ? QStringLiteral("Account: %1 · Settings").arg(name.isEmpty() ? QStringLiteral("Signed in") : name)
            : QStringLiteral("Accounts & Settings"));
    }
    if (m_settingsEditor) m_settingsEditor->setAccountInfo(name, detail, signedIn);
}

void IdePage::setAccountButtonText(const QString &text, const QString &tooltip)
{
    if (!m_accountButton) return;
    m_accountButton->setText(text);
    m_accountButton->setToolTip(tooltip);
}

void IdePage::showAccountMenu()
{
    if (!m_accountButton || !m_accountMenu) return;
    m_accountMenu->clear();
    const QString display = m_accountSignedIn
        ? (m_accountName.trimmed().isEmpty() ? QStringLiteral("LazyCoder Account") : m_accountName.trimmed())
        : QStringLiteral("Not signed in");
    QAction *header = m_accountMenu->addAction(display);
    header->setObjectName(QStringLiteral("accountMenuHeaderAction"));
    header->setEnabled(false);
    if (m_accountSignedIn && !m_accountDetail.trimmed().isEmpty()) {
        QAction *detail = m_accountMenu->addAction(m_accountDetail.trimmed());
        detail->setEnabled(false);
    }
    m_accountMenu->addSeparator();
    if (m_accountSignedIn) {
        QAction *manage = m_accountMenu->addAction(QStringLiteral("Manage Account"));
        manage->setObjectName(QStringLiteral("accountMenuManageAccountAction"));
        connect(manage, &QAction::triggered, this,
                [this] { showSettingsCategory(QStringLiteral("accounts")); });
    } else {
        QAction *signIn = m_accountMenu->addAction(QStringLiteral("Sign in…"));
        signIn->setObjectName(QStringLiteral("accountMenuSignInAction"));
        connect(signIn, &QAction::triggered, this, &IdePage::signInRequested);
    }
    QAction *settings = m_accountMenu->addAction(QStringLiteral("Settings…"));
    settings->setObjectName(QStringLiteral("accountMenuSettingsAction"));
    connect(settings, &QAction::triggered, this, &IdePage::showSettings);

    QMenu *appearance = m_accountMenu->addMenu(QStringLiteral("Appearance"));
    appearance->setObjectName(QStringLiteral("accountMenuAppearanceMenu"));
    appearance->menuAction()->setObjectName(QStringLiteral("accountMenuAppearanceMenu"));
    const QString currentTheme = m_settings ? m_settings->theme() : ThemeManager::instance().themeId();
    for (const ThemeDefinition &theme : ThemeRegistry::instance().all()) {
        QAction *themeAction = appearance->addAction(theme.name);
        themeAction->setObjectName(QStringLiteral("accountMenuTheme_") + theme.id);
        themeAction->setCheckable(true);
        themeAction->setChecked(theme.id == currentTheme);
        connect(themeAction, &QAction::triggered, this, [this, id = theme.id] {
            if (!m_settings) return;
            m_settings->setTheme(id);
            m_settings->setSetting(QStringLiteral("workbench.colorTheme"), id);
            applyTheme(id);
            if (m_settingsEditor) m_settingsEditor->refresh();
            updateTheme();
        });
    }
    appearance->addSeparator();
    QAction *appearanceSettings = appearance->addAction(QStringLiteral("Appearance Settings…"));
    appearanceSettings->setObjectName(QStringLiteral("accountMenuAppearanceSettingsAction"));
    connect(appearanceSettings, &QAction::triggered, this,
            [this] { showSettingsCategory(QStringLiteral("accounts")); });

    if (m_accountSignedIn) {
        m_accountMenu->addSeparator();
        QAction *signOut = m_accountMenu->addAction(QStringLiteral("Sign Out"));
        signOut->setObjectName(QStringLiteral("accountMenuSignOutAction"));
        connect(signOut, &QAction::triggered, this, &IdePage::signOutRequested);
    }
    m_accountMenu->adjustSize();
    const QPoint pos = m_accountButton->mapToGlobal(
        QPoint(m_accountButton->width() - m_accountMenu->sizeHint().width(),
               m_accountButton->height() + 4));
    m_accountMenu->popup(pos);
}

void IdePage::updateLayoutToggleStates()
{
    const auto sync = [this](QToolButton *button, bool visible, const QString &baseIcon) {
        if (!button) return;
        QSignalBlocker blocker(button);
        button->setChecked(visible);
        button->setIcon(iconFor(visible ? baseIcon + QStringLiteral("-filled") : baseIcon));
    };
    sync(m_toggleSidebarButton, m_sideWrap && !m_sideWrap->isHidden(), QStringLiteral("layout-left"));
    sync(m_togglePanelButton, m_panelWidget && !m_panelWidget->isHidden(), QStringLiteral("layout-bottom"));
    sync(m_toggleSecondaryButton, m_aiChatDock && !m_aiChatDock->isHidden(), QStringLiteral("layout-right"));
}

void IdePage::updateWorkspaceLabelGeometry()
{
    if (!m_topBar || !m_workspaceLabel) return;
    const QString full = m_workspaceLabel->property("fullWorkspaceText").toString();
    const int maxWidth = qMax(80, m_topBar->width() / 2);
    const QFontMetrics metrics(m_workspaceLabel->font());
    const int width = qMin(maxWidth, metrics.horizontalAdvance(full) + 24);
    m_workspaceLabel->setText(metrics.elidedText(full, Qt::ElideRight, qMax(20, width - 8)));
    m_workspaceLabel->setGeometry((m_topBar->width() - width) / 2, 0, width, m_topBar->height());
    m_workspaceLabel->raise();
}

void IdePage::focusWorkbench()
{
    if (CodeEditor *ed = activeEditor()) {
        ed->setFocus(Qt::OtherFocusReason);
        return;
    }
    setFocus(Qt::OtherFocusReason);
}

void IdePage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    updateWorkspaceLabelGeometry();
    updateLayoutToggleStates();
    updateTheme();
    updateBreadcrumb();
    updateStatusBar();
    if (m_fsModel && m_explorer && !m_projectRoot.isEmpty())
        hideDotGitRows(m_fsModel->index(m_projectRoot));
}

void IdePage::openFolder()
{
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Open Folder"),
        m_projectRoot.isEmpty() || !QDir(m_projectRoot).exists() ? QDir::homePath() : m_projectRoot,
        QFileDialog::ShowDirsOnly);
    if (!dir.isEmpty()) openFolderPath(dir);
}

void IdePage::openFolderPath(const QString &dir)
{
    if (dir.isEmpty()) return;
    const QString cleaned = QDir::cleanPath(dir);
    if (!QDir(cleaned).exists()) return;
    const QString previousRoot = m_projectRoot;
    const bool switchingFolder = !previousRoot.isEmpty() && previousRoot != cleaned;
    if (switchingFolder && !m_restoringSession) {
        saveProjectSession(previousRoot);
        if (m_problems) m_problems->clearAll();
        closeAllEditorTabs();
    }
    m_projectRoot = cleaned;
    m_settings->setLastFolder(m_projectRoot);
    if (m_settingsEditor) m_settingsEditor->setWorkspace(m_projectRoot);
    if (m_workspaceLabel) {
        const QString folderName = QFileInfo(m_projectRoot).fileName().isEmpty()
            ? m_projectRoot : QFileInfo(m_projectRoot).fileName();
        m_workspaceLabel->setProperty("fullWorkspaceText", folderName);
        m_workspaceLabel->setToolTip(QDir::toNativeSeparators(m_projectRoot));
        updateWorkspaceLabelGeometry();
    }
    if (m_sideWrap) m_sideWrap->show();
    updateLayoutToggleStates();
    if (m_activityButtons.isEmpty() == false) showActivityPage(m_sidebar ? m_sidebar->currentIndex() : 0);
    if (m_terminal) m_terminal->setWorkingDirectory(m_projectRoot);
    const QStringList watched = m_watcher->directories();
    for (const QString &old : watched) {
        if (old != m_projectRoot) m_watcher->removePath(old);
    }
    if (!m_watcher->directories().contains(m_projectRoot)) m_watcher->addPath(m_projectRoot);

    QProcess git;
    git.setProcessEnvironment(ChildEnv::sanitized());
    git.setWorkingDirectory(m_projectRoot);
    git.start(QStringLiteral("git"), {QStringLiteral("branch"), QStringLiteral("--show-current")});
    if (git.waitForFinished(5000) && git.exitCode() == 0) {
        const QString branch = QString::fromUtf8(git.readAllStandardOutput()).trimmed();
        if (m_branchLabel)
            m_branchLabel->setText(branch.isEmpty() ? QFileInfo(m_projectRoot).fileName()
                                                    : QStringLiteral("⎇ ") + branch);
    } else if (m_branchLabel) {
        m_branchLabel->setText(QFileInfo(m_projectRoot).fileName());
    }

    if (m_fsModel) m_fsModel->setRootPath(m_projectRoot);
    if (m_explorer) m_explorer->setRootIndex(m_fsModel->index(m_projectRoot));
    QTimer::singleShot(0, this, [this] {
        if (m_fsModel && m_explorer) hideDotGitRows(m_fsModel->index(m_projectRoot));
    });
    if (m_search) m_search->setRoot(m_projectRoot);
    if (m_problems) m_problems->setWorkspaceRoot(m_projectRoot);
    if (m_timeline) {
        m_timeline->setRoot(m_projectRoot);
        m_timeline->refresh();
    }
    if (m_artifactPanel) {
        m_artifactPanel->setRoot(m_projectRoot);
        m_artifactPanel->refresh();
    }
    if (m_worktreePanel) m_worktreePanel->setRepositoryPath(m_projectRoot);
    if (m_git) {
        m_git->setRoot(m_projectRoot);
        m_git->refresh();
        updateScmBadge(m_git->changeCount());
    }
    refreshGitStatusMap();
    loadTasks();
    if (m_welcome) m_welcome->setRecent(m_settings->recentFolders());
    if (switchingFolder && !m_restoringSession)
        restoreProjectSession(m_projectRoot);
    updateStatusBar();
    updateAiChatAvailability();
    emit workspaceRootChanged(m_projectRoot);
}

void IdePage::closeFolder()
{
    if (!m_projectRoot.isEmpty()) saveProjectSession(m_projectRoot);
    m_projectRoot.clear();
    if (m_problems) m_problems->clearAll();
    if (m_settings) m_settings->setLastFolder(QString());
    if (m_workspaceLabel) {
        m_workspaceLabel->setProperty("fullWorkspaceText", QStringLiteral("No Folder Opened"));
        m_workspaceLabel->setToolTip(QStringLiteral("No folder opened"));
        updateWorkspaceLabelGeometry();
    }
    if (m_watcher) {
        const QStringList watched = m_watcher->directories();
        if (!watched.isEmpty()) m_watcher->removePaths(watched);
    }
    if (m_fsModel) m_fsModel->setRootPath(QDir::rootPath());
    if (m_explorer) m_explorer->setRootIndex(QModelIndex());
    if (m_search) m_search->setRoot(QString());
    if (m_terminal) m_terminal->setWorkingDirectory(QString());
    if (m_git) {
        m_git->setRoot(QString());
        m_git->refresh();
        updateScmBadge(0);
    }
    if (m_timeline) {
        m_timeline->setRoot(QString());
        m_timeline->refresh();
    }
    if (m_artifactPanel) {
        m_artifactPanel->setRoot(QString());
        m_artifactPanel->refresh();
    }
    if (m_worktreePanel) m_worktreePanel->setRepositoryPath(QString());
    if (m_branchLabel) m_branchLabel->clear();
    if (m_extToast) m_extToast->hide();
    if (m_aiChatDock) setAiChatPanelVisible(false);
    updateAiChatAvailability();
    if (m_sideWrap) m_sideWrap->hide();
    closeAllEditorTabs();
    if (m_welcome) m_welcome->setRecent(m_settings ? m_settings->recentFolders() : QStringList());
    updateLayoutToggleStates();
    updateBreadcrumb();
    updateStatusBar();
    emit workspaceRootChanged(QString());
}

void IdePage::openFile(const QModelIndex &index)
{
    if (!index.isValid() || !m_fsModel) return;
    if (m_fsModel->isDir(index)) return;
    openFilePath(m_fsModel->filePath(index));
}

void IdePage::openFilePath(const QString &path)
{
    if (!QFileInfo(path).isFile()) return;
    const QString normalizedPath = QFileInfo(path).absoluteFilePath();
    QTabWidget *targetPane = paneForNextFile();
    for (CodeEditor *existing : openEditors()) {
        if (QFileInfo(existing->filePath()).absoluteFilePath() != normalizedPath) continue;
        if (QTabWidget *pane = paneForWidget(existing)) {
            if (pane == targetPane) {
                pane->setCurrentWidget(existing);
                pane->setFocus(Qt::OtherFocusReason);
                m_activeEditorPane = pane;
                updateBreadcrumb();
                updateStatusBar();
                return;
            }
        }
        break;
    }
    for (QTabWidget *pane : m_editorPanes) {
        if (!pane) continue;
        for (int i = 0; i < pane->count(); ++i) {
            QWidget *widget = pane->widget(i);
            if (!widget || qobject_cast<CodeEditor *>(widget)) continue;
            if (widget->property("ideFilePath").toString() != normalizedPath) continue;
            pane->setCurrentWidget(widget);
            m_activeEditorPane = pane;
            updateBreadcrumb();
            updateStatusBar();
            return;
        }
    }
    QTabWidget *pane = targetPane;
    if (!pane) pane = activeEditorPane();
    if (!pane) return;

    const QString name = QFileInfo(path).fileName();
    if (shouldOpenWithFileViewer(normalizedPath)) {
        QWidget *viewer = lazycoder::makeFilePreview(normalizedPath, pane);
        if (!viewer) return;
        dropWelcome();
        viewer->setProperty("ideFilePath", normalizedPath);
        viewer->setProperty("ideFilePreview", true);
        if (auto *fileViewer = qobject_cast<lazycoder::FileViewer *>(viewer)) {
            connect(fileViewer, &lazycoder::FileViewer::toastRequested, this,
                    [this](const QString &message, bool) {
                        if (!message.isEmpty()) emit statusMessage(message);
                    });
        }
        const int tabIndex = pane->addTab(viewer, FileIcons::iconForFile(name), name);
        pane->setTabToolTip(tabIndex, normalizedPath);
        pane->setCurrentWidget(viewer);
        m_activeEditorPane = pane;
        updateBreadcrumb();
        updateStatusBar();
        return;
    }

    auto *ed = new CodeEditor(path, pane);
    if (!ed->load(path)) {
        delete ed;
        return;
    }
    dropWelcome();
    applyEditorSettingsTo(ed);
    ed->setSnippetStore(m_snippets);
    ed->viewport()->setMouseTracking(true);
    ed->setAcceptDrops(true);
    ed->viewport()->setAcceptDrops(true);
    ed->installEventFilter(this);
    ed->viewport()->installEventFilter(this);
    const int tabIndex = pane->addTab(ed, FileIcons::iconForFile(name), name);
    pane->setTabToolTip(tabIndex, path);
    pane->setCurrentWidget(ed);
    m_activeEditorPane = pane;
    bool documentAlreadyTracked = false;
    for (CodeEditor *other : openEditors())
        if (other != ed && other->filePath() == path) documentAlreadyTracked = true;
    const bool lspTrackable = !ed->isLargeFile();
    if (lspTrackable && !documentAlreadyTracked && m_servers)
        m_servers->trackDocument(path, ed->toPlainText());
    ed->setLsp(lspTrackable ? m_servers : nullptr);
    if (m_servers) {
        connect(m_servers, &LspServerManager::completionResult, ed,
                [ed](int reqId, const QString &, const QList<QJsonObject> &items) {
                    ed->showCompletions(reqId, items);
                });
    }
    connect(ed, &QPlainTextEdit::textChanged, this, [this, ed, lspTrackable] {
        if (lspTrackable && !ed->filePath().isEmpty() && m_servers)
            m_servers->changeDocument(ed->filePath(), ed->toPlainText());
        if (m_settings->filesAutoSave() == QStringLiteral("afterDelay")) m_autoSaveTimer->start();
        if (m_recoveryTimer) m_recoveryTimer->start();
        if (m_diagTimer) m_diagTimer->start();
        maybeSuggestExtension(ed->filePath(), ed);
    });
    if (m_diagnostics && !ed->isLargeFile())
        m_diagnostics->analyzeFile(path, ed->toPlainText(), true);
    connect(ed, &CodeEditor::zoomRequested, this, [this](int delta) {
        if (delta > 0) zoomTextIn();
        else zoomTextOut();
    });
    connect(ed, &CodeEditor::dirtyChanged, this, [this, ed](bool dirty) {
        QTabWidget *owner = paneForWidget(ed);
        if (!owner) return;
        const int index = owner->indexOf(ed);
        if (index < 0) return;
        QString title = owner->tabText(index);
        if (dirty && !title.endsWith(QLatin1Char('*'))) owner->setTabText(index, title + QLatin1Char('*'));
        else if (!dirty && title.endsWith(QLatin1Char('*'))) owner->setTabText(index, title.chopped(1));
        if (dirty) {
            if (m_recoveryTimer) m_recoveryTimer->start();
        } else if (!ed->filePath().isEmpty()) {
            lazycoder::EditorRecovery::remove(lazycoder::EditorRecovery::directory(), ed->filePath());
        }
    });
    connect(ed, &QPlainTextEdit::cursorPositionChanged, this, [this, pane] {
        m_activeEditorPane = pane;
        updateBreadcrumb();
        updateStatusBar();
    });
    updateBreadcrumb();
    updateStatusBar();
    maybeSuggestExtension(path, ed);
}

void IdePage::openPathAt(const QString &file, int line, int column)
{
    if (file.isEmpty()) return;
    openFilePath(file);
    CodeEditor *ed = activeEditor();
    if (!ed || QFileInfo(ed->filePath()).absoluteFilePath() != QFileInfo(file).absoluteFilePath()) return;
    QTextCursor c = ed->textCursor();
    c.movePosition(QTextCursor::Start);
    c.movePosition(QTextCursor::Down, QTextCursor::MoveAnchor, qMax(0, line - 1));
    c.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, qMax(0, column - 1));
    ed->setTextCursor(c);
    ed->ensureCursorVisible();
    ed->setFocus();
    updateStatusBar();
}

void IdePage::configureEditorPane(QTabWidget *pane, bool primary)
{
    if (!pane) return;
    pane->setObjectName(primary ? QStringLiteral("editorTabs")
                                : QStringLiteral("editorTabs_%1").arg(m_editorPanes.size() + 1));
    pane->setProperty("editorPane", true);
    pane->setAttribute(Qt::WA_StyledBackground, true);
    pane->setDocumentMode(true);
    pane->setTabsClosable(true);
    pane->setMovable(true);
    pane->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    configureEditorTabBar(pane);
    m_editorPanes.append(pane);
    auto *corner = new QWidget(pane);
    corner->setObjectName(QStringLiteral("editorCornerActions"));
    corner->setAttribute(Qt::WA_StyledBackground, true);
    auto *cornerLayout = new QHBoxLayout(corner);
    cornerLayout->setContentsMargins(0, 0, 4, 0);
    cornerLayout->setSpacing(0);
    auto makeAction = [corner, cornerLayout](const QString &iconName, const QString &tip) {
        auto *button = new QToolButton(corner);
        button->setObjectName(QStringLiteral("editorActionButton"));
        button->setIcon(iconFor(iconName));
        button->setIconSize(QSize(16, 16));
        button->setFixedSize(26, 26);
        button->setAutoRaise(true);
        button->setFocusPolicy(Qt::NoFocus);
        button->setCursor(Qt::PointingHandCursor);
        button->setToolTip(tip);
        cornerLayout->addWidget(button);
        return button;
    };
    auto *runButton = makeAction(QStringLiteral("play"), QStringLiteral("Run Code (Ctrl+Alt+N)"));
    runButton->setObjectName(QStringLiteral("editorRunButton"));
    if (primary) m_runButton = runButton;
    connect(runButton, &QToolButton::clicked, this, [this, pane] {
        if (pane != activeEditorPane()) m_activeEditorPane = pane;
        runActiveFile();
    });
    auto *splitButton = makeAction(QStringLiteral("split"), QStringLiteral("Split Editor Right"));
    connect(splitButton, &QToolButton::clicked, this, [this, pane] {
        if (pane != activeEditorPane()) m_activeEditorPane = pane;
        splitEditor();
    });
    auto *moreButton = makeAction(QStringLiteral("more"), QStringLiteral("More Actions..."));
    auto *moreMenu = new QMenu(moreButton);
    moreMenu->addAction(QStringLiteral("Split Editor Right"), this, &IdePage::splitEditor);
    moreMenu->addAction(QStringLiteral("Close All Tabs"), this, &IdePage::closeAllEditorTabs);
    if (!primary) {
        moreMenu->addSeparator();
        moreMenu->addAction(QStringLiteral("Close Editor Group"), this, [this, pane] { closeEditorPane(pane); });
    }
    moreButton->setMenu(moreMenu);
    moreButton->setPopupMode(QToolButton::InstantPopup);
    if (!primary) {
        auto *closePane = makeAction(QStringLiteral("close"), QStringLiteral("Close Editor Group"));
        connect(closePane, &QToolButton::clicked, this, [this, pane] { closeEditorPane(pane); });
    }
    pane->setCornerWidget(corner, Qt::TopRightCorner);
    if (!m_activeEditorPane) m_activeEditorPane = pane;
    connect(pane, &QTabWidget::currentChanged, this, [this, pane] {
        m_activeEditorPane = pane;
        updateBreadcrumb();
        updateStatusBar();
        if (auto *ed = qobject_cast<CodeEditor *>(pane->currentWidget()))
            maybeSuggestExtension(ed->filePath(), ed);
    });
    connect(pane, &QTabWidget::tabCloseRequested, this, [this, pane](int index) {
        QWidget *widget = pane->widget(index);
        if (auto *ed = qobject_cast<CodeEditor *>(widget); ed && !ed->filePath().isEmpty()) {
            bool anotherView = false;
            for (CodeEditor *other : openEditors())
                if (other != ed && other->filePath() == ed->filePath()) anotherView = true;
            if (!anotherView && m_servers) m_servers->closeDocument(ed->filePath());
        }
        if (widget == m_welcome) m_welcome = nullptr;
        if (widget == m_settingsEditor) m_settingsEditor = nullptr;
        if (auto *ed = qobject_cast<CodeEditor *>(widget)) {
            if (ed->isDirty()) snapshotEditor(ed);
            else if (!ed->filePath().isEmpty())
                lazycoder::EditorRecovery::remove(lazycoder::EditorRecovery::directory(), ed->filePath());
        } else if (auto *fileViewer = qobject_cast<lazycoder::FileViewer *>(widget)) {
            fileViewer->stopPlayback();
        }
        delete widget;
        if (pane->count() == 0) removeEmptyEditorPane(pane);
        updateBreadcrumb();
        updateStatusBar();
        if (!m_closingAllEditors) showWelcomeIfEmpty();
    });
}

void IdePage::equalizeEditorPanes()
{
    if (!m_editorSplit || m_editorSplit->count() <= 1) return;
    const int n = m_editorSplit->count();
    int total = m_editorSplit->width();
    if (total <= n * 50) {
        QList<int> current = m_editorSplit->sizes();
        int sum = 0;
        for (int s : current) sum += s;
        total = qMax(sum, n * 400);
    }
    const int each = qMax(100, total / n);
    QList<int> sizes;
    sizes.reserve(n);
    int used = 0;
    for (int i = 0; i < n; ++i) {
        const int w = (i == n - 1) ? qMax(100, total - used) : each;
        sizes.append(w);
        used += w;
    }
    m_editorSplit->setSizes(sizes);
}

QTabWidget *IdePage::createEditorPane(int insertionIndex)
{
    if (!m_editorSplit || m_editorPanes.size() >= 3) return nullptr;
    auto *pane = new QTabWidget(m_editorSplit);
    configureEditorPane(pane, false);
    if (insertionIndex >= 0 && insertionIndex < m_editorSplit->count())
        m_editorSplit->insertWidget(insertionIndex, pane);
    else
        m_editorSplit->addWidget(pane);
    for (int i = 0; i < m_editorSplit->count(); ++i)
        m_editorSplit->setStretchFactor(i, 1);
    equalizeEditorPanes();
    return pane;
}

void IdePage::configureEditorTabBar(QTabWidget *pane)
{
    QTabBar *bar = pane->tabBar();
    if (!bar) return;
    bar->setObjectName(QStringLiteral("editorTabBar"));
    bar->setMovable(true);
    bar->setExpanding(false);
    bar->setDrawBase(false);
    bar->setElideMode(Qt::ElideRight);
    bar->setUsesScrollButtons(true);
    bar->setIconSize(QSize(16, 16));
    bar->setCursor(Qt::PointingHandCursor);
    bar->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(bar, &QTabBar::customContextMenuRequested, this, [this, pane, bar](const QPoint &pos) {
        const int index = bar->tabAt(pos);
        if (index < 0) return;
        QWidget *widget = pane->widget(index);
        QString filePath;
        if (auto *ed = qobject_cast<CodeEditor *>(widget)) filePath = ed->filePath();
        else if (auto *fv = qobject_cast<lazycoder::FileViewer *>(widget)) filePath = fv->path();

        QMenu menu(this);
        menu.setCursor(Qt::PointingHandCursor);
        QAction *close = menu.addAction(QStringLiteral("Close"));
        QAction *closeOthers = menu.addAction(QStringLiteral("Close Others"));
        QAction *closeRight = menu.addAction(QStringLiteral("Close to the Right"));
        QAction *closeSaved = menu.addAction(QStringLiteral("Close Saved"));
        QAction *closeAll = menu.addAction(QStringLiteral("Close All"));
        closeOthers->setEnabled(pane->count() > 1);
        closeRight->setEnabled(index < pane->count() - 1);

        menu.addSeparator();
        QAction *copyPath = menu.addAction(QStringLiteral("Copy Path"));
        QAction *copyRel = menu.addAction(QStringLiteral("Copy Relative Path"));
        QAction *reveal = menu.addAction(QStringLiteral("Reveal in File Explorer"));
        copyPath->setEnabled(!filePath.isEmpty());
        copyRel->setEnabled(!filePath.isEmpty() && !m_projectRoot.isEmpty());
        reveal->setEnabled(!filePath.isEmpty());

        menu.addSeparator();
        QAction *openSide = menu.addAction(QStringLiteral("Open to the Side"));
        QAction *openNewWin = menu.addAction(QStringLiteral("Open in New Window"));
        QAction *splitRight = menu.addAction(QStringLiteral("Split Editor Right"));
        openSide->setEnabled(!filePath.isEmpty() && m_editorPanes.size() < 3);
        openNewWin->setEnabled(!filePath.isEmpty());
        splitRight->setEnabled(m_editorPanes.size() < 3);

        QAction *closeGroup = nullptr;
        if (m_editorPanes.size() > 1) {
            menu.addSeparator();
            closeGroup = menu.addAction(QStringLiteral("Close Editor Group"));
        }

        QAction *chosen = menu.exec(bar->mapToGlobal(pos));
        if (!chosen) return;
        if (chosen == close) {
            closeEditorTab(pane, index);
        } else if (chosen == closeOthers) {
            for (int i = pane->count() - 1; i >= 0; --i) {
                if (i != index) closeEditorTab(pane, i);
            }
            if (pane->count() > 0) pane->setCurrentIndex(qMin(index, pane->count() - 1));
        } else if (chosen == closeRight) {
            for (int i = pane->count() - 1; i > index; --i) closeEditorTab(pane, i);
        } else if (chosen == closeSaved) {
            for (int i = pane->count() - 1; i >= 0; --i) {
                auto *ed = qobject_cast<CodeEditor *>(pane->widget(i));
                if (!ed || !ed->isDirty()) closeEditorTab(pane, i);
            }
        } else if (chosen == closeAll) {
            closeAllEditorTabs();
        } else if (chosen == copyPath && !filePath.isEmpty()) {
            QApplication::clipboard()->setText(QDir::toNativeSeparators(filePath));
            emit statusMessage(QStringLiteral("Copied path"));
        } else if (chosen == copyRel && !filePath.isEmpty() && !m_projectRoot.isEmpty()) {
            QApplication::clipboard()->setText(QDir(m_projectRoot).relativeFilePath(filePath));
            emit statusMessage(QStringLiteral("Copied relative path"));
        } else if (chosen == reveal && !filePath.isEmpty()) {
            revealInOsFileManager(filePath);
        } else if (chosen == openSide && !filePath.isEmpty()) {
            openFileToSide(filePath);
        } else if (chosen == openNewWin && !filePath.isEmpty()) {
            openFileInNewWindow(filePath);
        } else if (chosen == splitRight) {
            m_activeEditorPane = pane;
            pane->setCurrentIndex(index);
            splitEditor();
        } else if (closeGroup && chosen == closeGroup) {
            closeEditorPane(pane);
        }
    });
    bar->setAcceptDrops(true);
    bar->installEventFilter(this);
    bar->setMouseTracking(true);
    connect(bar, &QTabBar::tabMoved, this, [this, pane](int, int to) {
        pane->setCurrentIndex(to);
        updateBreadcrumb();
        updateStatusBar();
    });
}

void IdePage::closeEditorTab(QTabWidget *pane, int index)
{
    if (!pane || index < 0 || index >= pane->count()) return;
    QMetaObject::invokeMethod(pane, "tabCloseRequested", Q_ARG(int, index));
    updateBreadcrumb();
    updateStatusBar();
    showWelcomeIfEmpty();
}

void IdePage::closeActiveTab()
{
    QTabWidget *pane = activeEditorPane();
    if (!pane || pane->count() == 0) return;
    closeEditorTab(pane, pane->currentIndex());
}

void IdePage::switchEditorTab(int delta)
{
    QTabWidget *pane = activeEditorPane();
    if (!pane || pane->count() < 2) return;
    const int next = (pane->currentIndex() + delta + pane->count()) % pane->count();
    pane->setCurrentIndex(next);
    m_activeEditorPane = pane;
    if (QWidget *w = pane->currentWidget()) w->setFocus(Qt::OtherFocusReason);
    updateBreadcrumb();
    updateStatusBar();
}

void IdePage::closeAllEditorTabs()
{
    m_closingAllEditors = true;
    const QList<QTabWidget *> panes = m_editorPanes;
    for (QTabWidget *pane : panes) {
        while (pane && pane->count() > 0) closeEditorTab(pane, 0);
    }
    m_closingAllEditors = false;
    updateBreadcrumb();
    updateStatusBar();
    showWelcomeIfEmpty();
}

void IdePage::splitEditor()
{
    if (m_editorPanes.size() >= 3) return;
    CodeEditor *source = activeEditor();
    const int activeIndex = m_editorPanes.indexOf(activeEditorPane());
    QTabWidget *pane = createEditorPane(activeIndex >= 0 ? activeIndex + 1 : -1);
    if (!pane) return;
    m_activeEditorPane = pane;
    if (source && !source->filePath().isEmpty()) openFilePath(source->filePath());
    equalizeEditorPanes();
    QTimer::singleShot(0, this, [this] { equalizeEditorPanes(); });
    pane->setFocus(Qt::OtherFocusReason);
    if (m_output) m_output->append(QStringLiteral("workbench"), QStringLiteral("Added an editor pane"));
}

void IdePage::splitEditorAt(QTabWidget *target, bool left)
{
    if (!target || m_editorPanes.size() >= 3) return;
    const int targetIndex = m_editorPanes.indexOf(target);
    QTabWidget *pane = createEditorPane(qMax(0, targetIndex + (left ? 0 : 1)));
    if (!pane) return;
    m_activeEditorPane = pane;
    equalizeEditorPanes();
    QTimer::singleShot(0, this, [this] { equalizeEditorPanes(); });
    pane->setFocus(Qt::OtherFocusReason);
}

void IdePage::openFileToSide(const QString &path)
{
    if (path.isEmpty()) return;
    QTabWidget *target = nullptr;
    if (m_editorPanes.size() < 2) {
        target = createEditorPane(m_editorPanes.size());
    } else {
        const int cur = m_editorPanes.indexOf(activeEditorPane());
        target = m_editorPanes.at((cur + 1) % m_editorPanes.size());
    }
    if (!target) return;
    m_activeEditorPane = target;
    openFilePath(path);
    equalizeEditorPanes();
    QTimer::singleShot(0, this, [this] { equalizeEditorPanes(); });
}

void IdePage::openExtensionTab(const QString &extensionId)
{
    if (!m_extHost || extensionId.isEmpty()) return;
    QTabWidget *pane = activeEditorPane();
    if (!pane) return;

    // Focus existing tab if already open for this extension.
    for (QTabWidget *p : m_editorPanes) {
        if (!p) continue;
        for (int i = 0; i < p->count(); ++i) {
            if (auto *page = qobject_cast<ExtensionDetailPage *>(p->widget(i));
                page && page->extensionId() == extensionId) {
                page->refresh();
                p->setCurrentIndex(i);
                m_activeEditorPane = p;
                page->setFocus(Qt::OtherFocusReason);
                updateBreadcrumb();
                updateStatusBar();
                return;
            }
        }
    }

    const ExtensionCatalogEntry *cat = m_extHost->catalogEntry(extensionId);
    const ZedExtension *inst = m_extHost->extension(extensionId);
    const QString name = cat ? cat->name : (inst ? inst->name : extensionId);
    auto *page = new ExtensionDetailPage(m_extHost, extensionId, pane);
    const QIcon icon = extensionLogoIcon(extensionId, name, 16);
    const int idx = pane->addTab(page, icon, QStringLiteral("Extension: %1").arg(name));
    pane->setCurrentIndex(idx);
    m_activeEditorPane = pane;
    page->setFocus(Qt::OtherFocusReason);
    updateBreadcrumb();
    updateStatusBar();
}

void IdePage::openFileInNewWindow(const QString &path)
{
    if (path.isEmpty() || !QFileInfo(path).isFile()) return;
    auto *win = new QMainWindow(nullptr);
    win->setAttribute(Qt::WA_DeleteOnClose);
    win->setWindowTitle(QStringLiteral("%1 — LazyCode").arg(QFileInfo(path).fileName()));
    win->resize(960, 680);

    auto *editor = new CodeEditor(path, win);
    editor->load(path);
    editor->setSnippetStore(m_snippets);
    editor->setLsp(m_servers);
    applyEditorSettingsTo(editor);
    win->setCentralWidget(editor);

    connect(editor, &CodeEditor::dirtyChanged, win, [win, path](bool dirty) {
        win->setWindowTitle(QStringLiteral("%1%2 — LazyCode")
                                .arg(QFileInfo(path).fileName(),
                                     dirty ? QStringLiteral(" •") : QString()));
    });
    auto *saveSc = new QShortcut(QKeySequence::Save, win);
    connect(saveSc, &QShortcut::activated, win, [editor] { editor->save(); });

    win->show();
    win->raise();
    win->activateWindow();
}

void IdePage::revealInOsFileManager(const QString &path)
{
    if (path.isEmpty()) return;
    const QFileInfo fi(path);
    const QString dir = fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void IdePage::openFolderInTerminal(const QString &dirPath)
{
    if (!m_terminal) return;
    const QString clean = QDir::cleanPath(dirPath);
    if (clean.isEmpty() || !QFileInfo(clean).isDir()) return;
    showTerminal();
    m_terminal->setWorkingDirectory(clean);
    m_terminal->newTerminal();
    if (!m_projectRoot.isEmpty()) m_terminal->setWorkingDirectory(m_projectRoot);
}

QString IdePage::pendingTabDragPath() const
{
    if (!m_tabDragActive || m_tabDragPath.isEmpty()) return {};
    return m_tabDragPath;
}

void IdePage::beginTabDrag(const QString &filePath)
{
    m_tabDragPath = filePath;
    m_tabDragActive = true;
}

void IdePage::moveTabToPane(QTabWidget *target, const QString &filePath)
{
    m_tabDragActive = false;
    if (!target || filePath.isEmpty()) return;
    QTabWidget *source = nullptr;
    int sourceIndex = -1;
    QWidget *widget = nullptr;
    for (QTabWidget *pane : m_editorPanes) {
        if (!pane) continue;
        for (int i = 0; i < pane->count(); ++i) {
            if (auto *ed = qobject_cast<CodeEditor *>(pane->widget(i));
                ed && ed->filePath() == filePath) {
                source = pane;
                sourceIndex = i;
                widget = pane->widget(i);
                break;
            }
        }
        if (widget) break;
    }
    if (!widget) {
        QTabWidget *before = activeEditorPane();
        openFilePath(filePath);
        if (QWidget *opened = activeEditor(); opened && before && before != target) {
            const int from = before->indexOf(opened);
            if (from >= 0) {
                const QString text = before->tabText(from);
                const QIcon icon = before->tabIcon(from);
                before->removeTab(from);
                target->addTab(opened, icon, text);
            }
        }
        if (target && target->count() > 0) {
            target->setCurrentIndex(target->count() - 1);
            if (QWidget *moved = target->currentWidget()) moved->setFocus(Qt::OtherFocusReason);
        }
        m_activeEditorPane = target;
        updateBreadcrumb();
        updateStatusBar();
        return;
    }
    if (source == target) {
        target->setCurrentWidget(widget);
        m_activeEditorPane = target;
        widget->setFocus(Qt::OtherFocusReason);
        updateBreadcrumb();
        updateStatusBar();
        return;
    }
    QString label = source->tabText(sourceIndex);
    QIcon icon = source->tabIcon(sourceIndex);
    const bool wasModified = qobject_cast<CodeEditor *>(widget)
                                 && qobject_cast<CodeEditor *>(widget)->document()->isModified();
    source->removeTab(sourceIndex);
    const int index = target->addTab(widget, icon, label);
    target->setCurrentIndex(index);
    m_activeEditorPane = target;
    widget->setFocus(Qt::OtherFocusReason);
    if (wasModified && !label.endsWith(QLatin1Char('*'))) label += QLatin1Char('*');
    target->setTabText(index, label);
    updateBreadcrumb();
    updateStatusBar();
}

void IdePage::removeEmptyEditorPane(QTabWidget *pane)
{
    if (!pane || m_editorPanes.size() <= 1) return;
    m_editorPanes.removeOne(pane);
    pane->setParent(nullptr);
    if (pane == m_tabs) {
        m_tabs = m_editorPanes.first();
        m_tabs->setObjectName(QStringLiteral("editorTabs"));
    }
    if (m_activeEditorPane == pane) m_activeEditorPane = m_tabs;
    pane->deleteLater();
    equalizeEditorPanes();
}

void IdePage::closeEditorPane(QTabWidget *pane)
{
    if (!pane || pane == m_tabs || !m_editorPanes.contains(pane) || m_editorPanes.size() <= 1) return;
    QTabWidget *destination = nullptr;
    const int paneIndex = m_editorPanes.indexOf(pane);
    if (paneIndex > 0) destination = m_editorPanes.at(paneIndex - 1);
    else destination = m_editorPanes.at(1);
    while (pane->count() > 0) {
        QWidget *widget = pane->widget(0);
        const QString label = pane->tabText(0);
        const QIcon icon = pane->tabIcon(0);
        pane->removeTab(0);
        destination->addTab(widget, icon, label);
    }
    if (m_activeEditorPane == pane) m_activeEditorPane = destination;
    m_editorPanes.removeOne(pane);
    pane->deleteLater();
    equalizeEditorPanes();
    destination->setFocus(Qt::OtherFocusReason);
    updateBreadcrumb();
    updateStatusBar();
}

QTabWidget *IdePage::paneForWidget(QWidget *widget) const
{
    for (QTabWidget *pane : m_editorPanes)
        if (pane && pane->indexOf(widget) >= 0) return pane;
    return nullptr;
}

QTabWidget *IdePage::activeEditorPane() const
{
    return m_activeEditorPane && m_editorPanes.contains(m_activeEditorPane) ? m_activeEditorPane : m_tabs;
}

CodeEditor *IdePage::activeEditor() const
{
    QTabWidget *pane = activeEditorPane();
    return pane ? qobject_cast<CodeEditor *>(pane->currentWidget()) : nullptr;
}

QList<CodeEditor *> IdePage::openEditors() const
{
    QList<CodeEditor *> editors;
    for (QTabWidget *pane : m_editorPanes) {
        if (!pane) continue;
        for (int i = 0; i < pane->count(); ++i)
            if (auto *ed = qobject_cast<CodeEditor *>(pane->widget(i))) editors.append(ed);
    }
    return editors;
}

QTabWidget *IdePage::paneForNextFile()
{
    return activeEditorPane();
}

QTabWidget *IdePage::lastTabPane() const
{
    return m_tabs;
}

bool IdePage::isPathOpen(const QString &path) const
{
    const QString normalized = QFileInfo(path).absoluteFilePath();
    for (CodeEditor *ed : openEditors())
        if (QFileInfo(ed->filePath()).absoluteFilePath() == normalized) return true;
    for (QTabWidget *pane : m_editorPanes) {
        if (!pane) continue;
        for (int i = 0; i < pane->count(); ++i) {
            QWidget *widget = pane->widget(i);
            if (widget && !qobject_cast<CodeEditor *>(widget)
                && widget->property("ideFilePath").toString() == normalized)
                return true;
        }
    }
    return false;
}

bool IdePage::openFileInPane(const QString &path, QTabWidget *pane)
{
    if (!pane || !QFileInfo(path).isFile()) return false;
    if (QTabWidget *old = activeEditorPane()) {
        Q_UNUSED(old)
    }
    m_activeEditorPane = pane;
    openFilePath(path);
    return isPathOpen(path);
}

int IdePage::tabCount() const
{
    int count = 0;
    for (QTabWidget *pane : m_editorPanes)
        if (pane) count += pane->count();
    return count;
}

void IdePage::dropWelcome()
{
    if (!m_welcome) return;
    delete m_welcome;
    m_welcome = nullptr;
}

void IdePage::showWelcomeIfEmpty()
{
    if (m_welcome || m_closingAllEditors) return;
    if (m_settings->setting(QStringLiteral("workbench.startupEditor"), QStringLiteral("welcomePage")).toString()
        == QStringLiteral("none")) return;
    for (QTabWidget *pane : m_editorPanes)
        if (pane && pane->count() > 0) return;
    m_welcome = new WelcomePage(m_tabs);
    m_welcome->setRecent(m_settings->recentFolders());
    connect(m_welcome, &WelcomePage::openFolderRequested, this, &IdePage::openFolder);
    connect(m_welcome, &WelcomePage::openPaletteRequested, this, &IdePage::showPalette);
    connect(m_welcome, &WelcomePage::openRecentRequested, this, &IdePage::openFolderPath);
    m_tabs->addTab(m_welcome, iconFor(QStringLiteral("sparkles")), QStringLiteral("Welcome"));
}

void IdePage::saveCurrentTab()
{
    auto *ed = activeEditor();
    if (!ed) return;
    if (!ed->save())
        QMessageBox::warning(this, QStringLiteral("Save"), QStringLiteral("Cannot save (no path or permission)."));
    else {
        if (!ed->filePath().isEmpty()) lazycoder::EditorRecovery::remove(lazycoder::EditorRecovery::directory(), ed->filePath());
        if (m_servers) m_servers->saveDocument(ed->filePath(), ed->toPlainText());
        if (m_diagnostics && !ed->isLargeFile())
            m_diagnostics->analyzeFile(ed->filePath(), ed->toPlainText(), true);
    }
    refreshGit();
}

void IdePage::saveAsCurrentTab()
{
    auto *ed = activeEditor();
    if (!ed) return;
    const QString start = ed->filePath().isEmpty() ? m_projectRoot : ed->filePath();
    const QString oldPath = ed->filePath();
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Save As"), start);
    if (path.isEmpty()) return;
    if (!ed->saveAs(path)) {
        QMessageBox::warning(this, QStringLiteral("Save As"), QStringLiteral("Cannot save to %1").arg(path));
        return;
    }
    if (!oldPath.isEmpty()) lazycoder::EditorRecovery::remove(lazycoder::EditorRecovery::directory(), oldPath);
    lazycoder::EditorRecovery::remove(lazycoder::EditorRecovery::directory(), path);
    QTabWidget *pane = paneForWidget(ed);
    if (pane) {
        const int idx = pane->indexOf(ed);
        const QString fileName = QFileInfo(path).fileName();
        pane->setTabText(idx, fileName);
        pane->setTabIcon(idx, FileIcons::iconForFile(fileName));
        pane->setTabToolTip(idx, path);
    }
    if (m_servers) {
        m_servers->closeDocument(path);
        m_servers->trackDocument(path, ed->toPlainText());
    }
    updateBreadcrumb();
    updateStatusBar();
    refreshGit();
}

void IdePage::saveDirtyEditors()
{
    const bool workspaceOnly = m_settings->filesAutoSaveWorkspaceFilesOnly();
    const bool whenNoErrors = m_settings->filesAutoSaveWhenNoErrors();
    const QString root = m_projectRoot;
    const QString rootSlash = root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/');
    for (CodeEditor *ed : openEditors()) {
        if (!ed || !ed->isDirty() || ed->filePath().isEmpty()) continue;
        if (workspaceOnly && !root.isEmpty() && ed->filePath() != root && !ed->filePath().startsWith(rootSlash))
            continue;
        if (whenNoErrors && m_problems && m_problems->hasErrors(ed->filePath())) continue;
        if (ed->save()) lazycoder::EditorRecovery::remove(lazycoder::EditorRecovery::directory(), ed->filePath());
    }
    refreshGit();
}

void IdePage::reconfigureAutoSave()
{
    if (!m_autoSaveTimer) return;
    m_autoSaveTimer->stop();
    m_autoSaveTimer->setInterval(m_settings->filesAutoSaveDelay());
}

void IdePage::togglePanel()
{
    if (!m_panelWidget) return;
    const bool show = m_panelWidget->isHidden();
    if (!show) {
        if (m_panelWidget->height() > 40) m_savedPanelHeight = m_panelWidget->height();
        m_panelWidget->hide();
        updateLayoutToggleStates();
        return;
    }
    m_panelWidget->show();
    if (m_workspaceSplit) {
        const bool vertical = m_workspaceSplit->orientation() == Qt::Vertical;
        const int total = vertical ? m_workspaceSplit->height() : m_workspaceSplit->width();
        if (total > 0 && m_workspaceSplit->count() >= 2) {
            const int panel = qBound(80, m_savedPanelHeight, qMax(80, total * 2 / 3));
            const int editor = qMax(120, total - panel);
            if (m_workspaceSplit->indexOf(m_panelWidget) == 1)
                m_workspaceSplit->setSizes({editor, panel});
            else
                m_workspaceSplit->setSizes({panel, editor});
        }
    }
    updateLayoutToggleStates();
}

void IdePage::toggleSidebar()
{
    if (!m_sideWrap) return;
    if (!m_sideWrap->isHidden()) {
        if (m_sideWrap->width() > 40) m_savedSidebarWidth = m_sideWrap->width();
        m_sideWrap->hide();
        updateLayoutToggleStates();
        return;
    }
    m_sideWrap->show();
    if (m_mainSplit && m_mainSplit->count() >= 2) {
        const int total = m_mainSplit->width() > 0 ? m_mainSplit->width() : 1200;
        const int side = qBound(160, m_savedSidebarWidth, qMax(160, total / 2));
        const bool chatVisible = m_aiChatDock && !m_aiChatDock->isHidden();
        const int chat = chatVisible ? qBound(360, m_savedAiChatWidth, qMax(360, total / 2)) : 0;
        const int editor = qMax(200, total - side - chat);
        QList<int> sizes;
        for (int i = 0; i < m_mainSplit->count(); ++i) {
            QWidget *w = m_mainSplit->widget(i);
            if (w == m_sideWrap) sizes.append(side);
            else if (w == m_aiChatDock) sizes.append(chat);
            else sizes.append(editor);
        }
        if (!sizes.isEmpty()) m_mainSplit->setSizes(sizes);
    }
    updateLayoutToggleStates();
}

void IdePage::movePanelTo(Qt::DockWidgetArea area)
{
    if (!m_panelWidget || !m_workspaceSplit || !m_editorArea) return;
    const bool wasVisible = m_panelWidget->isVisible();
    const bool horizontal = area == Qt::LeftDockWidgetArea || area == Qt::RightDockWidgetArea;
    m_workspaceSplit->setOrientation(horizontal ? Qt::Horizontal : Qt::Vertical);
    const bool first = area == Qt::LeftDockWidgetArea || area == Qt::TopDockWidgetArea;
    if (first) {
        m_workspaceSplit->insertWidget(0, m_panelWidget);
        m_workspaceSplit->insertWidget(1, m_editorArea);
    } else {
        m_workspaceSplit->insertWidget(0, m_editorArea);
        m_workspaceSplit->insertWidget(1, m_panelWidget);
    }
    m_workspaceSplit->setStretchFactor(first ? 0 : 1, 0);
    m_workspaceSplit->setStretchFactor(first ? 1 : 0, 1);
    Q_UNUSED(wasVisible);
    m_panelWidget->show();
}

void IdePage::moveSidebarRight(bool right)
{
    if (!m_mainSplit || !m_sideWrap) return;
    m_sideWrap->setVisible(true);
    if (right) m_mainSplit->addWidget(m_sideWrap);
    else m_mainSplit->insertWidget(0, m_sideWrap);
}

void IdePage::showActivityPage(int index)
{
    if (!m_sidebar) return;
    if (index == 0 && (m_projectRoot.isEmpty() || !QDir(m_projectRoot).exists())) {
        openFolder();
        if (m_projectRoot.isEmpty() || !QDir(m_projectRoot).exists()) return;
    }
    if (m_sideWrap) m_sideWrap->show();
    if (index < 0 || index >= m_sidebar->count()) return;
    m_sidebar->setCurrentIndex(index);
    for (QToolButton *button : m_activityButtons) {
        button->setChecked(button->property("idePageIndex").toInt() == index);
    }
    if (index == 2 && m_git) m_git->refresh();
    if (index == 3 && m_extPanel) m_extPanel->refresh();
}

void IdePage::showExtensionsPanel()
{
    showActivityPage(3);
}

void IdePage::showSearchPanel()
{
    showActivityPage(1);
}

void IdePage::showSourceControl()
{
    showActivityPage(2);
}

void IdePage::showProblems()
{
    if (m_panelTabs && m_problems) {
        m_panelTabs->setCurrentWidget(m_problems);
        m_panelWidget->show();
    }
}

void IdePage::showOutput()
{
    if (m_panelTabs && m_output) {
        m_panelTabs->setCurrentWidget(m_output);
        m_panelWidget->show();
    }
}

void IdePage::showTerminal()
{
    if (m_panelTabs && m_terminal) {
        m_panelTabs->setCurrentWidget(m_terminal);
        m_panelWidget->show();
    }
}

void IdePage::showPalette()
{
    QList<PaletteCommand> cmds = {
        {QStringLiteral("file.openFolder"), QStringLiteral("File: Open Folder…"), [this] { openFolder(); }},
        {QStringLiteral("file.save"), QStringLiteral("File: Save"), [this] { saveCurrentTab(); }},
        {QStringLiteral("file.saveAs"), QStringLiteral("File: Save As…"), [this] { saveAsCurrentTab(); }},
        {QStringLiteral("file.close"), QStringLiteral("File: Close Tab"), [this] { closeActiveTab(); }},
        {QStringLiteral("file.closeAll"), QStringLiteral("File: Close All Tabs"), [this] { closeAllEditorTabs(); }},
        {QStringLiteral("file.newFile"), QStringLiteral("File: New File"), [this] { newFileHere(); }},
        {QStringLiteral("file.newFolder"), QStringLiteral("File: New Folder"), [this] { newFolderHere(); }},
        {QStringLiteral("file.quickOpen"), QStringLiteral("File: Quick Open"), [this] { showQuickOpen(); }},
        {QStringLiteral("file.symbols"), QStringLiteral("File: Go to Symbol"), [this] { showSymbols(); }},
        {QStringLiteral("go.definition"), QStringLiteral("Go: Go to Definition"), [this] { goToDefinition(); }},
        {QStringLiteral("go.line"), QStringLiteral("Go: Go to Line…"), [this] { goToLine(); }},
        {QStringLiteral("edit.find"), QStringLiteral("Edit: Find"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->showFindWidget(false);
         }},
        {QStringLiteral("edit.replace"), QStringLiteral("Edit: Replace"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->showFindWidget(true);
         }},
        {QStringLiteral("edit.findNext"), QStringLiteral("Edit: Find Next"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->findNext();
         }},
        {QStringLiteral("edit.findPrevious"), QStringLiteral("Edit: Find Previous"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->findPrevious();
         }},
        {QStringLiteral("edit.toggleLineComment"), QStringLiteral("Editor: Toggle Line Comment"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->toggleLineComment();
         }},
        {QStringLiteral("edit.toggleBlockComment"), QStringLiteral("Editor: Toggle Block Comment"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->toggleBlockComment();
         }},
        {QStringLiteral("edit.duplicateLineDown"), QStringLiteral("Editor: Duplicate Line Down"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->duplicateSelection(true);
         }},
        {QStringLiteral("edit.duplicateLineUp"), QStringLiteral("Editor: Duplicate Line Up"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->duplicateSelection(false);
         }},
        {QStringLiteral("edit.moveLineUp"), QStringLiteral("Editor: Move Line Up"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->moveLines(false);
         }},
        {QStringLiteral("edit.moveLineDown"), QStringLiteral("Editor: Move Line Down"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->moveLines(true);
         }},
        {QStringLiteral("edit.deleteLine"), QStringLiteral("Editor: Delete Line"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->deleteLines();
         }},
        {QStringLiteral("edit.insertLineBelow"), QStringLiteral("Editor: Insert Line Below"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->insertLineBelow();
         }},
        {QStringLiteral("edit.insertLineAbove"), QStringLiteral("Editor: Insert Line Above"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->insertLineAbove();
         }},
        {QStringLiteral("edit.matchingBracket"), QStringLiteral("Editor: Go to Matching Bracket"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->goToMatchingBracket();
         }},
        {QStringLiteral("edit.transformUpper"), QStringLiteral("Editor: Transform to Uppercase"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->transformSelection(QStringLiteral("upper"));
         }},
        {QStringLiteral("edit.transformLower"), QStringLiteral("Editor: Transform to Lowercase"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->transformSelection(QStringLiteral("lower"));
         }},
        {QStringLiteral("edit.transformTitle"), QStringLiteral("Editor: Transform to Title Case"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->transformSelection(QStringLiteral("title"));
         }},
        {QStringLiteral("edit.sortAscending"), QStringLiteral("Editor: Sort Lines Ascending"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->sortSelectedLines(true);
         }},
        {QStringLiteral("edit.sortDescending"), QStringLiteral("Editor: Sort Lines Descending"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->sortSelectedLines(false);
         }},
        {QStringLiteral("edit.trimWhitespace"), QStringLiteral("Editor: Trim Trailing Whitespace"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->trimTrailingWhitespace();
         }},
        {QStringLiteral("edit.fold"), QStringLiteral("Editor: Fold Region"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->foldAtCursor();
         }},
        {QStringLiteral("edit.unfold"), QStringLiteral("Editor: Unfold Region"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->unfoldAtCursor();
         }},
        {QStringLiteral("edit.foldAll"), QStringLiteral("Editor: Fold All"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->foldAll();
         }},
        {QStringLiteral("edit.unfoldAll"), QStringLiteral("Editor: Unfold All"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->unfoldAll();
         }},
        {QStringLiteral("edit.expandSelection"), QStringLiteral("Editor: Expand Selection"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->expandSelection();
         }},
        {QStringLiteral("edit.shrinkSelection"), QStringLiteral("Editor: Shrink Selection"), [this] {
             if (CodeEditor *ed = activeEditor()) ed->shrinkSelection();
         }},
        {QStringLiteral("editor.formatDocument"), QStringLiteral("Format Document"), [this] { formatDocument(); }},
        {QStringLiteral("view.palette"), QStringLiteral("View: Command Palette"), [this] { showPalette(); }},
        {QStringLiteral("view.split"), QStringLiteral("View: Split Editor Right"), [this] { splitEditor(); }},
        {QStringLiteral("view.sidebar"), QStringLiteral("View: Toggle Sidebar"), [this] { toggleSidebar(); }},
        {QStringLiteral("view.panel"), QStringLiteral("View: Toggle Panel"), [this] { togglePanel(); }},
        {QStringLiteral("view.problems"), QStringLiteral("View: Problems"), [this] { showProblems(); }},
        {QStringLiteral("view.output"), QStringLiteral("View: Output"), [this] { showOutput(); }},
        {QStringLiteral("view.terminal"), QStringLiteral("View: Terminal"), [this] { showTerminal(); }},
        {QStringLiteral("view.search"), QStringLiteral("View: Search"), [this] { showSearchPanel(); }},
        {QStringLiteral("view.scm"), QStringLiteral("View: Source Control"), [this] { showSourceControl(); }},
        {QStringLiteral("view.extensions"), QStringLiteral("View: Extensions"), [this] { showExtensionsPanel(); }},
        {QStringLiteral("view.zoomTextIn"), QStringLiteral("View: Increase Text Size"), [this] { zoomTextIn(); }},
        {QStringLiteral("view.zoomTextOut"), QStringLiteral("View: Decrease Text Size"), [this] { zoomTextOut(); }},
        {QStringLiteral("view.zoomUiIn"), QStringLiteral("View: Increase UI Scale"), [this] { zoomUiIn(); }},
        {QStringLiteral("view.zoomUiOut"), QStringLiteral("View: Decrease UI Scale"), [this] { zoomUiOut(); }},
        {QStringLiteral("view.zoomReset"), QStringLiteral("View: Reset Zoom"), [this] { resetZoom(); }},
        {QStringLiteral("git.refresh"), QStringLiteral("Git: Refresh"), [this] { refreshGit(); }},
        {QStringLiteral("git.diff"), QStringLiteral("Git: Diff Current File"), [this] { showGitDiff(); }},
        {QStringLiteral("tasks.run"), QStringLiteral("Tasks: Run Task…"), [this] { runTask(); }},
        {QStringLiteral("code.run"), QStringLiteral("Code: Run Active File"), [this] { runActiveFile(); }},
        {QStringLiteral("code.stop"), QStringLiteral("Code: Stop Running Code"), [this] { stopRunningCode(); }},
        {QStringLiteral("code.analyze"), QStringLiteral("Code: Analyze Active File for Problems"), [this] { analyzeActiveFile(); }},
        {QStringLiteral("ext.installFolder"), QStringLiteral("Extensions: Install Zed Extension Folder…"), [this] {
             showExtensionsPanel();
             QMetaObject::invokeMethod(m_extPanel, "installFolder");
         }},
        {QStringLiteral("ext.installWasm"), QStringLiteral("Extensions: Install .wasm + extension.toml…"), [this] {
             showExtensionsPanel();
             QMetaObject::invokeMethod(m_extPanel, "installWasm");
         }},
        {QStringLiteral("ext.scan"), QStringLiteral("Extensions: Rescan"), [this] {
             showExtensionsPanel();
             QMetaObject::invokeMethod(m_extPanel, "rescan");
         }},
        {QStringLiteral("settings.open"), QStringLiteral("Preferences: Settings…"), [this] { showSettings(); }},
        {QStringLiteral("settings.keys"), QStringLiteral("Preferences: Keyboard Shortcuts…"), [this] { showKeybindings(); }},
        {QStringLiteral("app.back"), QStringLiteral("LazyCoder: Open Agent Panel"), [this] { emit backRequested(); }},
    };
    m_palette->setCommands(cmds);
    m_palette->showForCommands();
}

void IdePage::showQuickOpen()
{
    m_palette->setCommands({});
    m_palette->showForFiles(m_projectRoot);
}

void IdePage::showSymbols()
{
    QStringList syms;
    if (auto *ed = activeEditor()) syms = ed->outline();
    m_palette->setSymbols(syms);
    m_palette->showForSymbols();
}

void IdePage::goToDefinition()
{
    auto *ed = activeEditor();
    if (!ed || ed->filePath().isEmpty() || !m_servers) return;
    const QTextCursor c = ed->textCursor();
    m_servers->requestDefinition(ed->filePath(), c.blockNumber(), c.positionInBlock());
}

void IdePage::goToLine()
{
    auto *ed = activeEditor();
    if (!ed) return;
    bool ok = false;
    const int line = QInputDialog::getInt(this, QStringLiteral("Go to Line"),
                                          QStringLiteral("Line number:"),
                                          ed->textCursor().blockNumber() + 1,
                                          1, qMax(1, ed->document()->blockCount()), 1, &ok);
    if (!ok) return;
    QTextCursor c(ed->document()->findBlockByNumber(qBound(1, line, ed->document()->blockCount()) - 1));
    ed->setTextCursor(c);
    ed->ensureCursorVisible();
    ed->setFocus();
    updateStatusBar();
}

SettingsEditor *IdePage::settingsEditor() const
{
    return m_settingsEditor.data();
}

void IdePage::showSettings()
{
    showSettingsCategory(QString());
}

void IdePage::showSettingsCategory(const QString &category)
{
    QTabWidget *pane = activeEditorPane();
    if (!pane) pane = m_tabs;
    if (!pane) return;
    if (!m_settingsEditor) {
        m_settingsEditor = new SettingsEditor(m_settings, pane);
        m_settingsEditor->setAccountInfo(m_accountName, m_accountDetail, m_accountSignedIn);
        m_settingsEditor->setWorkspace(m_projectRoot);
        connect(m_settingsEditor, &SettingsEditor::settingChanged, this, &IdePage::onSettingChanged);
        connect(m_settingsEditor, &SettingsEditor::signInRequested, this, &IdePage::signInRequested);
        connect(m_settingsEditor, &SettingsEditor::signOutRequested, this, &IdePage::signOutRequested);
        connect(m_settingsEditor, &SettingsEditor::agentSettingsRequested, this, &IdePage::agentSettingsRequested);
        connect(m_settingsEditor, &SettingsEditor::openKeybindingsRequested, this, &IdePage::showKeybindings);
        dropWelcome();
        const int idx = pane->addTab(m_settingsEditor, iconFor(QStringLiteral("settings")), QStringLiteral("Settings"));
        pane->setTabToolTip(idx, QStringLiteral("Settings"));
        pane->setCurrentWidget(m_settingsEditor);
        m_activeEditorPane = pane;
        m_settingsEditor->selectCategory(category.isEmpty() ? QStringLiteral("commonlyUsed") : category);
    } else {
        if (QTabWidget *owner = paneForWidget(m_settingsEditor)) {
            owner->setCurrentWidget(m_settingsEditor);
            m_activeEditorPane = owner;
        }
        if (!category.isEmpty()) m_settingsEditor->selectCategory(category);
    }
    if (category.isEmpty()) m_settingsEditor->focusSearch();
}

void IdePage::onSettingChanged(const QString &id, const QVariant &value)
{
    Q_UNUSED(value);
    if (id == QStringLiteral("workbench.colorTheme")) {
        updateTheme();
        return;
    }
    if (id == QStringLiteral("window.zoomLevel")) {
        m_uiDelta = m_settings->uiFontDelta();
        updateTheme();
        return;
    }
    if (id == QStringLiteral("git.enabled")) {
        const bool enabled = m_settings->setting(QStringLiteral("git.enabled"), true).toBool();
        for (QToolButton *button : m_activityButtons) {
            if (button->property("idePageIndex").toInt() == 2) button->setVisible(enabled);
        }
        if (!enabled && m_sidebar && m_sidebar->currentIndex() == 2) showActivityPage(0);
        if (enabled) refreshGit();
        else refreshGitStatusMap();
        return;
    }
    if (id == QStringLiteral("git.autorefresh")) {
        if (m_settings->setting(QStringLiteral("git.autorefresh"), true).toBool()) refreshGitStatusMap();
        return;
    }
    if (id == QStringLiteral("workbench.editor.showTabs")) {
        applyWorkbenchSettings();
        return;
    }
    if (id == QStringLiteral("workbench.reduceMotion")) {
        applyWorkbenchSettings();
        return;
    }
    applySettingsToWorkbench();
}

void IdePage::applyEditorSettingsTo(CodeEditor *ed)
{
    if (!ed) return;
    ed->setFontSize(m_settings->editorFontSize());
    ed->setIndentWidth(m_settings->editorIndentSize());
    ed->setFontFamily(m_settings->setting(QStringLiteral("editor.fontFamily"), QStringLiteral("JetBrains Mono")).toString());
    ed->setFontWeight(m_settings->setting(QStringLiteral("editor.fontWeight"), QStringLiteral("normal")).toString());
    ed->setFontLigatures(m_settings->setting(QStringLiteral("editor.fontLigatures"), false).toBool());
    ed->setLetterSpacing(m_settings->setting(QStringLiteral("editor.letterSpacing"), 0).toInt());
    ed->setInsertSpaces(m_settings->setting(QStringLiteral("editor.insertSpaces"), true).toBool());
    ed->setAutoIndentEnabled(m_settings->setting(QStringLiteral("editor.autoIndent"), true).toBool());
    ed->setWordWrapEnabled(m_settings->setting(QStringLiteral("editor.wordWrap"), QStringLiteral("off")).toString()
                           == QStringLiteral("on"));
    ed->setRenderWhitespace(m_settings->setting(QStringLiteral("editor.renderWhitespace"), QStringLiteral("none")).toString());
    ed->setLineNumbersMode(m_settings->setting(QStringLiteral("editor.lineNumbers"), QStringLiteral("on")).toString());
    ed->setRenderLineHighlight(m_settings->setting(QStringLiteral("editor.renderLineHighlight"), QStringLiteral("line")).toString());
    ed->setBracketMatchingEnabled(m_settings->setting(QStringLiteral("editor.matchBrackets"), true).toBool());
    ed->setAutoClosingBrackets(m_settings->setting(QStringLiteral("editor.autoClosingBrackets"), true).toBool());
    ed->setMinimapVisible(m_settings->setting(QStringLiteral("editor.minimap.enabled"), true).toBool());
    ed->setIndentGuidesVisible(m_settings->setting(QStringLiteral("editor.guides.indentation"), true).toBool());
    ed->setQuickSuggestions(m_settings->setting(QStringLiteral("editor.quickSuggestions"), true).toBool());
    ed->setSmoothScrolling(m_settings->setting(QStringLiteral("editor.smoothScrolling"), true).toBool());
    ed->setMouseWheelZoom(m_settings->setting(QStringLiteral("editor.mouseWheelZoom"), false).toBool());
    ed->setBreadcrumbVisible(m_settings->setting(QStringLiteral("breadcrumbs.enabled"), true).toBool());
    ed->setTrimTrailingWhitespace(m_settings->setting(QStringLiteral("files.trimTrailingWhitespace"), false).toBool());
    ed->setInsertFinalNewline(m_settings->setting(QStringLiteral("files.insertFinalNewline"), false).toBool());
    ed->setSeedFindFromSelection(m_settings->setting(QStringLiteral("editor.find.seedSearchStringFromSelection"), true).toBool());
    ed->setFindLoopEnabled(m_settings->setting(QStringLiteral("editor.find.loop"), true).toBool());
}

void IdePage::applyWorkbenchSettings()
{
    m_uiDelta = m_settings->uiFontDelta();
    if (m_settingsEditor) m_settingsEditor->retheme();

    const QString side = m_settings->setting(QStringLiteral("workbench.sideBar.location"), QStringLiteral("left")).toString();
    if (m_mainSplit && m_sideWrap) {
        const int desired = side == QStringLiteral("right") ? m_mainSplit->count() - 1 : 0;
        if (m_mainSplit->indexOf(m_sideWrap) != desired) moveSidebarRight(side == QStringLiteral("right"));
    }
    if (m_activityBar) {
        m_activityBar->setVisible(m_settings->setting(QStringLiteral("workbench.activityBar.location"),
                                                      QStringLiteral("default")).toString() != QStringLiteral("hidden"));
    }
    if (m_statusBar) {
        m_statusBar->setVisible(m_settings->setting(QStringLiteral("workbench.statusBar.visible"), true).toBool());
    }
    if (m_menuBar) {
        m_menuBar->setVisible(m_settings->setting(QStringLiteral("window.menuBarVisibility"),
                                                  QStringLiteral("visible")).toString() != QStringLiteral("hidden"));
    }
    const bool showTabs = m_settings->setting(QStringLiteral("workbench.editor.showTabs"),
                                              QStringLiteral("multiple")).toString() != QStringLiteral("none");
    for (QTabWidget *pane : m_editorPanes) {
        if (pane && pane->tabBar()) pane->tabBar()->setVisible(showTabs);
    }
    if (m_explorer) {
        m_explorer->setIndentation(qBound(4, m_settings->setting(QStringLiteral("workbench.tree.indent"), 12).toInt(), 32));
    }
    lazycoder::setUiAnimationsEnabled(m_settings->setting(QStringLiteral("workbench.reduceMotion"),
                                                          QStringLiteral("auto")).toString() != QStringLiteral("on"));
    if (m_terminal) {
        m_terminal->setTerminalFontSize(m_settings->setting(QStringLiteral("terminal.integrated.fontSize"), 10).toInt());
        m_terminal->setTerminalFontFamily(m_settings->setting(QStringLiteral("terminal.integrated.fontFamily"),
                                                              QStringLiteral("JetBrains Mono")).toString());
        m_terminal->setScrollbackLines(m_settings->setting(QStringLiteral("terminal.integrated.scrollback"), 12000).toInt());
    }
    if (m_search) {
        m_search->setSmartCase(m_settings->setting(QStringLiteral("search.smartCase"), true).toBool());
        m_search->setUseIgnoreFiles(m_settings->setting(QStringLiteral("search.useIgnoreFiles"), true).toBool());
    }
    const bool gitEnabled = m_settings->setting(QStringLiteral("git.enabled"), true).toBool();
    for (QToolButton *button : m_activityButtons) {
        if (button->property("idePageIndex").toInt() == 2) button->setVisible(gitEnabled);
    }
    if (!gitEnabled && m_sidebar && m_sidebar->currentIndex() == 2) showActivityPage(0);
}

void IdePage::applySettingsToWorkbench()
{
    m_editorFontSize = m_settings->editorFontSize();
    m_editorIndentSize = m_settings->editorIndentSize();
    for (CodeEditor *ed : openEditors()) {
        applyEditorSettingsTo(ed);
        ed->refreshHighlighting();
    }
    reconfigureAutoSave();
    applyWorkbenchSettings();
    updateTheme();
}

void IdePage::showKeybindings()
{
    KeybindingsPage dlg(this);
    dlg.setBindings({{QStringLiteral("file.save"), QStringLiteral("File: Save"), QKeySequence(QStringLiteral("Ctrl+S"))},
                     {QStringLiteral("view.palette"), QStringLiteral("View: Command Palette"),
                      QKeySequence(QStringLiteral("Ctrl+Shift+P"))},
                     {QStringLiteral("file.close"), QStringLiteral("File: Close Tab"), QKeySequence(QStringLiteral("Ctrl+W"))},
                     {QStringLiteral("view.quickOpen"), QStringLiteral("File: Quick Open"), QKeySequence(QStringLiteral("Ctrl+P"))},
                     {QStringLiteral("view.panel"), QStringLiteral("View: Toggle Panel"), QKeySequence(QStringLiteral("Ctrl+J"))}});
    dlg.exec();
}

void IdePage::showGitDiff()
{
    auto *ed = activeEditor();
    if (!ed || ed->filePath().isEmpty()) return;
    if (ed->isLargeFile()) {
        QMessageBox::information(this, QStringLiteral("Git Diff"),
                                 QStringLiteral("This file is too large to diff in the editor."));
        return;
    }
    QProcess top;
    top.setProcessEnvironment(ChildEnv::sanitized());
    top.setWorkingDirectory(QFileInfo(ed->filePath()).dir().absolutePath());
    top.start(QStringLiteral("git"), {QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")});
    QString repoRoot = m_projectRoot;
    if (top.waitForFinished(10000) && top.exitCode() == 0)
        repoRoot = QDir::cleanPath(QString::fromUtf8(top.readAllStandardOutput()).trimmed());
    const QString rel = QDir(repoRoot).relativeFilePath(ed->filePath());
    QProcess p;
    p.setProcessEnvironment(ChildEnv::sanitized());
    p.setWorkingDirectory(repoRoot);
    p.start(QStringLiteral("git"), {QStringLiteral("show"), QStringLiteral("HEAD:") + rel});
    const bool headOk = p.waitForFinished(10000) && p.exitCode() == 0;
    const QString head = headOk ? QString::fromUtf8(p.readAllStandardOutput()) : QString();
    QTabWidget *pane = activeEditorPane();
    auto *diff = new DiffViewer(pane);
    diff->setTexts(head, ed->toPlainText(), QStringLiteral("HEAD"), ed->filePath());
    const QString diffName = QFileInfo(ed->filePath()).fileName();
    const int diffIndex = pane->addTab(diff, FileIcons::iconForFile(diffName),
                                       QStringLiteral("diff: ") + diffName);
    pane->setTabToolTip(diffIndex, ed->filePath());
    pane->setCurrentWidget(diff);
}

void IdePage::openGitDiffTab(const QString &absPath, bool staged, bool untracked)
{
    if (absPath.isEmpty()) return;
    const QString fileName = QFileInfo(absPath).fileName();
    const QString startDir = QFileInfo(absPath).absolutePath();
    QString repoRoot = m_projectRoot;
    auto runGit = [](const QString &dir, const QStringList &args, bool *ok = nullptr) {
        QProcess p;
        p.setProcessEnvironment(ChildEnv::sanitized());
        p.setWorkingDirectory(dir);
        p.start(QStringLiteral("git"), args);
        const bool finished = p.waitForFinished(15000);
        if (!finished) {
            p.kill();
            p.waitForFinished(1000);
        }
        if (ok) *ok = finished && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
        return QString::fromUtf8(p.readAllStandardOutput());
    };
    bool topOk = false;
    const QString top = runGit(startDir, {QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")}, &topOk).trimmed();
    if (topOk && !top.isEmpty()) repoRoot = QDir::cleanPath(top);
    if (repoRoot.isEmpty()) repoRoot = startDir;
    const QString rel = QDir(repoRoot).relativeFilePath(absPath);

    QString current;
    const QFileInfo fi(absPath);
    if (fi.exists() && fi.isFile() && fi.size() <= 5 * 1024 * 1024) {
        QFile f(absPath);
        if (f.open(QIODevice::ReadOnly)) current = QString::fromUtf8(f.readAll());
    }
    auto gitShow = [&](const QString &spec) {
        bool ok = false;
        const QString text = runGit(repoRoot, {QStringLiteral("show"), spec}, &ok);
        return ok ? text : QString();
    };
    const QString headText = gitShow(QStringLiteral("HEAD:") + rel);
    const QString indexText = gitShow(QStringLiteral(":") + rel);

    QString left;
    QString right;
    QString leftTitle;
    QString rightTitle;
    if (untracked) {
        left = QString();
        right = current;
        leftTitle = QStringLiteral("Empty");
        rightTitle = fileName;
    } else if (staged) {
        left = headText;
        right = indexText;
        leftTitle = QStringLiteral("HEAD");
        rightTitle = QStringLiteral("Index");
    } else {
        bool indexOk = false;
        runGit(repoRoot, {QStringLiteral("cat-file"), QStringLiteral("-e"), QStringLiteral(":") + rel}, &indexOk);
        left = indexOk ? indexText : headText;
        right = current;
        leftTitle = indexOk ? QStringLiteral("Index") : QStringLiteral("HEAD");
        rightTitle = QStringLiteral("Working Tree");
    }
    const QString key = rel + QLatin1Char('|') + (staged ? QStringLiteral("staged")
                                                         : untracked ? QStringLiteral("untracked")
                                                                     : QStringLiteral("working"));
    QTabWidget *pane = activeEditorPane();
    if (!pane) pane = m_tabs;
    if (!pane) return;
    for (int i = 0; i < pane->count(); ++i) {
        auto *existing = qobject_cast<DiffViewer *>(pane->widget(i));
        if (existing && existing->property("gitDiffKey").toString() == key) {
            existing->setTexts(left, right, leftTitle, rightTitle);
            pane->setCurrentWidget(existing);
            return;
        }
    }
    dropWelcome();
    auto *diff = new DiffViewer(pane);
    diff->setProperty("gitDiffKey", key);
    diff->setTexts(left, right, leftTitle, rightTitle);
    const int diffIndex = pane->addTab(diff, FileIcons::iconForFile(fileName),
                                       QStringLiteral("diff: ") + fileName);
    pane->setTabToolTip(diffIndex, absPath);
    pane->setCurrentWidget(diff);
    m_activeEditorPane = pane;
}

void IdePage::openGitHistoryDiffTab(const QString &commit, const QString &parent, const QString &relPath)
{
    if (commit.isEmpty() || relPath.isEmpty()) return;
    QString repoRoot = m_projectRoot;
    auto runGit = [](const QString &dir, const QStringList &args, bool *ok = nullptr) {
        QProcess p;
        p.setProcessEnvironment(ChildEnv::sanitized());
        p.setWorkingDirectory(dir);
        p.start(QStringLiteral("git"), args);
        const bool finished = p.waitForFinished(15000);
        if (!finished) {
            p.kill();
            p.waitForFinished(1000);
        }
        if (ok) *ok = finished && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
        return QString::fromUtf8(p.readAllStandardOutput());
    };
    bool topOk = false;
    const QString top = runGit(repoRoot, {QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")}, &topOk).trimmed();
    if (topOk && !top.isEmpty()) repoRoot = QDir::cleanPath(top);
    auto show = [&](const QString &spec, bool *ok = nullptr) {
        return runGit(repoRoot, {QStringLiteral("show"), spec}, ok);
    };
    bool leftOk = false;
    const QString left = parent.isEmpty() ? QString() : show(parent + QLatin1Char(':') + relPath, &leftOk);
    bool rightOk = false;
    const QString right = show(commit + QLatin1Char(':') + relPath, &rightOk);
    const QString fileName = QFileInfo(relPath).fileName();
    const QString leftTitle = parent.isEmpty() ? QStringLiteral("Empty") : parent.left(7);
    const QString rightTitle = commit.left(7);
    const QString key = QStringLiteral("history|") + commit + QLatin1Char('|') + relPath;
    QTabWidget *pane = activeEditorPane();
    if (!pane) pane = m_tabs;
    if (!pane) return;
    for (int i = 0; i < pane->count(); ++i) {
        auto *existing = qobject_cast<DiffViewer *>(pane->widget(i));
        if (existing && existing->property("gitDiffKey").toString() == key) {
            existing->setTexts(leftOk || parent.isEmpty() ? left : QString(), rightOk ? right : QString(),
                               leftTitle, rightTitle);
            pane->setCurrentWidget(existing);
            return;
        }
    }
    dropWelcome();
    auto *diff = new DiffViewer(pane);
    diff->setProperty("gitDiffKey", key);
    diff->setTexts(leftOk || parent.isEmpty() ? left : QString(), rightOk ? right : QString(),
                   leftTitle, rightTitle);
    const int diffIndex = pane->addTab(diff, FileIcons::iconForFile(fileName),
                                       QStringLiteral("diff: %1 @ %2").arg(fileName, commit.left(7)));
    pane->setTabToolTip(diffIndex, relPath);
    pane->setCurrentWidget(diff);
    m_activeEditorPane = pane;
}

void IdePage::revealInExplorer(const QString &absPath)
{
    if (!m_explorer || !m_fsModel || m_projectRoot.isEmpty()) return;
    QString target = absPath;
    if (target.isEmpty() || !QFileInfo::exists(target))
        target = QFileInfo(target).absolutePath();
    if (!QFileInfo::exists(target)) target = m_projectRoot;
    showActivityPage(0);
    if (!m_explorer) return;
    m_fsModel->setRootPath(m_projectRoot);
    const QModelIndex root = m_fsModel->index(m_projectRoot);
    m_explorer->setRootIndex(root);
    auto reveal = [this, target] {
        if (!m_explorer || !m_fsModel) return;
        const QModelIndex idx = m_fsModel->index(target);
        if (!idx.isValid()) return;
        QModelIndex parent = idx.parent();
        while (parent.isValid() && parent != m_explorer->rootIndex()) {
            m_explorer->expand(parent);
            parent = parent.parent();
        }
        m_explorer->setCurrentIndex(idx);
        m_explorer->scrollTo(idx);
        m_explorer->setFocus(Qt::OtherFocusReason);
    };
    reveal();
    QTimer::singleShot(160, this, reveal);
}

void IdePage::updateScmBadge(int count)
{
    if (!m_scmBadge) return;
    if (count <= 0) {
        m_scmBadge->hide();
        return;
    }
    const ThemeManager &t = ThemeManager::instance();
    m_scmBadge->setStyleSheet(QStringLiteral("QLabel { background: %1; color: %2; border-radius: 8px; font-size: 9px; font-weight: 700; padding: 0 3px; }")
                                  .arg(t.color(ThemeKeys::accent).name(),
                                       t.color(ThemeKeys::accentForeground).name()));
    m_scmBadge->setText(count > 99 ? QStringLiteral("99+") : QString::number(count));
    m_scmBadge->adjustSize();
    const int w = qMax(16, m_scmBadge->sizeHint().width());
    m_scmBadge->setFixedSize(w, 16);
    m_scmBadge->move(48 - w - 5, 5);
    m_scmBadge->show();
    m_scmBadge->raise();
}

void IdePage::formatDocument()
{
    CodeEditor *ed = activeEditor();
    if (!ed) return;
    ed->formatDocument();
}

void IdePage::zoomTextIn()
{
    m_editorFontSize = qMin(28, m_editorFontSize + 1);
    m_settings->setEditorFontSize(m_editorFontSize);
    applyEditorFontSize();
}

void IdePage::zoomTextOut()
{
    m_editorFontSize = qMax(8, m_editorFontSize - 1);
    m_settings->setEditorFontSize(m_editorFontSize);
    applyEditorFontSize();
}

void IdePage::zoomUiIn()
{
    m_uiDelta = qMin(8, m_uiDelta + 1);
    m_settings->setUiFontDelta(m_uiDelta);
    updateTheme();
}

void IdePage::zoomUiOut()
{
    m_uiDelta = qMax(-3, m_uiDelta - 1);
    m_settings->setUiFontDelta(m_uiDelta);
    updateTheme();
}

void IdePage::resetZoom()
{
    m_editorFontSize = 11;
    m_uiDelta = 0;
    m_settings->setEditorFontSize(m_editorFontSize);
    m_settings->setUiFontDelta(0);
    applyEditorFontSize();
    updateTheme();
}

void IdePage::applyEditorFontSize()
{
    for (CodeEditor *ed : openEditors()) applyEditorSettingsTo(ed);
}

void IdePage::applyUiScale()
{
    updateTheme();
}

void IdePage::updateBreadcrumb()
{
    const QString root = m_projectRoot.isEmpty() ? QString() : QDir(m_projectRoot).absolutePath();
    for (CodeEditor *ed : openEditors()) {
        if (!ed) continue;
        if (ed->filePath().isEmpty()) {
            ed->setBreadcrumbPath(QString());
            continue;
        }
        const QString full = QFileInfo(ed->filePath()).absoluteFilePath();
        QString rel = full;
        if (!root.isEmpty() && full.startsWith(root + QLatin1Char('/')))
            rel = full.mid(root.size() + 1);
        else
            rel = QFileInfo(full).fileName();
        ed->setBreadcrumbPath(QDir::fromNativeSeparators(rel));
    }
    updateStatusBar();
}

void IdePage::updateStatusBar()
{
    auto *ed = activeEditor();
    if (ed) {
        const QTextCursor c = ed->textCursor();
        if (m_cursorLabel)
            m_cursorLabel->setText(QStringLiteral("Ln %1, Col %2    Spaces: %3    UTF-8")
                                       .arg(c.blockNumber() + 1)
                                       .arg(c.positionInBlock() + 1)
                                       .arg(m_editorIndentSize));
        if (m_languageLabel) {
            const LanguageDefinition *def = LanguageRegistry::instance().language(ed->languageId());
            m_languageLabel->setText(def ? def->name : (ed->languageId().isEmpty() ? QStringLiteral("Plain Text")
                                                                                  : ed->languageId()));
        }
        bool showInstallHint = false;
        if (m_languageInstallHint && m_extHost && ed->languageId().isEmpty()
            && !ed->filePath().isEmpty()) {
            const QString content = ed->isLargeFile() ? QString() : ed->toPlainText().left(8192);
            const ExtensionCatalogEntry *entry = m_extHost->suggestionForFile(ed->filePath(), content);
            if (entry && !m_extHost->isInstalled(entry->id)
                && !m_promptedExtensions.contains(entry->id)) {
                m_languageInstallHint->setText(QStringLiteral("Install %1 extension").arg(entry->name));
                m_languageInstallHint->setToolTip(entry->description);
                m_languageInstallHint->show();
                showInstallHint = true;
            }
        }
        if (m_languageInstallHint && !showInstallHint) m_languageInstallHint->hide();
    } else {
        if (m_cursorLabel) m_cursorLabel->clear();
        if (m_languageLabel) m_languageLabel->clear();
        if (m_languageInstallHint) m_languageInstallHint->hide();
    }
}

void IdePage::loadTasks()
{
    if (!m_tasks) return;
    QList<TaskDef> defs;
    const QStringList candidates = {
        m_projectRoot + QStringLiteral("/.lazycoder/tasks.json"),
        m_projectRoot + QStringLiteral("/.vscode/tasks.json"),
    };
    for (const QString &path : candidates) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) continue;
        const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
        for (const QJsonValue &value : root.value(QStringLiteral("tasks")).toArray()) {
            const QJsonObject task = value.toObject();
            TaskDef def;
            def.label = task.value(QStringLiteral("label")).toString();
            if (def.label.isEmpty()) continue;
            const QJsonObject command = task.value(QStringLiteral("command")).toObject();
            if (command.contains(QStringLiteral("command"))) {
                def.command = command.value(QStringLiteral("command")).toString();
                for (const QJsonValue &arg : command.value(QStringLiteral("args")).toArray())
                    def.args.append(arg.toString());
            } else {
                def.command = task.value(QStringLiteral("command")).toString();
                for (const QJsonValue &arg : task.value(QStringLiteral("args")).toArray())
                    def.args.append(arg.toString());
            }
            if (!def.command.isEmpty()) defs.append(def);
        }
        if (!defs.isEmpty()) break;
    }
    m_tasks->setTasks(defs);
}

void IdePage::runTask()
{
    loadTasks();
    const QList<TaskDef> tasks = m_tasks ? m_tasks->tasks() : QList<TaskDef>();
    if (tasks.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Run Task"),
                                 QStringLiteral("No tasks found. Add .lazycoder/tasks.json or .vscode/tasks.json with a \"tasks\" array."));
        return;
    }
    QStringList labels;
    for (const TaskDef &t : tasks) labels.append(t.label);
    bool ok = false;
    const QString chosen = QInputDialog::getItem(this, QStringLiteral("Run Task"), QStringLiteral("Task:"), labels, 0, false, &ok);
    if (!ok || chosen.isEmpty()) return;
    if (m_taskStatusLabel) m_taskStatusLabel->setText(QStringLiteral("Task: ") + chosen);
    showOutput();
    if (m_output) m_output->append(QStringLiteral("tasks"), QStringLiteral("$ ") + chosen);
    m_tasks->run(chosen);
}

void IdePage::runActiveFile()
{
    if (!m_codeRunner) return;
    CodeEditor *ed = activeEditor();
    if (!ed || ed->filePath().isEmpty()) {
        showOutput();
        if (m_output) m_output->appendError(QStringLiteral("Run"), QStringLiteral("Open a source file to run it."));
        return;
    }
    if (ed->isDirty()) ed->save();
    showOutput();
    if (m_output) {
        m_output->showChannel(QStringLiteral("Run"));
        m_output->clearChannel(QStringLiteral("Run"));
    }
    m_codeRunner->runFile(ed->filePath(), m_projectRoot);
}

void IdePage::stopRunningCode()
{
    if (!m_codeRunner) return;
    m_codeRunner->stop();
    if (m_output) {
        m_output->append(QStringLiteral("Run"), QStringLiteral("[Stopped]\n"));
        m_output->setRunningStatus(false, QStringLiteral("Stopped"));
    }
    if (m_taskStatusLabel) m_taskStatusLabel->clear();
}

void IdePage::analyzeActiveFile()
{
    if (!m_diagnostics) return;
    CodeEditor *ed = activeEditor();
    if (!ed || ed->filePath().isEmpty() || ed->isLargeFile()) return;
    m_diagnostics->analyzeFile(ed->filePath(), ed->toPlainText(), !ed->isDirty());
}

void IdePage::onLspDiagnostics(const QString &uri, const QList<QJsonObject> &items)
{
    if (!m_problems) return;
    QString file = uri;
    if (file.startsWith(QStringLiteral("file://"))) file = QUrl(file).toLocalFile();
    QList<Diagnostic> diags;
    for (const QJsonObject &it : items) {
        const QJsonObject range = it.value(QStringLiteral("range")).toObject();
        const QJsonObject start = range.value(QStringLiteral("start")).toObject();
        Diagnostic d{file, start.value(QStringLiteral("line")).toInt() + 1,
                     start.value(QStringLiteral("character")).toInt() + 1,
                     QString::number(it.value(QStringLiteral("severity")).toInt()),
                     it.value(QStringLiteral("message")).toString(),
                     it.value(QStringLiteral("source")).toString()};
        diags.append(d);
    }
    m_problems->setFileDiagnostics(file, diags);
    for (CodeEditor *ed : openEditors())
        if (ed->filePath() == file) ed->showDiagnostics(items);
}

QString IdePage::formatProblemsContext(const QList<Diagnostic> &items) const
{
    if (items.isEmpty()) return {};
    int errors = 0, warnings = 0;
    QMap<QString, QList<Diagnostic>> byFile;
    for (const auto &d : items) {
        byFile[d.file].append(d);
        const int sev = d.severity.toInt();
        if (sev == 1) ++errors;
        else if (sev == 2) ++warnings;
    }

    QString out;
    out += QStringLiteral("Workspace problems detected: %1 error(s), %2 warning(s) across %3 file(s).\n")
               .arg(errors)
               .arg(warnings)
               .arg(byFile.size());

    int shownFiles = 0;
    for (auto it = byFile.constBegin(); it != byFile.constEnd() && shownFiles < 12; ++it, ++shownFiles) {
        const QString file = it.key();
        const QString rel = (!m_projectRoot.isEmpty())
            ? QDir(m_projectRoot).relativeFilePath(file)
            : file;
        out += QStringLiteral("\n### %1\n").arg(rel);

        // Read lines once from open editor (preferred, includes unsaved changes) or disk.
        QStringList fileLines;
        bool loaded = false;
        for (CodeEditor *ed : openEditors()) {
            if (ed->filePath() == file) {
                fileLines = ed->toPlainText().split(QLatin1Char('\n'));
                loaded = true;
                break;
            }
        }
        if (!loaded) {
            QFile f(file);
            if (f.open(QIODevice::ReadOnly) && f.size() < 512 * 1024) {
                fileLines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
            }
        }

        int shownDiags = 0;
        for (const auto &d : it.value()) {
            if (++shownDiags > 20) {
                out += QStringLiteral("- …and %1 more problem(s) in this file\n")
                           .arg(it.value().size() - 20);
                break;
            }
            const QString sevLabel = d.severity == QStringLiteral("1") ? QStringLiteral("ERROR")
                                   : d.severity == QStringLiteral("2") ? QStringLiteral("WARNING")
                                                                       : QStringLiteral("INFO");
            out += QStringLiteral("- [%1] line %2, col %3: %4\n")
                       .arg(sevLabel)
                       .arg(d.line)
                       .arg(d.column)
                       .arg(d.message);
            if (!fileLines.isEmpty() && d.line >= 1 && d.line <= fileLines.size()) {
                const int lo = qMax(0, d.line - 3);
                const int hi = qMin(int(fileLines.size() - 1), d.line + 1);
                out += QStringLiteral("  ```\n");
                for (int ln = lo; ln <= hi; ++ln) {
                    out += QStringLiteral("  %1%2: %3\n")
                               .arg(ln + 1 == d.line ? QStringLiteral("> ") : QStringLiteral("  "))
                               .arg(ln + 1)
                               .arg(fileLines.at(ln));
                }
                out += QStringLiteral("  ```\n");
            }
        }
    }
    return out;
}

QString IdePage::currentProblemsSummary() const
{
    if (!m_problems) return {};
    return formatProblemsContext(m_problems->allDiagnostics());
}

void IdePage::sendProblemsToAgent(const QList<Diagnostic> &items)
{
    if (items.isEmpty()) return;
    showAiChatPanel();
    const QString prompt = QStringLiteral(
        "Please fix all of the following problems in the workspace. "
        "Review each file and location carefully, make minimal accurate edits, "
        "and verify there are no remaining syntax or build errors.\n\n")
        + formatProblemsContext(items);
    emit sendPromptToAiChatRequested(m_projectRoot, prompt);
}

void IdePage::onHoverResult(const QString &text)
{
    QToolTip::showText(QCursor::pos(), text);
}

void IdePage::refreshGitStatusMap()
{
    if (!m_gitStatus || !m_explorerDelegate) return;
    if (!m_settings->setting(QStringLiteral("git.enabled"), true).toBool()) {
        m_gitStatus->refresh(QString());
        m_explorerDelegate->setGitStatus({}, {});
        updateScmBadge(0);
        return;
    }
    m_gitStatus->refresh(m_projectRoot);
    m_explorerDelegate->setGitStatus(m_gitStatus->files(), m_gitStatus->dirtyDirs());
}

void IdePage::refreshGit()
{
    if (!m_settings->setting(QStringLiteral("git.enabled"), true).toBool()) return;
    refreshGitStatusMap();
    if (m_git) m_git->refresh();
    if (m_timeline) m_timeline->refresh();
    if (m_artifactPanel) m_artifactPanel->refresh();
    if (m_worktreePanel) m_worktreePanel->manager()->refresh();
}

void IdePage::reloadExtensionContributions()
{
    if (!m_extHost) return;
    if (m_snippets) m_snippets->scan();
    m_extHost->applyContributions();
    if (m_servers) m_servers->reloadFromRegistry();
    for (CodeEditor *ed : openEditors()) {
        ed->reloadLanguageFromRegistry();
        ed->refreshHighlighting();
    }
    updateAiChatAvailability();
}

void IdePage::maybeSuggestExtension(const QString &path, CodeEditor *editor)
{
    if (!m_extHost || !m_extToast || path.isEmpty() || !editor) return;
    if (m_settings->setting(QStringLiteral("extensions.ignoreRecommendations"), false).toBool()) return;
    if (m_extToast->isInstalling()) return;
    if (!editor->languageId().isEmpty()) return;
    const QString content = editor->toPlainText().left(8192);
    const ExtensionCatalogEntry *entry = m_extHost->suggestionForFile(path, content);
    if (!entry) return;
    if (m_promptedExtensions.contains(entry->id)) return;
    if (m_extHost->isInstalled(entry->id)) return;
    if (m_extToast->isVisible() && m_extToast->currentId() == entry->id) return;
    const qint64 autoDismissedAt = m_autoDismissedAtMs.value(entry->id, 0);
    if (autoDismissedAt > 0
        && QDateTime::currentMSecsSinceEpoch() - autoDismissedAt < 15000)
        return;
    showExtensionSuggestion(*entry);
}

void IdePage::showExtensionSuggestion(const ExtensionCatalogEntry &entry)
{
    if (!m_extToast) return;
    m_autoDismissedAtMs.remove(entry.id);
    m_extToast->showSuggestion(entry);
}

void IdePage::buildAiChatDock()
{
    if (!m_mainSplit || m_aiChatDock) return;
    m_aiChatDock = new QWidget(m_mainSplit);
    m_aiChatDock->setObjectName(QStringLiteral("ideAiChatDock"));
    m_aiChatDock->setMinimumWidth(360);
    auto *outer = new QVBoxLayout(m_aiChatDock);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    m_aiChatHeader = new QWidget(m_aiChatDock);
    m_aiChatHeader->setObjectName(QStringLiteral("ideAiChatHeader"));
    auto *headerLayout = new QHBoxLayout(m_aiChatHeader);
    headerLayout->setContentsMargins(12, 8, 8, 8);
    headerLayout->setSpacing(8);
    auto *icon = new QLabel(m_aiChatHeader);
    icon->setPixmap(iconFor(QStringLiteral("sparkles")).pixmap(18, 18));
    headerLayout->addWidget(icon);
    auto *titles = new QWidget(m_aiChatHeader);
    auto *titleLayout = new QVBoxLayout(titles);
    titleLayout->setContentsMargins(0, 0, 0, 0);
    titleLayout->setSpacing(0);
    auto *title = new QLabel(QStringLiteral("AI CHAT"), titles);
    title->setObjectName(QStringLiteral("ideSectionTitle"));
    m_aiChatSubtitle = new QLabel(QStringLiteral("No project open"), titles);
    m_aiChatSubtitle->setObjectName(QStringLiteral("ideAiChatSub"));
    titleLayout->addWidget(title);
    titleLayout->addWidget(m_aiChatSubtitle);
    headerLayout->addWidget(titles, 1);
    auto *newChat = new QPushButton(QStringLiteral("New"), m_aiChatHeader);
    newChat->setObjectName(QStringLiteral("ideAiChatAction"));
    newChat->setFlat(true);
    newChat->setCursor(Qt::PointingHandCursor);
    newChat->setToolTip(QStringLiteral("Start a new chat for this project"));
    connect(newChat, &QPushButton::clicked, this, [this] {
        if (!m_projectRoot.isEmpty()) emit newAiChatRequested(m_projectRoot);
    });
    headerLayout->addWidget(newChat);
    auto *closeButton = new QToolButton(m_aiChatHeader);
    closeButton->setObjectName(QStringLiteral("ideAiChatClose"));
    closeButton->setIcon(iconFor(QStringLiteral("close")));
    closeButton->setIconSize(QSize(14, 14));
    closeButton->setAutoRaise(true);
    closeButton->setFixedSize(26, 26);
    closeButton->setCursor(Qt::PointingHandCursor);
    closeButton->setToolTip(QStringLiteral("Hide AI Chat"));
    connect(closeButton, &QToolButton::clicked, this, [this] { setAiChatPanelVisible(false); });
    headerLayout->addWidget(closeButton);
    outer->addWidget(m_aiChatHeader);

    m_aiChatStack = new QStackedWidget(m_aiChatDock);
    m_aiChatEmpty = new QWidget(m_aiChatStack);
    auto *emptyLayout = new QVBoxLayout(m_aiChatEmpty);
    emptyLayout->setContentsMargins(24, 24, 24, 24);
    emptyLayout->setSpacing(8);
    emptyLayout->addStretch(1);
    auto *emptyIcon = new QLabel(m_aiChatEmpty);
    emptyIcon->setPixmap(iconFor(QStringLiteral("sparkles")).pixmap(34, 34));
    emptyIcon->setAlignment(Qt::AlignCenter);
    emptyLayout->addWidget(emptyIcon);
    m_aiChatEmptyTitle = new QLabel(QStringLiteral("Chat with LazyCoder AI"), m_aiChatEmpty);
    m_aiChatEmptyTitle->setObjectName(QStringLiteral("ideAiChatEmptyTitle"));
    m_aiChatEmptyTitle->setAlignment(Qt::AlignCenter);
    m_aiChatEmptyTitle->setWordWrap(true);
    emptyLayout->addWidget(m_aiChatEmptyTitle);
    m_aiChatEmptySub = new QLabel(
        QStringLiteral("Open a project folder in the IDE to chat about its code with the same agent, "
                       "models, tools, and theme as the LazyCoder desktop app."),
        m_aiChatEmpty);
    m_aiChatEmptySub->setObjectName(QStringLiteral("ideAiChatEmptySub"));
    m_aiChatEmptySub->setAlignment(Qt::AlignCenter);
    m_aiChatEmptySub->setWordWrap(true);
    emptyLayout->addWidget(m_aiChatEmptySub);
    emptyLayout->addStretch(1);

    m_aiChatHost = new QWidget(m_aiChatStack);
    m_aiChatHostLayout = new QVBoxLayout(m_aiChatHost);
    m_aiChatHostLayout->setContentsMargins(0, 0, 0, 0);
    m_aiChatHostLayout->setSpacing(0);
    m_aiChatStack->addWidget(m_aiChatEmpty);
    m_aiChatStack->addWidget(m_aiChatHost);
    m_aiChatStack->setCurrentWidget(m_aiChatEmpty);
    outer->addWidget(m_aiChatStack, 1);

    m_aiChatDock->hide();
    m_mainSplit->addWidget(m_aiChatDock);
    m_mainSplit->setStretchFactor(m_mainSplit->indexOf(m_aiChatDock), 0);
}

void IdePage::setAiChatFactory(AiChatFactory factory)
{
    m_aiChatFactory = std::move(factory);
    if (aiChatAvailable()) refreshAiChatPanel();
}

bool IdePage::aiChatAvailable() const
{
    return true;
}

bool IdePage::aiChatPanelVisible() const
{
    return m_aiChatDock && !m_aiChatDock->isHidden();
}

void IdePage::destroyAiChatWidget()
{
    if (m_aiChatWidget) {
        QWidget *widget = m_aiChatWidget;
        m_aiChatWidget = nullptr;
        if (m_aiChatHostLayout) m_aiChatHostLayout->removeWidget(widget);
        widget->hide();
        widget->deleteLater();
    }
    if (m_aiChatStack && m_aiChatEmpty) m_aiChatStack->setCurrentWidget(m_aiChatEmpty);
}

void IdePage::refreshAiChatPanel()
{
    destroyAiChatWidget();
    m_aiChatRootBuilt.clear();
    updateAiChatAvailability();
}

void IdePage::updateAiChatAvailability()
{
    if (!m_aiChatDock) return;
    if (m_aiChatActivity) m_aiChatActivity->setVisible(true);
    if (m_aiChatViewAction) m_aiChatViewAction->setVisible(true);
    const bool hasProject = !m_projectRoot.isEmpty() && QDir(m_projectRoot).exists();
    if (m_aiChatSubtitle) {
        m_aiChatSubtitle->setText(hasProject ? QFileInfo(m_projectRoot).fileName()
                                             : QStringLiteral("No project open"));
    }
    if (m_aiChatEmptyTitle && m_aiChatEmptySub) {
        if (hasProject) {
            m_aiChatEmptyTitle->setText(QStringLiteral("AI Chat is ready"));
            m_aiChatEmptySub->setText(QStringLiteral("The built-in project-scoped chat view is supplied by the LazyCoder desktop shell."));
        } else {
            m_aiChatEmptyTitle->setText(QStringLiteral("Chat with LazyCoder AI"));
            m_aiChatEmptySub->setText(QStringLiteral("Open a project folder in the IDE to chat about its code with the same agent, models, tools, and theme as the LazyCoder desktop app."));
        }
    }
    if (!hasProject) {
        if (m_aiChatRootBuilt != QStringLiteral("<no-project>") || m_aiChatWidget) {
            destroyAiChatWidget();
            m_aiChatRootBuilt = QStringLiteral("<no-project>");
        }
        return;
    }
    const bool rootChanged = m_aiChatRootBuilt != m_projectRoot;
    if (rootChanged || !m_aiChatWidget) {
        destroyAiChatWidget();
        m_aiChatRootBuilt = m_projectRoot;
        QWidget *widget = m_aiChatFactory ? m_aiChatFactory(m_projectRoot, m_aiChatHost) : nullptr;
        if (widget) {
            m_aiChatWidget = widget;
            if (m_aiChatHostLayout) m_aiChatHostLayout->addWidget(widget);
            widget->show();
            if (m_aiChatStack) m_aiChatStack->setCurrentWidget(m_aiChatHost);
        } else if (m_aiChatStack && m_aiChatEmpty) {
            m_aiChatStack->setCurrentWidget(m_aiChatEmpty);
        }
    }
    if (rootChanged) setAiChatPanelVisible(true);
}

void IdePage::setAiChatPanelVisible(bool visible)
{
    if (!m_aiChatDock) return;
    const bool alreadyVisible = !m_aiChatDock->isHidden();
    if (!visible && alreadyVisible && m_aiChatDock->width() > 100)
        m_savedAiChatWidth = m_aiChatDock->width();
    if (visible && alreadyVisible) {
        // Keep the user's current dock width untouched (e.g. when clicking
        // "Fix with Agent" while AI Chat is already open).
        if (m_aiChatDock->width() > 100) m_savedAiChatWidth = m_aiChatDock->width();
        return;
    }
    m_aiChatDock->setVisible(visible);
    if (m_aiChatActivity) {
        QSignalBlocker blocker(m_aiChatActivity);
        m_aiChatActivity->setChecked(visible);
    }
    if (m_aiChatViewAction) m_aiChatViewAction->setChecked(visible);
    updateLayoutToggleStates();
    if (!visible || !m_mainSplit) return;
    const int total = m_mainSplit->width() > 0 ? m_mainSplit->width() : 1200;
    const bool sideVisible = m_sideWrap && !m_sideWrap->isHidden();
    const int side = sideVisible ? qBound(160, m_savedSidebarWidth, qMax(160, total / 2)) : 0;
    const int available = qMax(240, total - side);
    const int chat = qBound(320, m_savedAiChatWidth, qMax(320, available - 240));
    const int editor = qMax(240, total - side - chat);
    QList<int> sizes;
    for (int i = 0; i < m_mainSplit->count(); ++i) {
        QWidget *w = m_mainSplit->widget(i);
        if (w == m_sideWrap) sizes.append(side);
        else if (w == m_aiChatDock) sizes.append(chat);
        else sizes.append(editor);
    }
    if (!sizes.isEmpty()) m_mainSplit->setSizes(sizes);
}

void IdePage::showAiChatPanel()
{
    setAiChatPanelVisible(true);
}

void IdePage::toggleAiChatPanel()
{
    setAiChatPanelVisible(!aiChatPanelVisible());
}

void IdePage::hideDotGitRows(const QModelIndex &parent)
{
    if (!m_explorer || !m_fsModel || !parent.isValid()) return;
    const int rows = m_fsModel->rowCount(parent);
    for (int r = 0; r < rows; ++r) {
        const QModelIndex idx = m_fsModel->index(r, 0, parent);
        if (m_fsModel->fileName(idx) == QStringLiteral(".git"))
            m_explorer->setRowHidden(r, parent, true);
    }
}

QString IdePage::explorerDir() const
{
    if (!m_explorer || !m_fsModel) return m_projectRoot;
    const QModelIndex idx = m_explorer->currentIndex();
    if (idx.isValid()) {
        const QString path = m_fsModel->filePath(idx);
        if (m_fsModel->isDir(idx)) return path;
        return QFileInfo(path).dir().absolutePath();
    }
    return m_fsModel->rootPath();
}

void IdePage::newFileInDir(const QDir &dir)
{
    QString name = QStringLiteral("untitled.txt");
    for (int i = 2; QFile::exists(dir.filePath(name)); ++i)
        name = QStringLiteral("untitled-%1.txt").arg(i);
    QFile f(dir.filePath(name));
    if (!f.open(QIODevice::WriteOnly)) return;
    f.close();
    beginEditPath(f.fileName());
    refreshGitStatusMap();
}

void IdePage::newFolderInDir(const QDir &dir)
{
    QString name = QStringLiteral("new-folder");
    for (int i = 2; QDir(dir.filePath(name)).exists(); ++i)
        name = QStringLiteral("new-folder-%1").arg(i);
    QDir mutableDir(dir);
    if (!mutableDir.mkdir(name)) return;
    beginEditPath(mutableDir.filePath(name));
    refreshGitStatusMap();
}

void IdePage::newFileHere()
{
    newFileInDir(QDir(explorerDir()));
}

void IdePage::newFolderHere()
{
    newFolderInDir(QDir(explorerDir()));
}

void IdePage::beginEditPath(const QString &path)
{
    QTimer::singleShot(350, this, [this, path] {
        if (!m_fsModel || !m_explorer) return;
        const QModelIndex idx = m_fsModel->index(path);
        if (!idx.isValid()) return;
        m_explorer->setCurrentIndex(idx);
        m_explorer->scrollTo(idx);
        m_explorer->edit(idx);
    });
}

void IdePage::renameCurrent()
{
    if (m_explorer && m_explorer->currentIndex().isValid()) m_explorer->edit(m_explorer->currentIndex());
}

void IdePage::explorerMenu(const QPoint &pos)
{
    if (!m_explorer || !m_fsModel) return;
    const QModelIndex idx = m_explorer->indexAt(pos);
    const bool valid = idx.isValid();
    const QString base = valid ? m_fsModel->filePath(idx) : m_fsModel->rootPath();
    const bool isDir = !valid || m_fsModel->isDir(idx);
    const QDir dir(isDir ? base : QFileInfo(base).dir().absolutePath());

    QMenu menu(this);
    menu.setCursor(Qt::PointingHandCursor);

    QAction *openAct = nullptr;
    QAction *openSide = nullptr;
    QAction *openNewWin = nullptr;
    if (valid && !isDir) {
        openAct = menu.addAction(QStringLiteral("Open"));
        openSide = menu.addAction(QStringLiteral("Open to the Side"));
        openNewWin = menu.addAction(QStringLiteral("Open in New Window"));
        openSide->setEnabled(m_editorPanes.size() < 3);
        menu.addSeparator();
    }

    QAction *mkFile = menu.addAction(QStringLiteral("New File..."));
    QAction *mkDir = menu.addAction(QStringLiteral("New Folder..."));
    QAction *reveal = menu.addAction(QStringLiteral("Reveal in File Explorer"));
    QAction *openTerm = menu.addAction(QStringLiteral("Open in Integrated Terminal"));

    menu.addSeparator();
    QAction *cut = nullptr;
    QAction *copy = nullptr;
    QAction *paste = menu.addAction(QStringLiteral("Paste"));
    paste->setEnabled(!m_explorerClipboardPath.isEmpty() && QFileInfo::exists(m_explorerClipboardPath));
    if (valid) {
        cut = menu.addAction(QStringLiteral("Cut"));
        copy = menu.addAction(QStringLiteral("Copy"));
    }

    menu.addSeparator();
    QAction *copyPath = menu.addAction(QStringLiteral("Copy Path"));
    QAction *copyRel = menu.addAction(QStringLiteral("Copy Relative Path"));
    copyRel->setEnabled(!m_projectRoot.isEmpty());

    QAction *ren = nullptr;
    QAction *del = nullptr;
    if (valid) {
        menu.addSeparator();
        ren = menu.addAction(QStringLiteral("Rename..."));
        del = menu.addAction(QStringLiteral("Delete"));
    }

    auto copyPathRecursive = [](auto &&self, const QString &src, const QString &dst) -> bool {
        const QFileInfo fi(src);
        if (fi.isDir()) {
            if (!QDir().mkpath(dst)) return false;
            const QFileInfoList entries = QDir(src).entryInfoList(
                QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
            for (const QFileInfo &entry : entries) {
                if (!self(self, entry.absoluteFilePath(), dst + QLatin1Char('/') + entry.fileName()))
                    return false;
            }
            return true;
        }
        return QFile::copy(src, dst);
    };

    QAction *chosen = menu.exec(m_explorer->viewport()->mapToGlobal(pos));
    if (!chosen) return;
    if (openAct && chosen == openAct) {
        openFilePath(base);
    } else if (openSide && chosen == openSide) {
        openFileToSide(base);
    } else if (openNewWin && chosen == openNewWin) {
        openFileInNewWindow(base);
    } else if (chosen == mkFile) {
        newFileInDir(dir);
    } else if (chosen == mkDir) {
        newFolderInDir(dir);
    } else if (chosen == reveal) {
        revealInOsFileManager(base);
    } else if (chosen == openTerm) {
        openFolderInTerminal(dir.absolutePath());
    } else if (cut && chosen == cut) {
        m_explorerClipboardPath = base;
        m_explorerClipboardCut = true;
        emit statusMessage(QStringLiteral("Cut %1").arg(QFileInfo(base).fileName()));
    } else if (copy && chosen == copy) {
        m_explorerClipboardPath = base;
        m_explorerClipboardCut = false;
        emit statusMessage(QStringLiteral("Copied %1").arg(QFileInfo(base).fileName()));
    } else if (chosen == paste && !m_explorerClipboardPath.isEmpty()) {
        const QString src = m_explorerClipboardPath;
        const QString dst = uniqueExplorerTarget(dir.absolutePath(), QFileInfo(src).fileName());
        if (m_explorerClipboardCut) {
            if (moveExplorerItem(src, dir.absolutePath())) {
                m_explorerClipboardPath.clear();
                m_explorerClipboardCut = false;
            }
        } else if (copyPathRecursive(copyPathRecursive, src, dst)) {
            refreshGitStatusMap();
            emit statusMessage(QStringLiteral("Pasted %1").arg(QFileInfo(dst).fileName()));
        }
    } else if (chosen == copyPath) {
        QApplication::clipboard()->setText(QDir::toNativeSeparators(base));
        emit statusMessage(QStringLiteral("Copied path"));
    } else if (chosen == copyRel && !m_projectRoot.isEmpty()) {
        QApplication::clipboard()->setText(QDir(m_projectRoot).relativeFilePath(base));
        emit statusMessage(QStringLiteral("Copied relative path"));
    } else if (ren && chosen == ren) {
        m_explorer->setCurrentIndex(idx);
        m_explorer->edit(idx);
    } else if (del && chosen == del) {
        const bool confirm = m_settings->setting(QStringLiteral("explorer.confirmDelete"), true).toBool();
        if (!confirm
            || QMessageBox::question(this, QStringLiteral("Delete"),
                                     QStringLiteral("Delete \"%1\"?").arg(QFileInfo(base).fileName())) == QMessageBox::Yes) {
            if (m_fsModel->isDir(idx)) QDir(base).removeRecursively();
            else QFile::remove(base);
            refreshGitStatusMap();
        }
    }
}

bool IdePage::shouldOpenWithFileViewer(const QString &path)
{
    return !lazycoder::isEditableTextKind(lazycoder::classifyFile(path));
}

QString IdePage::explorerDragMimeType()
{
    return QString::fromLatin1(kExplorerMime);
}

bool IdePage::explorerDropAllowed(const QString &srcPath, const QString &dstDirPath)
{
    if (srcPath.isEmpty() || dstDirPath.isEmpty()) return false;
    const QString src = QDir::cleanPath(srcPath);
    const QString dst = QDir::cleanPath(dstDirPath);
    const QFileInfo dstInfo(dst);
    if (!dstInfo.exists() || !dstInfo.isDir()) return false;
    const QFileInfo srcInfo(src);
    if (!srcInfo.exists()) return false;
    if (srcInfo.isDir() && (dst == src || dst.startsWith(src + QLatin1Char('/')))) return false;
    return dst != QFileInfo(src).dir().path();
}

QString IdePage::uniqueExplorerTarget(const QString &dstDirPath, const QString &fileName)
{
    const QString dir = QDir::cleanPath(dstDirPath);
    const QString direct = dir + QLatin1Char('/') + fileName;
    if (!QFileInfo::exists(direct)) return direct;
    const int dot = fileName.lastIndexOf(QLatin1Char('.'));
    const bool hasExt = dot > 0;
    const QString stem = hasExt ? fileName.left(dot) : fileName;
    const QString ext = hasExt ? fileName.mid(dot) : QString();
    for (int i = 2;; ++i) {
        const QString candidate = dir + QLatin1Char('/') + stem + QLatin1Char('-')
            + QString::number(i) + ext;
        if (!QFileInfo::exists(candidate)) return candidate;
    }
}

QPixmap IdePage::explorerDragPixmap(const QIcon &icon, const QString &label)
{
    const QFont font = lazycoder::uiFont(12);
    const QFontMetrics fm(font);
    const int iconSize = 18;
    const int h = qMax(26, fm.height() + 8);
    const int w = iconSize + 6 + fm.horizontalAdvance(label) + 14;
    QPixmap pm(QSize(w, h));
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(ThemeManager::instance().color(ThemeKeys::menuBackground));
    p.drawRoundedRect(QRectF(0, 0, w, h), 8, 8);
    icon.paint(&p, QRect(6, (h - iconSize) / 2, iconSize, iconSize));
    p.setFont(font);
    p.setPen(ThemeManager::instance().color(ThemeKeys::text));
    p.drawText(QRect(iconSize + 10, 0, w - iconSize - 14, h), Qt::AlignVCenter | Qt::AlignLeft, label);
    p.end();
    return pm;
}

QString IdePage::explorerDropTargetAt(const QPoint &viewportPos) const
{
    if (!m_explorer || !m_fsModel) return {};
    const QModelIndex hovered = m_explorer->indexAt(viewportPos);
    if (hovered.isValid()) {
        const QString path = m_fsModel->filePath(hovered);
        if (m_fsModel->isDir(hovered)) return path;
        return QFileInfo(path).dir().path();
    }
    const QModelIndex root = m_explorer->rootIndex();
    return root.isValid() ? m_fsModel->filePath(root) : m_fsModel->rootPath();
}

QString IdePage::explorerResolveDropTarget(const QMimeData *md, const QPoint &pos) const
{
    const QStringList sources = decodeExplorerPaths(md);
    if (sources.isEmpty()) return {};
    const QString target = explorerDropTargetAt(pos);
    if (target.isEmpty()) return {};
    for (const QString &src : sources)
        if (explorerDropAllowed(src, target)) return target;
    return {};
}

void IdePage::setExplorerDropHighlight(const QString &path)
{
    if (!m_explorer || m_dropHighlight == path) return;
    m_dropHighlight = path;
    m_explorer->setProperty("dropHighlightPath", m_dropHighlight);
    m_explorer->viewport()->update();
}

bool IdePage::moveExplorerItem(const QString &srcPath, const QString &dstDirPath)
{
    if (!explorerDropAllowed(srcPath, dstDirPath)) return false;
    const QFileInfo srcInfo(srcPath);
    const QString target = uniqueExplorerTarget(dstDirPath, srcInfo.fileName());
    bool ok = QDir().rename(srcPath, target);
    if (!ok && !srcInfo.isDir()) ok = QFile::copy(srcPath, target) && QFile::remove(srcPath);
    if (!ok) {
        QMessageBox::warning(this, QStringLiteral("Move Failed"),
                             QStringLiteral("Could not move \"%1\".").arg(srcInfo.fileName()));
        return false;
    }
    retargetOpenEditors(srcPath, target);
    refreshGitStatusMap();
    return true;
}

void IdePage::retargetOpenEditors(const QString &oldPath, const QString &newPath)
{
    for (CodeEditor *ed : openEditors()) {
        if (ed->filePath().isEmpty()) continue;
        const QString oldP = ed->filePath();
        QString updated;
        if (oldP == oldPath) updated = newPath;
        else if (oldP.startsWith(oldPath + QLatin1Char('/'))) updated = newPath + oldP.mid(oldPath.length());
        else continue;
        if (m_servers) m_servers->closeDocument(oldP);
        ed->setFilePath(updated);
        const QString name = QFileInfo(updated).fileName();
        if (QTabWidget *pane = paneForWidget(ed))
            pane->setTabText(pane->indexOf(ed), name + (ed->isDirty() ? QStringLiteral("*") : QString()));
        if (m_servers) m_servers->trackDocument(updated, ed->toPlainText());
    }
    updateBreadcrumb();
}

void IdePage::explorerStartDrag()
{
    if (!m_explorer || !m_fsModel) return;
    m_dragPendingPath.clear();
    QStringList sources;
    const QItemSelectionModel *sel = m_explorer->selectionModel();
    const QModelIndex pressed = m_explorer->currentIndex();
    const bool pressInSelection = pressed.isValid() && sel && sel->selectedIndexes().contains(pressed);
    const auto add = [this, &sources](const QModelIndex &idx) {
        if (!idx.isValid() || idx.column() != 0) return;
        const QString path = m_fsModel->filePath(idx);
        if (!path.isEmpty() && QFileInfo::exists(path) && !sources.contains(path)) sources.append(path);
    };
    if (pressInSelection) {
        for (const QModelIndex &idx : sel->selectedIndexes()) add(idx);
    } else {
        add(pressed);
    }
    if (sources.isEmpty()) return;
    const QFileInfo first(sources.first());
    QString label = first.fileName();
    if (sources.size() > 1) label = QStringLiteral("%1 (%2 items)").arg(label).arg(sources.size());
    const QModelIndex firstIdx = m_fsModel->index(sources.first());
    const QPixmap pm = explorerDragPixmap(firstIdx.isValid() ? m_fsModel->fileIcon(firstIdx) : QIcon(), label);
    auto *mime = new QMimeData;
    mime->setData(explorerDragMimeType(), sources.join(QLatin1Char('\n')).toUtf8());
    QList<QUrl> urls;
    for (const QString &source : sources) urls.append(QUrl::fromLocalFile(source));
    mime->setUrls(urls);
    auto *drag = new QDrag(m_explorer);
    drag->setMimeData(mime);
    drag->setPixmap(pm);
    drag->setHotSpot(QPoint(pm.width() / 2, pm.height() / 2));
    drag->exec(Qt::MoveAction | Qt::CopyAction, Qt::MoveAction);
    setExplorerDropHighlight({});
}

bool IdePage::explorerEventFilter(QEvent *event)
{
    if (!m_explorer || !m_fsModel) return false;
    switch (event->type()) {
    case QEvent::MouseButtonPress: {
        auto *me = static_cast<QMouseEvent *>(event);
        m_dragPendingPath.clear();
        if (me->button() != Qt::LeftButton) break;
        if (explorerIsEditing(m_explorer)) break;
        const QModelIndex idx = m_explorer->indexAt(me->position().toPoint());
        if (!idx.isValid()) break;
        m_dragPendingPath = m_fsModel->filePath(idx);
        m_dragStartPos = me->position().toPoint();
        break;
    }
    case QEvent::MouseMove: {
        auto *me = static_cast<QMouseEvent *>(event);
        if (m_dragPendingPath.isEmpty() || !(me->buttons() & Qt::LeftButton)) break;
        const QPoint delta = me->position().toPoint() - m_dragStartPos;
        if (qAbs(delta.x()) + qAbs(delta.y()) < QApplication::startDragDistance()) break;
        if (explorerIsEditing(m_explorer)) {
            m_dragPendingPath.clear();
            break;
        }
        explorerStartDrag();
        return true;
    }
    case QEvent::MouseButtonRelease:
        m_dragPendingPath.clear();
        break;
    case QEvent::DragEnter: {
        auto *de = static_cast<QDropEvent *>(event);
        if (!de->mimeData() || !de->mimeData()->hasFormat(explorerDragMimeType())) break;
        de->acceptProposedAction();
        return true;
    }
    case QEvent::DragMove: {
        auto *de = static_cast<QDropEvent *>(event);
        if (!de->mimeData() || !de->mimeData()->hasFormat(explorerDragMimeType())) break;
        setExplorerDropHighlight(explorerResolveDropTarget(de->mimeData(), de->position().toPoint()));
        de->acceptProposedAction();
        return true;
    }
    case QEvent::Drop: {
        auto *de = static_cast<QDropEvent *>(event);
        if (!de->mimeData() || !de->mimeData()->hasFormat(explorerDragMimeType())) break;
        setExplorerDropHighlight({});
        const QString target = explorerResolveDropTarget(de->mimeData(), de->position().toPoint());
        if (target.isEmpty() || explorerIsEditing(m_explorer)) {
            de->ignore();
            return true;
        }
        bool moved = false;
        for (const QString &src : decodeExplorerPaths(de->mimeData()))
            moved = moveExplorerItem(src, target) || moved;
        if (moved) de->acceptProposedAction();
        else de->ignore();
        return true;
    }
    case QEvent::DragLeave:
        setExplorerDropHighlight({});
        return true;
    default:
        break;
    }
    return false;
}

bool IdePage::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_topBar && event->type() == QEvent::Resize) {
        updateWorkspaceLabelGeometry();
    }
    if ((watched == m_sideWrap || watched == m_panelWidget || watched == m_aiChatDock)
        && (event->type() == QEvent::Show || event->type() == QEvent::Hide)) {
        updateLayoutToggleStates();
    }
    if (watched == m_topBar && event->type() == QEvent::MouseButtonPress) {
        auto *press = static_cast<QMouseEvent *>(event);
        if (press->button() == Qt::LeftButton && window() && window()->windowHandle()) {
            window()->windowHandle()->startSystemMove();
            return true;
        }
    }
    if (watched == m_topBar && event->type() == QEvent::MouseButtonDblClick) {
        if (window()) {
            if (window()->isMaximized()) window()->showNormal(); else window()->showMaximized();
        }
        return true;
    }
    if (auto *bar = qobject_cast<QTabBar *>(watched);
        bar && m_editorPanes.contains(bar->parentWidget()) && event->type() == QEvent::MouseButtonPress) {
        auto *press = static_cast<QMouseEvent *>(event);
        if (press->button() == Qt::LeftButton) {
            const int index = bar->tabAt(press->position().toPoint());
            m_tabPressPos = press->position().toPoint();
            m_tabPressIndex = index;
            if (index >= 0) {
                if (auto *pane = qobject_cast<QTabWidget *>(bar->parentWidget())) {
                    pane->setCurrentIndex(index);
                    m_activeEditorPane = pane;
                    if (auto *ed = qobject_cast<CodeEditor *>(pane->widget(index))) beginTabDrag(ed->filePath());
                    else beginTabDrag(QString());
                }
            }
            return QWidget::eventFilter(watched, event);
        }
    }
    if (auto *bar = qobject_cast<QTabBar *>(watched);
        bar && m_editorPanes.contains(bar->parentWidget()) && event->type() == QEvent::MouseMove
        && m_tabPressIndex >= 0 && !m_tabDragPath.isEmpty()) {
        auto *move = static_cast<QMouseEvent *>(event);
        if ((move->position().toPoint() - m_tabPressPos).manhattanLength() < QApplication::startDragDistance())
            return QWidget::eventFilter(watched, event);
        const QString path = m_tabDragPath;
        auto *drag = new QDrag(bar);
        auto *mime = new QMimeData;
        mime->setData(QString::fromLatin1(kTabMime), path.toUtf8());
        drag->setMimeData(mime);
        auto *ghost = new QLabel(path.isEmpty() ? QStringLiteral("Editor tab") : QFileInfo(path).fileName());
        ghost->setStyleSheet(QStringLiteral("background:%1; color:%2; border:1px solid %3; border-radius:6px; padding:4px 10px;")
                                 .arg(ThemeManager::instance().color(ThemeKeys::menuBackground).name(),
                                      ThemeManager::instance().color(ThemeKeys::text).name(),
                                      ThemeManager::instance().color(ThemeKeys::accent).name()));
        drag->setPixmap(ghost->grab());
        drag->exec(Qt::MoveAction);
        ghost->deleteLater();
        m_tabPressIndex = -1;
        m_tabDragActive = false;
        return true;
    }
    if (auto *bar = qobject_cast<QTabBar *>(watched);
        bar && m_editorPanes.contains(bar->parentWidget()) && event->type() == QEvent::MouseButtonRelease) {
        m_tabPressIndex = -1;
        m_tabDragActive = false;
    }
    if (auto *bar = qobject_cast<QTabBar *>(watched);
        bar && m_editorPanes.contains(bar->parentWidget())
        && (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove || event->type() == QEvent::Drop)) {
        const QString dragPath = pendingTabDragPath();
        if (!dragPath.isEmpty()) {
            auto *pane = qobject_cast<QTabWidget *>(bar->parentWidget());
            const bool isDrop = event->type() == QEvent::Drop;
            if (!isDrop) {
                bar->setProperty("tabDropTarget", true);
                bar->update();
                static_cast<QDragMoveEvent *>(event)->accept();
                return true;
            }
            bar->setProperty("tabDropTarget", false);
            bar->update();
            moveTabToPane(pane, dragPath);
            static_cast<QDropEvent *>(event)->setDropAction(Qt::MoveAction);
            static_cast<QDropEvent *>(event)->accept();
            return true;
        }
    }

    CodeEditor *dropEditor = nullptr;
    for (CodeEditor *candidate : openEditors()) {
        if (candidate == watched || candidate->viewport() == watched) { dropEditor = candidate; break; }
    }
    if (dropEditor && (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove
                       || event->type() == QEvent::DragLeave || event->type() == QEvent::Drop)) {
        const QMimeData *mime = nullptr;
        QPoint pos;
        if (event->type() == QEvent::Drop) {
            auto *e = static_cast<QDropEvent *>(event); mime = e->mimeData(); pos = e->position().toPoint();
        } else if (event->type() == QEvent::DragEnter) {
            auto *e = static_cast<QDragEnterEvent *>(event); mime = e->mimeData(); pos = e->position().toPoint();
        } else if (event->type() == QEvent::DragMove) {
            auto *e = static_cast<QDragMoveEvent *>(event); mime = e->mimeData(); pos = e->position().toPoint();
        }
        if (event->type() == QEvent::DragLeave) {
            dropEditor->setProperty("splitDropZone", QString());
            dropEditor->viewport()->update();
            event->accept();
            return true;
        }
        if (mime && (mime->hasFormat(QString::fromLatin1(kTabMime))
                     || mime->hasFormat(explorerDragMimeType()) || mime->hasUrls())) {
            if (watched != dropEditor->viewport()) pos = dropEditor->viewport()->mapFrom(qobject_cast<QWidget *>(watched), pos);
            const int w = dropEditor->viewport()->width();
            const QString zone = pos.x() < w / 4 ? QStringLiteral("left")
                : pos.x() >= w * 3 / 4 ? QStringLiteral("right") : QStringLiteral("center");
            if (event->type() != QEvent::Drop) {
                dropEditor->setProperty("splitDropZone", zone);
                dropEditor->viewport()->update();
                event->accept();
                return true;
            }
            if (mime->hasFormat(QString::fromLatin1(kTabMime))) {
                const QString path = QString::fromUtf8(mime->data(QString::fromLatin1(kTabMime)));
                dropEditor->setProperty("splitDropZone", QString());
                dropEditor->viewport()->update();
                QTabWidget *owner = paneForWidget(dropEditor);
                if (path.isEmpty()) return true;
                if (zone == QStringLiteral("left") && m_editorPanes.size() < 3) {
                    splitEditorAt(owner, true);
                    moveTabToPane(m_activeEditorPane, path);
                } else if (zone == QStringLiteral("right") && m_editorPanes.size() < 3) {
                    splitEditorAt(owner, false);
                    moveTabToPane(m_activeEditorPane, path);
                } else {
                    moveTabToPane(owner ? owner : activeEditorPane(), path);
                }
                auto *e2 = static_cast<QDropEvent *>(event);
                e2->setDropAction(Qt::MoveAction);
                e2->accept();
                return true;
            }
            QStringList paths;
            if (mime->hasFormat(explorerDragMimeType()))
                paths = QString::fromUtf8(mime->data(explorerDragMimeType())).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            if (paths.isEmpty()) {
                for (const QUrl &url : mime->urls())
                    if (url.isLocalFile()) paths.append(url.toLocalFile());
            }
            dropEditor->setProperty("splitDropZone", QString());
            dropEditor->viewport()->update();
            QTabWidget *target = paneForWidget(dropEditor);
            if (target) {
                target->setCurrentWidget(dropEditor);
                m_activeEditorPane = target;
            }
            if (!paths.isEmpty() && zone == QStringLiteral("left") && m_editorPanes.size() < 3) splitEditorAt(target, true);
            else if (!paths.isEmpty() && zone == QStringLiteral("right") && m_editorPanes.size() < 3) splitEditorAt(target, false);
            if (!paths.isEmpty()) openFilePath(paths.first());
            auto *e = static_cast<QDropEvent *>(event);
            e->setDropAction(Qt::CopyAction);
            e->accept();
            return true;
        }
    }
    if (dropEditor && event->type() == QEvent::MouseButtonPress) {
        maybeSuggestExtension(dropEditor->filePath(), dropEditor);
    }
    if (event->type() == QEvent::FocusIn) {
        if (dropEditor) {
            if (QTabWidget *owner = paneForWidget(dropEditor)) m_activeEditorPane = owner;
            maybeSuggestExtension(dropEditor->filePath(), dropEditor);
        }
        if (auto *widget = qobject_cast<QWidget *>(watched)) {
            if (QTabWidget *pane = paneForWidget(widget)) {
                m_activeEditorPane = pane;
                updateBreadcrumb();
            }
        }
    }
    if (m_explorer && watched == m_explorer->viewport()) {
        if (explorerEventFilter(event)) return true;
    }
    if (event->type() == QEvent::ToolTip) {
        for (CodeEditor *ed : openEditors()) {
            if (ed->viewport() != watched && ed != watched) continue;
            auto *help = static_cast<QHelpEvent *>(event);
            QTextCursor c = ed->cursorForPosition(help->pos());
            if (QApplication::keyboardModifiers() & Qt::ControlModifier) {
                if (m_servers) m_servers->requestHover(ed->filePath(), c.blockNumber(), c.positionInBlock());
                return true;
            }
            const QString diag = ed->diagnosticAt(c.blockNumber() + 1, c.positionInBlock() + 1);
            if (!diag.isEmpty()) {
                QToolTip::showText(help->globalPos(), diag.left(600), ed);
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void IdePage::snapshotEditor(CodeEditor *ed)
{
    if (!ed || !ed->isDirty() || ed->filePath().isEmpty() || ed->isLargeFile()) return;
    lazycoder::EditorSnapshot snapshot;
    snapshot.filePath = QFileInfo(ed->filePath()).absoluteFilePath();
    snapshot.text = ed->toPlainText();
    const QTextCursor cursor = ed->textCursor();
    snapshot.line = cursor.blockNumber() + 1;
    snapshot.column = cursor.positionInBlock() + 1;
    snapshot.savedAt = QDateTime::currentMSecsSinceEpoch();
    lazycoder::EditorRecovery::write(lazycoder::EditorRecovery::directory(), snapshot);
}

void IdePage::saveRecoverySnapshots()
{
    const QString dir = lazycoder::EditorRecovery::directory();
    for (CodeEditor *ed : openEditors()) {
        if (!ed || ed->filePath().isEmpty()) continue;
        if (ed->isDirty()) snapshotEditor(ed);
        else lazycoder::EditorRecovery::remove(dir, ed->filePath());
    }
}

void IdePage::restoreRecoverySnapshots()
{
    const QString dir = lazycoder::EditorRecovery::directory();
    lazycoder::EditorRecovery::prune(dir);
    const QVector<lazycoder::EditorSnapshot> snapshots = lazycoder::EditorRecovery::loadAll(dir);
    int recovered = 0;
    for (const lazycoder::EditorSnapshot &snapshot : snapshots) {
        const QString path = snapshot.filePath;
        if (!QFileInfo(path).isFile()) {
            lazycoder::EditorRecovery::remove(dir, path);
            continue;
        }
        QFile disk(path);
        if (!disk.open(QIODevice::ReadOnly)) continue;
        if (QString::fromUtf8(disk.readAll()) == snapshot.text) {
            lazycoder::EditorRecovery::remove(dir, path);
            continue;
        }
        openFilePath(path);
        CodeEditor *ed = nullptr;
        const QString normalized = QFileInfo(path).absoluteFilePath();
        for (CodeEditor *candidate : openEditors()) {
            if (QFileInfo(candidate->filePath()).absoluteFilePath() == normalized) {
                ed = candidate;
                break;
            }
        }
        if (!ed) continue;
        ed->setPlainText(snapshot.text);
        ed->document()->setModified(true);
        const int line = qBound(1, snapshot.line, qMax(1, ed->document()->blockCount()));
        const QTextBlock block = ed->document()->findBlockByNumber(line - 1);
        const int column = qBound(1, snapshot.column, qMax(1, block.length()));
        QTextCursor cursor(block);
        cursor.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, column - 1);
        ed->setTextCursor(cursor);
        ed->ensureCursorVisible();
        ++recovered;
    }
    if (recovered > 0) {
        lazycoder::logInfo(QStringLiteral("editor recovery restored %1 unsaved file(s)").arg(recovered));
        if (m_output)
            m_output->append(QStringLiteral("recovery"),
                             QStringLiteral("Recovered unsaved changes for %1 file(s)").arg(recovered));
        updateStatusBar();
    }
}

void IdePage::saveProjectSession(const QString &root)
{
    if (root.isEmpty() || !QDir(root).exists()) return;
    const QString sessionDir = QDir(root).filePath(QStringLiteral(".lazycoder"));
    const QString sessionPath = QDir(sessionDir).filePath(QStringLiteral("session.json"));
    const QString cleanRoot = QDir::cleanPath(root);
    const QString rootPrefix = cleanRoot.endsWith(QLatin1Char('/')) ? cleanRoot : cleanRoot + QLatin1Char('/');

    auto toStored = [&](const QString &absPath) {
        const QString clean = QDir::cleanPath(absPath);
        if (clean.startsWith(rootPrefix)) return clean.mid(rootPrefix.size());
        return clean;
    };

    QJsonArray openArr;
    QJsonObject cursorsObj;
    QStringList seen;
    QString activePath;

    if (QTabWidget *activePane = activeEditorPane()) {
        if (QWidget *cur = activePane->currentWidget()) {
            if (auto *ed = qobject_cast<CodeEditor *>(cur)) activePath = ed->filePath();
            else if (cur->property("ideFilePreview").toBool())
                activePath = cur->property("ideFilePath").toString();
        }
    }

    for (QTabWidget *pane : m_editorPanes) {
        if (!pane) continue;
        for (int i = 0; i < pane->count(); ++i) {
            QWidget *w = pane->widget(i);
            if (!w || w == m_welcome) continue;
            QString fp;
            if (auto *ed = qobject_cast<CodeEditor *>(w)) {
                fp = ed->filePath();
                if (!fp.isEmpty()) {
                    const QTextCursor c = ed->textCursor();
                    QJsonObject pos{
                        {QStringLiteral("line"), c.blockNumber() + 1},
                        {QStringLiteral("column"), c.positionInBlock() + 1},
                    };
                    cursorsObj.insert(toStored(fp), pos);
                }
            } else if (w->property("ideFilePreview").toBool()) {
                fp = w->property("ideFilePath").toString();
            }
            if (!fp.isEmpty() && !seen.contains(fp)) {
                seen.append(fp);
                openArr.append(toStored(fp));
            }
        }
    }

    if (openArr.isEmpty() && !QFileInfo::exists(sessionPath)) return;

    QDir().mkpath(sessionDir);
    QJsonObject rootObj;
    rootObj.insert(QStringLiteral("openFiles"), openArr);
    rootObj.insert(QStringLiteral("activeFile"), activePath.isEmpty() ? QString() : toStored(activePath));
    rootObj.insert(QStringLiteral("cursors"), cursorsObj);

    QFile f(sessionPath);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QJsonDocument(rootObj).toJson(QJsonDocument::Indented));
    }
}

void IdePage::restoreProjectSession(const QString &root)
{
    if (root.isEmpty()) return;
    if (m_settings && m_settings->setting(QStringLiteral("window.restoreWindows"), QStringLiteral("all")).toString()
        == QStringLiteral("none")) {
        return;
    }
    const QString sessionPath = QDir(root).filePath(QStringLiteral(".lazycoder/session.json"));
    QFile f(sessionPath);
    if (!f.open(QIODevice::ReadOnly)) return;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) return;

    const QJsonObject obj = doc.object();
    const QJsonArray openArr = obj.value(QStringLiteral("openFiles")).toArray();
    const QString activeStored = obj.value(QStringLiteral("activeFile")).toString();
    const QJsonObject cursorsObj = obj.value(QStringLiteral("cursors")).toObject();

    auto toAbs = [&](const QString &stored) {
        if (stored.isEmpty()) return QString();
        if (QDir::isAbsolutePath(stored)) return QDir::cleanPath(stored);
        return QDir::cleanPath(QDir(root).filePath(stored));
    };

    const bool prevRestoring = m_restoringSession;
    m_restoringSession = true;
    int opened = 0;
    for (const QJsonValue &v : openArr) {
        if (opened >= 50) break;
        const QString stored = v.toString();
        const QString absPath = toAbs(stored);
        if (absPath.isEmpty() || !QFileInfo(absPath).isFile()) continue;
        openFilePath(absPath);
        ++opened;

        const QJsonObject posObj = cursorsObj.value(stored).toObject();
        if (!posObj.isEmpty()) {
            const int wantLine = posObj.value(QStringLiteral("line")).toInt(1);
            const int wantCol = posObj.value(QStringLiteral("column")).toInt(1);
            for (CodeEditor *ed : openEditors()) {
                if (!ed || QDir::cleanPath(ed->filePath()) != absPath) continue;
                const int line = qBound(1, wantLine, qMax(1, ed->document()->blockCount()));
                QTextBlock block = ed->document()->findBlockByNumber(line - 1);
                const int col = qBound(1, wantCol, qMax(1, block.length()));
                QTextCursor c(block);
                c.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, col - 1);
                ed->setTextCursor(c);
                ed->ensureCursorVisible();
                break;
            }
        }
    }

    const QString activeAbs = toAbs(activeStored);
    if (!activeAbs.isEmpty()) {
        for (QTabWidget *pane : m_editorPanes) {
            if (!pane) continue;
            for (int i = 0; i < pane->count(); ++i) {
                QWidget *w = pane->widget(i);
                QString fp;
                if (auto *ed = qobject_cast<CodeEditor *>(w)) fp = ed->filePath();
                else if (w && w->property("ideFilePreview").toBool())
                    fp = w->property("ideFilePath").toString();
                if (!fp.isEmpty() && QDir::cleanPath(fp) == activeAbs) {
                    pane->setCurrentWidget(w);
                    m_activeEditorPane = pane;
                    break;
                }
            }
        }
    }
    m_restoringSession = prevRestoring;
    updateBreadcrumb();
    updateStatusBar();
    showWelcomeIfEmpty();
}

void IdePage::collectWorkbenchState()
{
    if (!m_projectRoot.isEmpty()) saveProjectSession(m_projectRoot);
    QStringList files;
    QMap<QString, QPoint> cursors;
    QString active;
    if (auto *cur = activeEditor()) active = cur->filePath();
    for (CodeEditor *ed : openEditors()) {
        if (!ed || ed->filePath().isEmpty()) continue;
        if (!files.contains(ed->filePath())) files.append(ed->filePath());
        const QTextCursor c = ed->textCursor();
        cursors.insert(ed->filePath(), QPoint(c.positionInBlock() + 1, c.blockNumber() + 1));
    }
    if (!files.isEmpty() || !active.isEmpty()) {
        m_settings->setWorkbenchOpenFiles(files);
        m_settings->setWorkbenchActiveFile(active);
        m_settings->setWorkbenchCursors(cursors);
    }
    const QString settingsFile = m_settings->settingsFile().isEmpty()
        ? lazycoder::paths::userDataDir() + QStringLiteral("/ide-settings.ini")
        : m_settings->settingsFile();
    QSettings s(settingsFile, QSettings::IniFormat);
    s.setValue(QStringLiteral("workbench/mainSplit"), m_mainSplit ? m_mainSplit->saveState() : QByteArray());
    s.setValue(QStringLiteral("workbench/editorSplit"), m_editorSplit ? m_editorSplit->saveState() : QByteArray());
    s.setValue(QStringLiteral("workbench/workspaceSplit"), m_workspaceSplit ? m_workspaceSplit->saveState() : QByteArray());
    s.setValue(QStringLiteral("workbench/panelVisible"), m_panelWidget && m_panelWidget->isVisible());
    s.setValue(QStringLiteral("workbench/sidebarVisible"), m_sideWrap && m_sideWrap->isVisible());
}

void IdePage::restoreWorkbenchState()
{
    if (m_settings->setting(QStringLiteral("window.restoreWindows"), QStringLiteral("all")).toString()
        == QStringLiteral("none")) return;
    if (!m_projectRoot.isEmpty()
        && QFileInfo::exists(QDir(m_projectRoot).filePath(QStringLiteral(".lazycoder/session.json")))) {
        restoreProjectSession(m_projectRoot);
    } else {
        const QStringList files = m_settings->workbenchOpenFiles();
        if (!files.isEmpty()) {
            const QMap<QString, QPoint> cursors = m_settings->workbenchCursors();
            int opened = 0;
            for (const QString &file : files) {
                if (opened >= 50) break;
                if (!QFileInfo(file).isFile()) continue;
                openFilePath(file);
                CodeEditor *ed = nullptr;
                for (CodeEditor *candidate : openEditors())
                    if (candidate->filePath() == file) { ed = candidate; break; }
                if (!ed || ed->filePath() != file) continue;
                ++opened;
                if (!cursors.contains(file)) continue;
                const QPoint pos = cursors.value(file);
                const int line = qBound(1, pos.y(), qMax(1, ed->document()->blockCount()));
                QTextBlock block = ed->document()->findBlockByNumber(line - 1);
                const int column = qBound(1, pos.x(), qMax(1, block.length()));
                QTextCursor c(block);
                c.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, column - 1);
                ed->setTextCursor(c);
                ed->ensureCursorVisible();
            }
            const QString active = m_settings->workbenchActiveFile();
            if (!active.isEmpty()) {
                for (CodeEditor *ed : openEditors()) {
                    if (ed->filePath() != active) continue;
                    if (QTabWidget *pane = paneForWidget(ed)) {
                        pane->setCurrentWidget(ed);
                        m_activeEditorPane = pane;
                    }
                    break;
                }
            }
        }
    }
    const QString settingsFile = m_settings->settingsFile().isEmpty()
        ? lazycoder::paths::userDataDir() + QStringLiteral("/ide-settings.ini")
        : m_settings->settingsFile();
    QSettings s(settingsFile, QSettings::IniFormat);
    if (m_mainSplit) {
        const QByteArray state = s.value(QStringLiteral("workbench/mainSplit")).toByteArray();
        if (!state.isEmpty()) m_mainSplit->restoreState(state);
    }
    if (m_editorSplit) {
        const QByteArray state = s.value(QStringLiteral("workbench/editorSplit")).toByteArray();
        if (!state.isEmpty()) m_editorSplit->restoreState(state);
    }
    if (m_workspaceSplit) {
        const QByteArray state = s.value(QStringLiteral("workbench/workspaceSplit")).toByteArray();
        if (!state.isEmpty()) m_workspaceSplit->restoreState(state);
    }
    if (s.contains(QStringLiteral("workbench/panelVisible"))) {
        const bool visible = s.value(QStringLiteral("workbench/panelVisible"), false).toBool();
        if (m_panelWidget) m_panelWidget->setVisible(visible);
    }
    if (s.contains(QStringLiteral("workbench/sidebarVisible"))) {
        const bool visible = s.value(QStringLiteral("workbench/sidebarVisible"), true).toBool();
        if (m_sideWrap && !m_projectRoot.isEmpty()) m_sideWrap->setVisible(visible);
    }
}
