#pragma once

#include "ide/ui/FileIcons.h"

#include <QIcon>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QPoint>
#include <QPointer>
#include <QPixmap>
#include <QSet>
#include <QString>
#include <QVariant>
#include <QWidget>

#include <functional>

class QAction;
class AppSettings;
class QDir;
class QEvent;
class QMimeData;
class QShowEvent;
class BuiltInDiagnostics;
class CloseIconStyle;
class CodeEditor;
class CodeRunner;
class CommandPalette;
class DapClient;
class DiffViewer;
class ExplorerDelegate;
class GitArtifactPanel;
class GitPanel;
class GitStatus;
class GitWorktreePanel;
class LspServerManager;
class OutputPanel;
class ProblemsPanel;
class QFileSystemModel;
class QFileSystemWatcher;
class QLabel;
class QMenu;
class QMenuBar;
class QModelIndex;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QTabWidget;
class QTimer;
class QToolButton;
class QTreeView;
class QVBoxLayout;
class SearchPanel;
class SettingsEditor;
class SnippetStore;
class TaskRunner;
class TerminalPanel;
class TimelinePanel;
class WelcomePage;
class ZedExtensionHost;
class ZedExtensionsPanel;
class ExtensionSuggestionToast;
struct ExtensionCatalogEntry;

// Full editor workbench embedded in the LazyCoder shell. The workbench is a
// LazyCoder IDE workbench with built-in project-scoped AI Chat; themes,
// typography and optional website-token sign-in follow the desktop app, and
// language/framework extensions use the Zed binary format
// (extension.toml + extension.wasm).
class IdePage : public QWidget {
    Q_OBJECT
public:
    explicit IdePage(QWidget *parent = nullptr, const QString &settingsFile = {});
    ~IdePage() override;

    // Workbench entry points.
    void openFolderPath(const QString &dir);
    void closeFolder();
    void openFilePath(const QString &path);
    void openPathAt(const QString &file, int line, int column = 1);
    QString projectRoot() const { return m_projectRoot; }
    AppSettings *settings() const { return m_settings; }
    ZedExtensionHost *extensionHost() const { return m_extHost; }
    LspServerManager *lspServers() const { return m_servers; }
    SnippetStore *snippets() const { return m_snippets; }
    void setAccountInfo(const QString &name, const QString &detail, bool signedIn);
    void setAccountButtonText(const QString &text, const QString &tooltip);
    void focusWorkbench();

    // Built-in AI Chat surface: MainWindow supplies the embedded desktop chat
    // view bound to the folder currently open in the workbench. AI Chat is a
    // native IDE feature and is always available, independent of extensions.
    using AiChatFactory = std::function<QWidget *(const QString &workspaceRoot, QWidget *parent)>;
    void setAiChatFactory(AiChatFactory factory);
    void refreshAiChatPanel();
    bool aiChatAvailable() const;
    bool aiChatPanelVisible() const;
    QWidget *aiChatWidget() const { return m_aiChatWidget; }
    void showAiChatPanel();
    void toggleAiChatPanel();
    ExtensionSuggestionToast *extensionSuggestionToast() const { return m_extToast; }

    // Editor panes/tabs.
    QTabWidget *createEditorPane(int insertionIndex = -1);
    void equalizeEditorPanes();
    void splitEditor();
    void splitEditorPublic(bool left) { splitEditorAt(activeEditorPane(), left); }
    void splitEditorAt(QTabWidget *target, bool left);
    void openFileInNewWindow(const QString &path);
    void openFileToSide(const QString &path);
    void openExtensionTab(const QString &extensionId);
    void revealInOsFileManager(const QString &path);
    void openFolderInTerminal(const QString &dirPath);
    QTabWidget *paneForWidget(QWidget *widget) const;
    QTabWidget *activeEditorPane() const;
    CodeEditor *activeEditor() const;
    QList<CodeEditor *> openEditors() const;
    QTabWidget *paneForNextFile();
    void closeEditorTab(QTabWidget *pane, int index);
    void closeEditorPane(QTabWidget *pane);
    void closeActiveTab();
    void closeAllEditorTabs();
    void switchEditorTab(int delta);
    bool isPathOpen(const QString &path) const;
    bool openFileInPane(const QString &path, QTabWidget *pane);
    int tabCount() const;
    void moveTabToPane(QTabWidget *target, const QString &filePath);
    void saveCurrentTab();
    void saveDirtyEditors();
    void saveAsCurrentTab();

