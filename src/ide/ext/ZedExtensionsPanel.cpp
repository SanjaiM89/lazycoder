#include "ide/ext/ZedExtensionsPanel.h"

#include "ide/ext/ZedExtensionHost.h"
#include "ide/ui/Icons.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSplitter>
#include <QTextBrowser>
#include <QVBoxLayout>

ZedExtensionsPanel::ZedExtensionsPanel(ZedExtensionHost *host, QWidget *parent)
    : QWidget(parent), m_host(host)
{
    setObjectName(QStringLiteral("zedExtensionsPanel"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    auto *subtitle = new QLabel(QStringLiteral("Zed binary extensions · extension.toml + extension.wasm"), this);
    subtitle->setObjectName(QStringLiteral("ideMuted"));
    subtitle->setWordWrap(true);
    layout->addWidget(subtitle);

    auto *installRow = new QHBoxLayout;
    installRow->setSpacing(6);
    m_installFolder = new QPushButton(QStringLiteral("Install folder…"), this);
    m_installFolder->setObjectName(QStringLiteral("zedInstallFolderButton"));
    m_installFolder->setToolTip(QStringLiteral("Install a folder containing extension.toml and extension.wasm"));
    m_installFolder->setMinimumWidth(0);
    m_installFolder->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_installWasm = new QPushButton(QStringLiteral("Install .wasm…"), this);
    m_installWasm->setObjectName(QStringLiteral("zedInstallWasmButton"));
    m_installWasm->setToolTip(QStringLiteral("Install an extension.wasm binary with its extension.toml manifest"));
    m_installWasm->setMinimumWidth(0);
    m_installWasm->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    installRow->addWidget(m_installFolder, 1);
    installRow->addWidget(m_installWasm, 1);
    layout->addLayout(installRow);

    auto *rescanRow = new QHBoxLayout;
    rescanRow->setSpacing(6);
    m_rescan = new QPushButton(QStringLiteral("Rescan"), this);
    m_rescan->setObjectName(QStringLiteral("zedRescanButton"));
    rescanRow->addWidget(m_rescan);
    rescanRow->addStretch(1);
    layout->addLayout(rescanRow);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("zedExtensionsStatus"));
    m_status->setWordWrap(true);
    m_status->hide();
    layout->addWidget(m_status);

    m_errors = new QLabel(this);
    m_errors->setObjectName(QStringLiteral("zedExtensionsErrors"));
    m_errors->setWordWrap(true);
    m_errors->setStyleSheet(QStringLiteral("color:#e06c75; font-size:11px;"));
    m_errors->hide();
    layout->addWidget(m_errors);

    auto *split = new QSplitter(Qt::Vertical, this);
    m_list = new QListWidget(split);
    m_list->setObjectName(QStringLiteral("zedExtensionsList"));
    m_list->setAlternatingRowColors(false);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_detail = new QTextBrowser(split);
    m_detail->setObjectName(QStringLiteral("zedExtensionDetail"));
    m_detail->setOpenExternalLinks(true);
    m_detail->setPlaceholderText(QStringLiteral("Select an installed Zed extension to inspect its manifest and binary."));
    split->addWidget(m_list);
    split->addWidget(m_detail);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    layout->addWidget(split, 1);

    auto *actionRow = new QHBoxLayout;
    actionRow->setSpacing(6);
    m_toggle = new QPushButton(QStringLiteral("Disable"), this);
    m_toggle->setObjectName(QStringLiteral("zedToggleButton"));
    m_toggle->setEnabled(false);
    m_uninstall = new QPushButton(QStringLiteral("Uninstall"), this);
    m_uninstall->setObjectName(QStringLiteral("zedUninstallButton"));
    m_uninstall->setEnabled(false);
    actionRow->addWidget(m_toggle);
    actionRow->addStretch(1);
    actionRow->addWidget(m_uninstall);
    layout->addLayout(actionRow);

    connect(m_installFolder, &QPushButton::clicked, this, &ZedExtensionsPanel::installFolder);
    connect(m_installWasm, &QPushButton::clicked, this, &ZedExtensionsPanel::installWasm);
    connect(m_rescan, &QPushButton::clicked, this, &ZedExtensionsPanel::rescan);
    connect(m_toggle, &QPushButton::clicked, this, &ZedExtensionsPanel::toggleSelected);
    connect(m_uninstall, &QPushButton::clicked, this, &ZedExtensionsPanel::uninstallSelected);
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int) { selectionChanged(); });
    connect(m_list, &QListWidget::itemSelectionChanged, this, &ZedExtensionsPanel::selectionChanged);
    if (m_host) {
        connect(m_host, &ZedExtensionHost::scanned, this, [this](const QStringList &) { refresh(); });
        connect(m_host, &ZedExtensionHost::installed, this, [this](const QString &id) {
            refresh();
            m_status->setText(QStringLiteral("Installed %1").arg(id));
            m_status->show();
        });
        connect(m_host, &ZedExtensionHost::uninstalled, this, [this](const QString &id) {
            refresh();
            m_status->setText(QStringLiteral("Uninstalled %1").arg(id));
            m_status->show();
        });
        connect(m_host, &ZedExtensionHost::installError, this, [this](const QString &id, const QString &error) {
            showError(id.isEmpty() ? error : QStringLiteral("%1: %2").arg(id, error));
        });
    }
    refresh();
}

