#pragma once

#include <QIcon>
#include <QWidget>

class ZedExtensionHost;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QTabBar;
class QTextBrowser;

// Returns a crisp vector logo icon for a language/framework extension.
QIcon extensionLogoIcon(const QString &id, const QString &name, int size = 36);

// VS Code-style Extension Details page displayed inside an editor tab.
class ExtensionDetailPage : public QWidget {
    Q_OBJECT
public:
    explicit ExtensionDetailPage(ZedExtensionHost *host, const QString &extensionId,
                                 QWidget *parent = nullptr);
    QString extensionId() const { return m_id; }
    void refresh();

private:
    void setProgress(int percent, const QString &stage, bool error = false);
    void applyTheme();

    ZedExtensionHost *m_host = nullptr;
    QString m_id;
    QString m_installingId;

    QLabel *m_logo = nullptr;
    QLabel *m_title = nullptr;
    QLabel *m_version = nullptr;
    QLabel *m_statusPill = nullptr;
    QLabel *m_publisher = nullptr;
    QLabel *m_verifiedTick = nullptr;
    QLabel *m_desc = nullptr;
    QPushButton *m_primaryBtn = nullptr;
    QPushButton *m_secondaryBtn = nullptr;
    QProgressBar *m_progress = nullptr;
    QLabel *m_progressText = nullptr;
    QWidget *m_bodyScrollContent = nullptr;
    QLabel *m_overview = nullptr;
    QLabel *m_meta = nullptr;
    QWidget *m_divider = nullptr;
    QWidget *m_metaCard = nullptr;
};

// Extensions view for the LazyCoder IDE. The Marketplace tab lists the
// installable language/framework catalog and downloads Zed binary extension
// packages from GitHub Releases with progress. The Installed tab manages
// installed extension.toml + extension.wasm bundles.
// When hosted inside IdePage (setEditorTabMode(true)), clicking any extension
// opens a full VS Code-style ExtensionDetailPage tab in the editor space.
class ZedExtensionsPanel : public QWidget {
    Q_OBJECT
public:
    explicit ZedExtensionsPanel(ZedExtensionHost *host, QWidget *parent = nullptr);

    void setEditorTabMode(bool enabled);
    bool editorTabMode() const { return m_editorTabMode; }
    void refresh();
    void showMarketplaceTab();
    void showInstalledTab();

signals:
    void openExtensionRequested(const QString &extensionId);

private slots:
    void installFolder();
    void installWasm();
    void rescan();
    void toggleSelected();
    void uninstallSelected();
    void selectionChanged();
    void marketplaceSelectionChanged();
    void searchChanged();
    void installSelectedMarketplace();

private:
    QString selectedId() const;
    QString selectedMarketplaceId() const;
    void showError(const QString &message);
    void updateDetail();
    void updateMarketplaceDetail();
    void refreshInstalled();
    void refreshMarketplace();
    void updateMarketplaceInstallState();
    void setMarketplaceProgress(int percent, const QString &stage, bool error = false);

    ZedExtensionHost *m_host = nullptr;
    bool m_editorTabMode = false;
    QTabBar *m_tabs = nullptr;
    QStackedWidget *m_stack = nullptr;

    // Marketplace page.
    QLineEdit *m_search = nullptr;
    QComboBox *m_category = nullptr;
    QLabel *m_marketCount = nullptr;
    QSplitter *m_marketSplit = nullptr;
    QListWidget *m_marketList = nullptr;
    QTextBrowser *m_marketDetail = nullptr;
    QWidget *m_marketActionsWrap = nullptr;
    QPushButton *m_marketInstall = nullptr;
    QProgressBar *m_marketProgress = nullptr;
    QLabel *m_marketStatus = nullptr;
    QString m_installingId;

    // Installed page.
    QSplitter *m_installedSplit = nullptr;
    QListWidget *m_list = nullptr;
    QTextBrowser *m_detail = nullptr;
    QWidget *m_installedActionsWrap = nullptr;
    QPushButton *m_installFolder = nullptr;
    QPushButton *m_installWasm = nullptr;
    QPushButton *m_rescan = nullptr;
    QPushButton *m_toggle = nullptr;
    QPushButton *m_uninstall = nullptr;
    QLabel *m_status = nullptr;
    QLabel *m_errors = nullptr;
};