    // Layout / view actions.
    void togglePanel();
    void toggleSidebar();
    void movePanelTo(Qt::DockWidgetArea area);
    void moveSidebarRight(bool right);
    void showActivityPage(int index);
    void showExtensionsPanel();
    void showSearchPanel();
    void showSourceControl();
    void showProblems();
    void showOutput();
    void showTerminal();

    // Commands.
    void showPalette();
    void showQuickOpen();
    void showSymbols();
    void goToDefinition();
    void showSettings();
    void showSettingsCategory(const QString &category);
    void showKeybindings();
    void showAccountMenu();
    SettingsEditor *settingsEditor() const;
    void showGitDiff();
    void openGitDiffTab(const QString &absPath, bool staged = false, bool untracked = false);
    void openGitHistoryDiffTab(const QString &commit, const QString &parent, const QString &relPath);
    void formatDocument();
    void goToLine();
    void runTask();
    void runActiveFile();
    void stopRunningCode();
    void analyzeActiveFile();
    void zoomTextIn();
    void zoomTextOut();
    void zoomUiIn();
    void zoomUiOut();
    void resetZoom();

    // Session / persistence.
    void collectWorkbenchState();
    void restoreWorkbenchState();
    void saveProjectSession(const QString &root);
    void restoreProjectSession(const QString &root);

    // Explorer helpers (public for tests, same code paths the UI uses).
    static QString explorerDragMimeType();
    static bool shouldOpenWithFileViewer(const QString &path);
    static bool explorerDropAllowed(const QString &srcPath, const QString &dstDirPath);
    static QString uniqueExplorerTarget(const QString &dstDirPath, const QString &fileName);
    static QPixmap explorerDragPixmap(const QIcon &icon, const QString &label);
    bool moveExplorerItem(const QString &srcPath, const QString &dstDirPath);
    QString explorerDropTargetAt(const QPoint &viewportPos) const;
    void retargetOpenEditors(const QString &oldPath, const QString &newPath);