QString ZedExtensionsPanel::selectedId() const
{
    const QListWidgetItem *item = m_list->currentItem();
    return item ? item->data(Qt::UserRole).toString() : QString();
}

void ZedExtensionsPanel::showError(const QString &message)
{
    m_status->hide();
    m_errors->setText(message);
    m_errors->show();
}

void ZedExtensionsPanel::refresh()
{
    const QString keep = selectedId();
    m_list->blockSignals(true);
    m_list->clear();
    int restoreRow = -1;
    if (m_host) {
        const QVector<ZedExtension> &exts = m_host->extensions();
        for (const ZedExtension &ext : exts) {
            QString label = ext.name + QStringLiteral("  v") + ext.version;
            if (!ext.enabled) label += QStringLiteral("  (disabled)");
            auto *item = new QListWidgetItem(iconFor(QStringLiteral("extensions")), label, m_list);
            item->setData(Qt::UserRole, ext.id);
            item->setToolTip(ext.description.isEmpty()
                                 ? QStringLiteral("%1 · %2").arg(ext.id, ext.wasmPath)
                                 : ext.description);
            if (ext.id == keep) restoreRow = m_list->count() - 1;
        }
    }
    if (restoreRow >= 0) m_list->setCurrentRow(restoreRow);
    else if (m_list->count() > 0) m_list->setCurrentRow(0);
    m_list->blockSignals(false);

    if (m_host && !m_host->errors().isEmpty()) {
        m_errors->setText(QStringLiteral("Skipped entries:\n• ") + m_host->errors().join(QStringLiteral("\n• ")));
        m_errors->show();
    } else if (m_errors->isVisible() && m_status->isVisible()) {
        m_errors->hide();
    } else if (m_host && m_host->errors().isEmpty() && m_status->isHidden()) {
        m_errors->hide();
    }
    if (!m_host || m_host->extensions().isEmpty()) {
        m_detail->setHtml(QStringLiteral(
            "<p><b>No Zed binary extensions installed.</b></p>"
            "<p>Extensions are folders containing <code>extension.toml</code> and a WebAssembly binary "
            "<code>extension.wasm</code> (core module or component model). Declarative contributions such as "
            "languages, snippets, themes and language-server commands are applied to the workbench after install.</p>"
            "<p>VS Code VSIX packages and <code>package.json</code> extensions are intentionally not supported.</p>"));
    }
    selectionChanged();
}

void ZedExtensionsPanel::selectionChanged()
{
    const QString id = selectedId();
    m_toggle->setEnabled(!id.isEmpty());
    m_uninstall->setEnabled(!id.isEmpty());
    if (!id.isEmpty() && m_host) {
        const bool enabled = m_host->isEnabled(id);
        m_toggle->setText(enabled ? QStringLiteral("Disable") : QStringLiteral("Enable"));
    }
    updateDetail();
}

