#pragma once

#include <QWidget>

class ZedExtensionHost;
class QListWidget;
class QTextBrowser;
class QPushButton;
class QLabel;

// Installed extensions view for the LazyCoder IDE. It only understands the
// Zed binary extension format: a folder with `extension.toml` and an
// `extension.wasm` module. VS Code VSIX/package.json bundles are rejected by
// ZedExtensionHost and explained here.
class ZedExtensionsPanel : public QWidget {
    Q_OBJECT
public:
    explicit ZedExtensionsPanel(ZedExtensionHost *host, QWidget *parent = nullptr);

    void refresh();

private slots:
    void installFolder();
    void installWasm();
    void rescan();
    void toggleSelected();
    void uninstallSelected();
    void selectionChanged();

private:
    QString selectedId() const;
    void showError(const QString &message);
    void updateDetail();

    ZedExtensionHost *m_host = nullptr;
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
