#pragma once

#include <QWidget>

class ZedExtensionHost;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTabBar;
class QTextBrowser;

// Extensions view for the LazyCoder IDE. The Marketplace tab lists the
// installable language/framework catalog and downloads Zed binary extension
// packages from GitHub Releases with progress. The Installed tab manages
// installed extension.toml + extension.wasm bundles.
class ZedExtensionsPanel : public QWidget {
    Q_OBJECT
public:
    explicit ZedExtensionsPanel(ZedExtensionHost *host, QWidget *parent = nullptr);

    void refresh();
    void showMarketplaceTab();
    void showInstalledTab();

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
    QTabBar *m_tabs = nullptr;
    QStackedWidget *m_stack = nullptr;

    // Marketplace page.
    QLineEdit *m_search = nullptr;
    QComboBox *m_category = nullptr;
    QLabel *m_marketCount = nullptr;
    QListWidget *m_marketList = nullptr;
    QTextBrowser *m_marketDetail = nullptr;
    QPushButton *m_marketInstall = nullptr;
    QProgressBar *m_marketProgress = nullptr;
    QLabel *m_marketStatus = nullptr;
    QString m_installingId;

    // Installed page.
    QListWidget *m_list = nullptr;
    QTextBrowser *m_detail = nullptr;
    QPushButton *m_installFolder = nullptr;
    QPushButton *m_installWasm = nullptr;
    QPushButton *m_rescan = nullptr;
    QPushButton *m_toggle = nullptr;
    QPushButton *m_uninstall = nullptr;
    QLabel *m_status = nullptr;
    QLabel *m_errors = nullptr;
};