    void refreshGitStatusMap();
    void revealInExplorer(const QString &absPath);
    void updateScmBadge(int count);
    void refreshGit();
    void reloadExtensionContributions();
    QString formatProblemsContext(const QList<struct Diagnostic> &items) const;
    QString currentProblemsSummary() const;
    void sendProblemsToAgent(const QList<struct Diagnostic> &items);
    ProblemsPanel *problemsPanel() const { return m_problems; }

signals:
    void backRequested();
    void signInRequested();
    void signOutRequested();
    void agentSettingsRequested();
    void workspaceRootChanged(const QString &root);
    void statusMessage(const QString &message);
    void newAiChatRequested(const QString &workspaceRoot);
    void sendPromptToAiChatRequested(const QString &workspaceRoot, const QString &prompt);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void showEvent(QShowEvent *event) override;

private slots:
    void openFolder();
    void openFile(const QModelIndex &index);
    void onSettingChanged(const QString &id, const QVariant &value);
    void onLspDiagnostics(const QString &uri, const QList<QJsonObject> &items);
    void onHoverResult(const QString &text);
    void reconfigureAutoSave();
    void updateStatusBar();
    void updateBreadcrumb();
    void showWelcomeIfEmpty();

private:
    void buildUi();
    void buildMenus();
    void buildActivityBar();
    void buildSidebar(QSplitter *mainSplit);
    void buildEditorArea(QSplitter *mainSplit);
    void buildPanel();
    void buildAiChatDock();
    void buildStatusBar();
    void updateAiChatAvailability();
    void setAiChatPanelVisible(bool visible);
    void destroyAiChatWidget();
    void maybeSuggestExtension(const QString &path, CodeEditor *editor);
    void showExtensionSuggestion(const ExtensionCatalogEntry &entry);
    void setupShortcuts();
    void setupConnections();
    void configureEditorPane(QTabWidget *pane, bool primary);
    void configureEditorTabBar(QTabWidget *pane);
    void updateWelcomeActions();
    void updateTheme();
    void applyEditorFontSize();
    void applyEditorSettingsTo(CodeEditor *ed);
    void applyWorkbenchSettings();
    void applyUiScale();
    void updateLayoutToggleStates();
    void updateWorkspaceLabelGeometry();
    void applySettingsToWorkbench();
    void loadTasks();
    void showTaskMenu();
    QString explorerDir() const;
    void newFileInDir(const QDir &dir);
    void newFolderInDir(const QDir &dir);
    void newFileHere();
    void newFolderHere();
    void beginEditPath(const QString &path);
    void hideDotGitRows(const QModelIndex &parent);
    void explorerMenu(const QPoint &pos);
    void renameCurrent();
    bool explorerEventFilter(QEvent *event);
    QString explorerResolveDropTarget(const QMimeData *md, const QPoint &pos) const;
    void explorerStartDrag();
    void setExplorerDropHighlight(const QString &path);
    void dropWelcome();
    QString pendingTabDragPath() const;
    void beginTabDrag(const QString &filePath);
    void removeEmptyEditorPane(QTabWidget *pane);
    QTabWidget *lastTabPane() const;
    void collectSidebarFiles();
    void snapshotEditor(CodeEditor *ed);
    void saveRecoverySnapshots();
    void restoreRecoverySnapshots();

    AppSettings *m_settings = nullptr;
    QString m_projectRoot;
    bool m_accountSignedIn = false;
    QString m_accountName;
    QString m_accountDetail;
    QPointer<SettingsEditor> m_settingsEditor;
    QMenuBar *m_menuBar = nullptr;
    int m_editorFontSize = 11;
    int m_editorIndentSize = 4;
    int m_uiDelta = 0;

    QFileSystemModel *m_fsModel = nullptr;
    ExplorerDelegate *m_explorerDelegate = nullptr;
    GitStatus *m_gitStatus = nullptr;
    IdeIconProvider m_icons;
    QWidget *m_activityBar = nullptr;
    QStackedWidget *m_sidebar = nullptr;
    QTreeView *m_explorer = nullptr;
    QWidget *m_sideWrap = nullptr;
    QLabel *m_sideHeader = nullptr;
    QList<QToolButton *> m_activityButtons;
    QToolButton *m_problemsActivity = nullptr;
    QLabel *m_scmBadge = nullptr;
    QToolButton *m_settingsActivity = nullptr;
    QToolButton *m_accountActivity = nullptr;
    QPushButton *m_openAgentPanelButton = nullptr;
    QPushButton *m_accountButton = nullptr;
    QMenu *m_accountMenu = nullptr;
    QToolButton *m_toggleSidebarButton = nullptr;
    QToolButton *m_togglePanelButton = nullptr;
    QToolButton *m_toggleSecondaryButton = nullptr;
    int m_savedSidebarWidth = 280;
    int m_savedPanelHeight = 220;
    int m_savedAiChatWidth = 480;
    QLabel *m_workspaceLabel = nullptr;
    QMenu *m_fileMenu = nullptr;
    QMenu *m_editMenu = nullptr;
    QMenu *m_viewMenu = nullptr;
    QMenu *m_goMenu = nullptr;
    QMenu *m_gitMenu = nullptr;
    QMenu *m_extMenu = nullptr;
    QMenu *m_helpMenu = nullptr;