void ZedExtensionsPanel::updateDetail()
{
    const QString id = selectedId();
    if (id.isEmpty() || !m_host) return;
    const ZedExtension *found = nullptr;
    for (const ZedExtension &ext : m_host->extensions()) {
        if (ext.id == id) { found = &ext; break; }
    }
    if (!found) return;
    const ZedExtension &ext = *found;
    auto esc = [](const QString &s) { return s.toHtmlEscaped(); };
    QString html;
    html += QStringLiteral("<h3 style='margin:0 0 4px 0'>%1 <span style='font-weight:400'>v%2</span></h3>")
                .arg(esc(ext.name), esc(ext.version));
    if (!ext.description.isEmpty())
        html += QStringLiteral("<p>%1</p>").arg(esc(ext.description));
    html += QStringLiteral("<p><b>Id:</b> %1<br><b>Status:</b> %2<br><b>Path:</b> %3<br><b>Repository:</b> %4</p>")
                .arg(esc(ext.id),
                     ext.enabled ? QStringLiteral("Enabled") : QStringLiteral("Disabled"),
                     esc(ext.path),
                     ext.repository.isEmpty() ? QStringLiteral("—") : esc(ext.repository));
    if (!ext.authors.isEmpty())
        html += QStringLiteral("<p><b>Authors:</b> %1</p>").arg(esc(ext.authors.join(QStringLiteral(", "))));
    html += QStringLiteral("<p><b>Binary:</b> %1 WebAssembly (%2 bytes)<br><b>Metadata section:</b> %3<br><b>Exports:</b> %4</p>")
                .arg(ext.component ? QStringLiteral("component-model") : QStringLiteral("core"),
                     QString::number(ext.wasm.size),
                     ext.hasMetadata ? QStringLiteral("yes") : QStringLiteral("none"),
                     ext.wasm.exports.isEmpty() ? QStringLiteral("—") : esc(ext.wasm.exports.join(QStringLiteral(", "))));
    if (!ext.wasm.customSections.isEmpty())
        html += QStringLiteral("<p><b>Custom sections:</b> %1</p>").arg(esc(ext.wasm.customSections.join(QStringLiteral(", "))));
    html += QStringLiteral("<p><b>Provides:</b> %1</p>").arg(esc(ext.provides.join(QStringLiteral(", "))));
    if (!ext.languagePaths.isEmpty())
        html += QStringLiteral("<p><b>Languages:</b> %1</p>").arg(esc(ext.languagePaths.join(QStringLiteral(", "))));
    if (!ext.themePaths.isEmpty())
        html += QStringLiteral("<p><b>Themes:</b> %1</p>").arg(esc(ext.themePaths.join(QStringLiteral(", "))));
    if (!ext.snippetPaths.isEmpty())
        html += QStringLiteral("<p><b>Snippets:</b> %1</p>").arg(esc(ext.snippetPaths.join(QStringLiteral(", "))));
    if (!ext.grammarNames.isEmpty())
        html += QStringLiteral("<p><b>Grammars:</b> %1</p>").arg(esc(ext.grammarNames.join(QStringLiteral(", "))));
    if (!ext.languageServerNames.isEmpty())
        html += QStringLiteral("<p><b>Language servers:</b> %1</p>").arg(esc(ext.languageServerNames.join(QStringLiteral(", "))));
    if (!ext.capabilityKinds.isEmpty())
        html += QStringLiteral("<p><b>Capabilities:</b> %1</p>").arg(esc(ext.capabilityKinds.join(QStringLiteral(", "))));
    if (ext.hasMetadata)
        html += QStringLiteral("<p><b>Embedded metadata:</b> %1</p>")
                    .arg(esc(QString::fromUtf8(QJsonDocument(ext.wasm.metadata).toJson(QJsonDocument::Compact)).left(1200)));
    m_detail->setHtml(html);
}

void ZedExtensionsPanel::installFolder()
{
    if (!m_host) return;
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Install Zed extension folder"),
        QDir::homePath(), QFileDialog::ShowDirsOnly);
    if (dir.isEmpty()) return;
    QString error;
    if (!m_host->installFromDirectory(dir, &error)) showError(error);
}

void ZedExtensionsPanel::installWasm()
{
    if (!m_host) return;
    const QString wasm = QFileDialog::getOpenFileName(
        this, QStringLiteral("Select extension.wasm"), QDir::homePath(),
        QStringLiteral("WebAssembly binary (*.wasm);;All files (*)"));
    if (wasm.isEmpty()) return;
    const QString manifest = QFileDialog::getOpenFileName(
        this, QStringLiteral("Select extension.toml"), QFileInfo(wasm).absolutePath(),
        QStringLiteral("Zed extension manifest (extension.toml *.toml);;All files (*)"));
    if (manifest.isEmpty()) return;
    QString error;
    if (!m_host->installFromWasm(wasm, manifest, &error)) showError(error);
}

void ZedExtensionsPanel::rescan()
{
    if (!m_host) return;
    m_host->scan();
    m_host->applyContributions();
    m_status->setText(QStringLiteral("Scanned %1 extension(s)").arg(m_host->extensions().size()));
    m_status->show();
    refresh();
}

void ZedExtensionsPanel::toggleSelected()
{
    const QString id = selectedId();
    if (id.isEmpty() || !m_host) return;
    m_host->setEnabled(id, !m_host->isEnabled(id));
    refresh();
}

void ZedExtensionsPanel::uninstallSelected()
{
    const QString id = selectedId();
    if (id.isEmpty() || !m_host) return;
    const auto answer = QMessageBox::question(
        this, QStringLiteral("Uninstall extension"),
        QStringLiteral("Remove the Zed extension \"%1\" from %2?").arg(id, m_host->extensionsDir()));
    if (answer != QMessageBox::Yes) return;
    if (!m_host->uninstall(id)) showError(QStringLiteral("Could not uninstall %1").arg(id));
    else refresh();
}