    QSplitter *m_editorSplit = nullptr;
    QList<QTabWidget *> m_editorPanes;
    QTabWidget *m_tabs = nullptr;
    QTabWidget *m_activeEditorPane = nullptr;
    CloseIconStyle *m_closeIconStyle = nullptr;
    WelcomePage *m_welcome = nullptr;
    bool m_closingAllEditors = false;
    QString m_tabDragPath;
    bool m_tabDragActive = false;
    QString m_explorerClipboardPath;
    bool m_explorerClipboardCut = false;
    QPoint m_tabPressPos;
    int m_tabPressIndex = -1;

    QString m_dragPendingPath;
    QPoint m_dragStartPos;
    QString m_dropHighlight;

    QSplitter *m_mainSplit = nullptr;
    QSplitter *m_workspaceSplit = nullptr;
    QWidget *m_topBar = nullptr;
    QWidget *m_editorArea = nullptr;
    QWidget *m_panelWidget = nullptr;
    QTabWidget *m_panelTabs = nullptr;
    QWidget *m_termActions = nullptr;
    ProblemsPanel *m_problems = nullptr;
    OutputPanel *m_output = nullptr;
    TerminalPanel *m_terminal = nullptr;
    QLabel *m_branchLabel = nullptr;
    QLabel *m_problemsLabel = nullptr;
    QLabel *m_cursorLabel = nullptr;
    QLabel *m_languageLabel = nullptr;
    QToolButton *m_languageInstallHint = nullptr;
    QLabel *m_taskStatusLabel = nullptr;
    QWidget *m_statusBar = nullptr;

    SearchPanel *m_search = nullptr;
    GitPanel *m_git = nullptr;
    TimelinePanel *m_timeline = nullptr;
    GitArtifactPanel *m_artifactPanel = nullptr;
    GitWorktreePanel *m_worktreePanel = nullptr;
    QTabWidget *m_scmTabs = nullptr;
    ZedExtensionHost *m_extHost = nullptr;
    ZedExtensionsPanel *m_extPanel = nullptr;
    SnippetStore *m_snippets = nullptr;
    LspServerManager *m_servers = nullptr;
    CommandPalette *m_palette = nullptr;
    QFileSystemWatcher *m_watcher = nullptr;
    QTimer *m_autoSaveTimer = nullptr;
    QTimer *m_recoveryTimer = nullptr;
    QTimer *m_diagTimer = nullptr;
    TaskRunner *m_tasks = nullptr;
    CodeRunner *m_codeRunner = nullptr;
    BuiltInDiagnostics *m_diagnostics = nullptr;
    QToolButton *m_runButton = nullptr;
    DapClient *m_dap = nullptr;
    bool m_restoringSession = false;

    AiChatFactory m_aiChatFactory;
    QPointer<QWidget> m_aiChatWidget;
    ExtensionSuggestionToast *m_extToast = nullptr;
    QSet<QString> m_promptedExtensions;
    QMap<QString, qint64> m_autoDismissedAtMs;
    QWidget *m_aiChatDock = nullptr;
    QWidget *m_aiChatHeader = nullptr;
    QLabel *m_aiChatSubtitle = nullptr;
    QStackedWidget *m_aiChatStack = nullptr;
    QWidget *m_aiChatHost = nullptr;
    QVBoxLayout *m_aiChatHostLayout = nullptr;
    QWidget *m_aiChatEmpty = nullptr;
    QLabel *m_aiChatEmptyTitle = nullptr;
    QLabel *m_aiChatEmptySub = nullptr;
    QToolButton *m_aiChatActivity = nullptr;
    QAction *m_aiChatViewAction = nullptr;
    QString m_aiChatRootBuilt;
    QList<QMetaObject::Connection> m_themeConnections;
};
