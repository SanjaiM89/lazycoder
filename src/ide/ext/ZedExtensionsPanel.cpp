#include "ide/ext/ZedExtensionsPanel.h"

#include "ide/ext/ZedExtensionHost.h"
#include "ide/ui/Icons.h"

#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QStyle>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabBar>
#include <QTextBrowser>
#include <QFont>
#include <QVBoxLayout>

namespace {

QString formatBytes(qint64 bytes)
{
    if (bytes <= 0) return QString();
    if (bytes < 1024) return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024 * 1024) return QStringLiteral("%1 KB").arg(double(bytes) / 1024.0, 0, 'f', 1);
    return QStringLiteral("%1 MB").arg(double(bytes) / (1024.0 * 1024.0), 0, 'f', 1);
}

QString categoryGroup(const ExtensionCatalogEntry &entry)
{
    for (const QString &cat : entry.categories) {
        if (cat.compare(QStringLiteral("Frameworks"), Qt::CaseInsensitive) == 0)
            return QStringLiteral("Frameworks");
        if (cat.compare(QStringLiteral("Tools"), Qt::CaseInsensitive) == 0)
            return QStringLiteral("Tools");
        if (cat.compare(QStringLiteral("Programming Languages"), Qt::CaseInsensitive) == 0)
            return QStringLiteral("Programming Languages");
    }
    return entry.categories.value(0, QStringLiteral("Other"));
}

QIcon extensionBadge(const ExtensionCatalogEntry &entry)
{
    static const QHash<QString, QPair<QString, QString>> badges = {
        {QStringLiteral("python"), {QStringLiteral("Py"), QStringLiteral("#3776AB")}},
        {QStringLiteral("rust"), {QStringLiteral("Rs"), QStringLiteral("#CE422B")}},
        {QStringLiteral("go"), {QStringLiteral("Go"), QStringLiteral("#00ADD8")}},
        {QStringLiteral("cpp"), {QStringLiteral("C++"), QStringLiteral("#00599C")}},
        {QStringLiteral("java"), {QStringLiteral("Jv"), QStringLiteral("#B07219")}},
        {QStringLiteral("javascript"), {QStringLiteral("JS"), QStringLiteral("#D4A017")}},
        {QStringLiteral("react"), {QStringLiteral("Re"), QStringLiteral("#087EA4")}},
        {QStringLiteral("angular"), {QStringLiteral("Ng"), QStringLiteral("#DD0031")}},
        {QStringLiteral("django"), {QStringLiteral("Dj"), QStringLiteral("#0C4B33")}},
        {QStringLiteral("html-css"), {QStringLiteral("H"), QStringLiteral("#E34F26")}},
        {QStringLiteral("shell"), {QStringLiteral("Sh"), QStringLiteral("#4EAA25")}},
        {QStringLiteral("sql"), {QStringLiteral("SQ"), QStringLiteral("#00758F")}},
        {QStringLiteral("json"), {QStringLiteral("{}"), QStringLiteral("#6B7280")}},
        {QStringLiteral("yaml"), {QStringLiteral("Y"), QStringLiteral("#CB171E")}},
        {QStringLiteral("markdown"), {QStringLiteral("MD"), QStringLiteral("#1F6FEB")}},
        {QStringLiteral("cmake"), {QStringLiteral("CM"), QStringLiteral("#064F8C")}},
        {QStringLiteral("ruby"), {QStringLiteral("Rb"), QStringLiteral("#CC342D")}},
        {QStringLiteral("php"), {QStringLiteral("Ph"), QStringLiteral("#777BB4")}},
        {QStringLiteral("toml"), {QStringLiteral("T"), QStringLiteral("#9C4221")}},
        {QStringLiteral("dockerfile"), {QStringLiteral("Dk"), QStringLiteral("#2496ED")}},
        {QStringLiteral("xml"), {QStringLiteral("X"), QStringLiteral("#F97316")}},
    };
    const auto found = badges.constFind(entry.id);
    const QString label = found != badges.cend() ? found->first
                                                  : entry.name.left(2).toUpper();
    const QColor color = found != badges.cend() ? QColor(found->second) : QColor(QStringLiteral("#5B6B7C"));
    QPixmap pm(30, 30);
    pm.fill(Qt::transparent);
    QPainter painter(&pm);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawRoundedRect(QRectF(1, 1, 28, 28), 8, 8);
    QFont font = painter.font();
    font.setBold(true);
    font.setPixelSize(label.size() >= 3 ? 9 : (label.size() == 2 ? 11 : 13));
    painter.setFont(font);
    painter.setPen(QColor(QStringLiteral("#FFFFFF")));
    painter.drawText(QRectF(1, 1, 28, 28), Qt::AlignCenter, label);
    return QIcon(pm);
}

} // namespace

ZedExtensionsPanel::ZedExtensionsPanel(ZedExtensionHost *host, QWidget *parent)
    : QWidget(parent), m_host(host)
{
    setObjectName(QStringLiteral("zedExtensionsPanel"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 10);
    layout->setSpacing(9);

    auto *headingRow = new QHBoxLayout;
    headingRow->setSpacing(8);
    auto *headingIcon = new QLabel(this);
    headingIcon->setPixmap(iconFor(QStringLiteral("extensions")).pixmap(16, 16));
    headingRow->addWidget(headingIcon);
    auto *heading = new QLabel(QStringLiteral("EXTENSIONS"), this);
    heading->setObjectName(QStringLiteral("ideSectionTitle"));
    headingRow->addWidget(heading);
    headingRow->addStretch(1);
    m_marketCount = new QLabel(this);
    m_marketCount->setObjectName(QStringLiteral("zedMarketplaceCount"));
    headingRow->addWidget(m_marketCount);
    layout->addLayout(headingRow);

    auto *subtitle = new QLabel(
        QStringLiteral("Languages & frameworks from GitHub Releases · installed on demand"),
        this);
    subtitle->setObjectName(QStringLiteral("ideMuted"));
    subtitle->setWordWrap(true);
    layout->addWidget(subtitle);

    m_tabs = new QTabBar(this);
    m_tabs->setObjectName(QStringLiteral("zedExtensionsTabs"));
    m_tabs->setDrawBase(false);
    m_tabs->setExpanding(false);
    m_tabs->addTab(QStringLiteral("Marketplace"));
    m_tabs->addTab(QStringLiteral("Installed"));
    layout->addWidget(m_tabs);

    m_stack = new QStackedWidget(this);
    m_stack->setObjectName(QStringLiteral("zedExtensionsStack"));
    layout->addWidget(m_stack, 1);

    // ---- Marketplace page ------------------------------------------------
    auto *marketPage = new QWidget(m_stack);
    marketPage->setObjectName(QStringLiteral("zedMarketplacePage"));
    auto *marketLayout = new QVBoxLayout(marketPage);
    marketLayout->setContentsMargins(0, 0, 0, 0);
    marketLayout->setSpacing(8);

    auto *searchRow = new QHBoxLayout;
    searchRow->setSpacing(6);
    m_search = new QLineEdit(marketPage);
    m_search->setObjectName(QStringLiteral("zedMarketplaceSearch"));
    m_search->setPlaceholderText(QStringLiteral("Search…"));
    m_search->setClearButtonEnabled(true);
    m_search->addAction(iconFor(QStringLiteral("search")), QLineEdit::LeadingPosition);
    searchRow->addWidget(m_search, 1);
    m_category = new QComboBox(marketPage);
    m_category->setObjectName(QStringLiteral("zedCategoryFilter"));
    m_category->addItems({QStringLiteral("All"), QStringLiteral("Languages"),
                          QStringLiteral("Frameworks"), QStringLiteral("Tools")});
    m_category->setFixedWidth(112);
    searchRow->addWidget(m_category);
    marketLayout->addLayout(searchRow);

    auto *marketSplit = new QSplitter(Qt::Vertical, marketPage);
    marketSplit->setObjectName(QStringLiteral("zedMarketplaceSplit"));
    m_marketList = new QListWidget(marketSplit);
    m_marketList->setObjectName(QStringLiteral("zedMarketplaceList"));
    m_marketList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_marketList->setSpacing(2);
    m_marketList->setWordWrap(true);
    m_marketDetail = new QTextBrowser(marketSplit);
    m_marketDetail->setObjectName(QStringLiteral("zedMarketplaceDetail"));
    m_marketDetail->setOpenExternalLinks(true);
    m_marketDetail->setPlaceholderText(QStringLiteral("Select an extension to see its features and install it."));
    marketSplit->addWidget(m_marketList);
    marketSplit->addWidget(m_marketDetail);
    marketSplit->setStretchFactor(0, 3);
    marketSplit->setStretchFactor(1, 2);
    marketLayout->addWidget(marketSplit, 1);

    m_marketStatus = new QLabel(marketPage);
    m_marketStatus->setObjectName(QStringLiteral("zedMarketplaceStatus"));
    m_marketStatus->setWordWrap(true);
    m_marketStatus->hide();
    marketLayout->addWidget(m_marketStatus);

    m_marketProgress = new QProgressBar(marketPage);
    m_marketProgress->setObjectName(QStringLiteral("zedMarketplaceProgress"));
    m_marketProgress->setRange(0, 100);
    m_marketProgress->setValue(0);
    m_marketProgress->setFormat(QStringLiteral("%p%"));
    m_marketProgress->setTextVisible(true);
    m_marketProgress->setFixedHeight(18);
    m_marketProgress->hide();
    marketLayout->addWidget(m_marketProgress);

    auto *marketActions = new QHBoxLayout;
    marketActions->setSpacing(6);
    auto *marketHint = new QLabel(QStringLiteral("From GitHub Releases"), marketPage);
    marketHint->setObjectName(QStringLiteral("ideMuted"));
    marketActions->addWidget(marketHint, 1);
    m_marketInstall = new QPushButton(QStringLiteral("Install"), marketPage);
    m_marketInstall->setObjectName(QStringLiteral("zedMarketplaceInstallButton"));
    m_marketInstall->setCursor(Qt::PointingHandCursor);
    m_marketInstall->setEnabled(false);
    marketActions->addWidget(m_marketInstall);
    marketLayout->addLayout(marketActions);

    m_stack->addWidget(marketPage);

    // ---- Installed page --------------------------------------------------
    auto *installedPage = new QWidget(m_stack);
    installedPage->setObjectName(QStringLiteral("zedInstalledPage"));
    auto *installedLayout = new QVBoxLayout(installedPage);
    installedLayout->setContentsMargins(0, 0, 0, 0);
    installedLayout->setSpacing(8);

    auto *installRow = new QHBoxLayout;
    installRow->setSpacing(6);
    m_installFolder = new QPushButton(QStringLiteral("Install folder…"), installedPage);
    m_installFolder->setObjectName(QStringLiteral("zedInstallFolderButton"));
    m_installFolder->setToolTip(QStringLiteral("Install a folder containing extension.toml and extension.wasm"));
    m_installFolder->setMinimumWidth(0);
    m_installFolder->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_installWasm = new QPushButton(QStringLiteral("Install .wasm…"), installedPage);
    m_installWasm->setObjectName(QStringLiteral("zedInstallWasmButton"));
    m_installWasm->setToolTip(QStringLiteral("Install an extension.wasm binary with its extension.toml manifest"));
    m_installWasm->setMinimumWidth(0);
    m_installWasm->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    installRow->addWidget(m_installFolder, 1);
    installRow->addWidget(m_installWasm, 1);
    installedLayout->addLayout(installRow);

    auto *rescanRow = new QHBoxLayout;
    rescanRow->setSpacing(6);
    m_rescan = new QPushButton(QStringLiteral("Rescan"), installedPage);
    m_rescan->setObjectName(QStringLiteral("zedRescanButton"));
    rescanRow->addWidget(m_rescan);
    rescanRow->addStretch(1);
    installedLayout->addLayout(rescanRow);

    m_status = new QLabel(installedPage);
    m_status->setObjectName(QStringLiteral("zedExtensionsStatus"));
    m_status->setWordWrap(true);
    m_status->hide();
    installedLayout->addWidget(m_status);

    m_errors = new QLabel(installedPage);
    m_errors->setObjectName(QStringLiteral("zedExtensionsErrors"));
    m_errors->setWordWrap(true);
    m_errors->setStyleSheet(QStringLiteral("color:#e06c75; font-size:11px;"));
    m_errors->hide();
    installedLayout->addWidget(m_errors);

    auto *split = new QSplitter(Qt::Vertical, installedPage);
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
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 3);
    installedLayout->addWidget(split, 1);

    auto *actionRow = new QHBoxLayout;
    actionRow->setSpacing(6);
    m_toggle = new QPushButton(QStringLiteral("Disable"), installedPage);
    m_toggle->setObjectName(QStringLiteral("zedToggleButton"));
    m_toggle->setEnabled(false);
    m_uninstall = new QPushButton(QStringLiteral("Uninstall"), installedPage);
    m_uninstall->setObjectName(QStringLiteral("zedUninstallButton"));
    m_uninstall->setEnabled(false);
    actionRow->addWidget(m_toggle);
    actionRow->addStretch(1);
    actionRow->addWidget(m_uninstall);
    installedLayout->addLayout(actionRow);

    m_stack->addWidget(installedPage);

    connect(m_tabs, &QTabBar::currentChanged, this, [this](int index) {
        if (m_stack) m_stack->setCurrentIndex(index);
    });
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString &) { searchChanged(); });
    connect(m_category, &QComboBox::currentIndexChanged, this, [this](int) { searchChanged(); });
    connect(m_marketList, &QListWidget::currentRowChanged, this, [this](int) { marketplaceSelectionChanged(); });
    connect(m_marketList, &QListWidget::itemSelectionChanged, this, &ZedExtensionsPanel::marketplaceSelectionChanged);
    connect(m_marketList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *) {
        if (m_marketInstall && m_marketInstall->isEnabled()) m_marketInstall->click();
    });
    connect(m_marketInstall, &QPushButton::clicked, this, &ZedExtensionsPanel::installSelectedMarketplace);

    connect(m_installFolder, &QPushButton::clicked, this, &ZedExtensionsPanel::installFolder);
    connect(m_installWasm, &QPushButton::clicked, this, &ZedExtensionsPanel::installWasm);
    connect(m_rescan, &QPushButton::clicked, this, &ZedExtensionsPanel::rescan);
    connect(m_toggle, &QPushButton::clicked, this, &ZedExtensionsPanel::toggleSelected);
    connect(m_uninstall, &QPushButton::clicked, this, &ZedExtensionsPanel::uninstallSelected);
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int) { selectionChanged(); });
    connect(m_list, &QListWidget::itemSelectionChanged, this, &ZedExtensionsPanel::selectionChanged);

    if (m_host) {
        connect(m_host, &ZedExtensionHost::scanned, this, [this](const QStringList &) { refresh(); });
        connect(m_host, &ZedExtensionHost::catalogChanged, this, [this] { refreshMarketplace(); });
        connect(m_host, &ZedExtensionHost::installed, this, [this](const QString &id) {
            refresh();
            m_status->setText(QStringLiteral("Installed %1").arg(id));
            m_status->show();
            if (m_installingId == id) {
                setMarketplaceProgress(100, QStringLiteral("Installed"));
            }
        });
        connect(m_host, &ZedExtensionHost::uninstalled, this, [this](const QString &id) {
            refresh();
            m_status->setText(QStringLiteral("Uninstalled %1").arg(id));
            m_status->show();
        });
        connect(m_host, &ZedExtensionHost::installError, this, [this](const QString &id, const QString &error) {
            showError(id.isEmpty() ? error : QStringLiteral("%1: %2").arg(id, error));
            if (!m_installingId.isEmpty() && (id == m_installingId || id.isEmpty()))
                setMarketplaceProgress(0, error, true);
        });
        connect(m_host, &ZedExtensionHost::installStarted, this, [this](const QString &id) {
            m_installingId = id;
            setMarketplaceProgress(0, QStringLiteral("Starting download…"));
            updateMarketplaceInstallState();
        });
        connect(m_host, &ZedExtensionHost::installProgress, this,
                [this](const QString &id, int percent, const QString &stage) {
                    if (id != m_installingId) return;
                    setMarketplaceProgress(percent, stage);
                });
        connect(m_host, &ZedExtensionHost::installFinished, this,
                [this](const QString &id, bool success, const QString &error) {
                    if (id != m_installingId) return;
                    if (success) {
                        setMarketplaceProgress(100, QStringLiteral("Installed"));
                        m_installingId.clear();
                        refreshMarketplace();
                    } else {
                        setMarketplaceProgress(0, error.isEmpty() ? QStringLiteral("Install failed") : error, true);
                        m_installingId.clear();
                        refreshMarketplace();
                    }
                    updateMarketplaceInstallState();
                });
    }

    showMarketplaceTab();
    refresh();
}

void ZedExtensionsPanel::showMarketplaceTab()
{
    if (m_tabs) m_tabs->setCurrentIndex(0);
    if (m_stack) m_stack->setCurrentIndex(0);
}

void ZedExtensionsPanel::showInstalledTab()
{
    if (m_tabs) m_tabs->setCurrentIndex(1);
    if (m_stack) m_stack->setCurrentIndex(1);
}

QString ZedExtensionsPanel::selectedId() const
{
    const QListWidgetItem *item = m_list ? m_list->currentItem() : nullptr;
    return item ? item->data(Qt::UserRole).toString() : QString();
}

QString ZedExtensionsPanel::selectedMarketplaceId() const
{
    const QListWidgetItem *item = m_marketList ? m_marketList->currentItem() : nullptr;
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
    refreshInstalled();
    refreshMarketplace();
}

void ZedExtensionsPanel::refreshInstalled()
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
            const ExtensionCatalogEntry *catalogEntry = m_host ? m_host->catalogEntry(ext.id) : nullptr;
            auto *item = new QListWidgetItem(catalogEntry ? extensionBadge(*catalogEntry)
                                                          : iconFor(QStringLiteral("extensions")),
                                             label, m_list);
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
    } else if (m_host && m_host->errors().isEmpty() && m_status->isHidden()) {
        m_errors->hide();
    }
    if (!m_host || m_host->extensions().isEmpty()) {
        m_detail->setHtml(QStringLiteral(
            "<p><b>No extensions installed yet.</b></p>"
            "<p>Open the <b>Marketplace</b> tab to browse and install language and framework extensions. "
            "Extensions are Zed binary bundles containing <code>extension.toml</code> and a WebAssembly binary "
            "<code>extension.wasm</code> (core module or component model).</p>"
            "<p>You can also install a local extension folder or <code>.wasm</code> + manifest pair here. "
            "VS Code VSIX packages and <code>package.json</code> extensions are intentionally not supported.</p>"));
    }
    selectionChanged();
}

void ZedExtensionsPanel::refreshMarketplace()
{
    if (!m_marketList) return;
    const QString keep = selectedMarketplaceId();
    const QString query = m_search ? m_search->text().trimmed().toLower() : QString();
    const QString category = m_category ? m_category->currentText() : QStringLiteral("All");
    m_marketList->blockSignals(true);
    m_marketList->clear();
    int restoreRow = -1;
    int shown = 0;
    if (m_host) {
        const QVector<ExtensionCatalogEntry> &catalog = m_host->catalog();
        for (const ExtensionCatalogEntry &entry : catalog) {
            if (category != QStringLiteral("All") && categoryGroup(entry) != category) continue;
            if (!query.isEmpty()) {
                QStringList haystack{entry.id, entry.name, entry.description, entry.publisher};
                haystack << entry.tags << entry.categories << entry.languages << entry.features;
                bool match = false;
                for (const QString &part : haystack) {
                    if (part.contains(query, Qt::CaseInsensitive)) { match = true; break; }
                }
                if (!match) continue;
            }
            const bool installed = m_host->isInstalled(entry.id);
            const bool installing = entry.id == m_installingId;
            QString label = entry.name + QStringLiteral("  v") + entry.version;
            if (installed) label += QStringLiteral("   ✓ Installed");
            else if (installing) label += QStringLiteral("   ↓ Installing…");
            label += QStringLiteral("\n") + entry.description;
            auto *item = new QListWidgetItem(extensionBadge(entry), label, m_marketList);
            item->setData(Qt::UserRole, entry.id);
            item->setData(Qt::UserRole + 1, categoryGroup(entry));
            item->setToolTip(entry.description);
            if (entry.id == keep) restoreRow = m_marketList->count() - 1;
            ++shown;
        }
    }
    if (restoreRow >= 0) m_marketList->setCurrentRow(restoreRow);
    else if (m_marketList->count() > 0) m_marketList->setCurrentRow(0);
    m_marketList->blockSignals(false);
    if (m_marketCount) {
        const int total = m_host ? m_host->catalog().size() : 0;
        m_marketCount->setText(shown == total ? QStringLiteral("%1 extensions").arg(total)
                                              : QStringLiteral("%1 of %2").arg(shown).arg(total));
    }
    marketplaceSelectionChanged();
}

void ZedExtensionsPanel::searchChanged()
{
    refreshMarketplace();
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
    const ZedExtension *found = m_host->extension(id);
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
    if (!ext.features.isEmpty())
        html += QStringLiteral("<p><b>Features:</b> %1</p>").arg(esc(ext.features.join(QStringLiteral(" · "))));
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

void ZedExtensionsPanel::marketplaceSelectionChanged()
{
    updateMarketplaceDetail();
    updateMarketplaceInstallState();
}

void ZedExtensionsPanel::updateMarketplaceDetail()
{
    const QString id = selectedMarketplaceId();
    if (id.isEmpty() || !m_host) {
        if (m_marketDetail) m_marketDetail->clear();
        return;
    }
    const ExtensionCatalogEntry *found = m_host->catalogEntry(id);
    if (!found) return;
    const ExtensionCatalogEntry &entry = *found;
    auto esc = [](const QString &s) { return s.toHtmlEscaped(); };
    const bool installed = m_host->isInstalled(entry.id);
    const bool enabled = installed ? m_host->isEnabled(entry.id) : false;
    QString html;
    html += QStringLiteral("<h3 style='margin:0 0 3px 0'>%1 <span style='font-weight:400'>v%2</span></h3>")
                .arg(esc(entry.name), esc(entry.version));
    html += QStringLiteral("<p style='margin-top:0'>%1</p>").arg(esc(entry.description));
    QStringList badges;
    badges << esc(entry.publisher.isEmpty() ? QStringLiteral("LazyCoder") : entry.publisher);
    for (const QString &cat : entry.categories) badges << esc(cat);
    if (installed) badges << QStringLiteral("<b>%1</b>").arg(enabled ? QStringLiteral("Installed") : QStringLiteral("Disabled"));
    html += QStringLiteral("<p><b>%1</b></p>").arg(badges.join(QStringLiteral(" · ")));
    if (!entry.features.isEmpty()) {
        html += QStringLiteral("<p><b>Features</b></p><ul style='margin-top:0'>");
        for (const QString &feature : entry.features)
            html += QStringLiteral("<li>%1</li>").arg(esc(feature));
        html += QStringLiteral("</ul>");
    }
    if (!entry.languages.isEmpty())
        html += QStringLiteral("<p><b>Languages:</b> %1</p>").arg(esc(entry.languages.join(QStringLiteral(", "))));
    if (!entry.tags.isEmpty())
        html += QStringLiteral("<p><b>Tags:</b> %1</p>").arg(esc(entry.tags.join(QStringLiteral(", "))));
    if (entry.size > 0)
        html += QStringLiteral("<p><b>Package:</b> %1 · <a href='%2'>GitHub Release</a></p>")
                    .arg(esc(formatBytes(entry.size)), esc(entry.downloadUrl));
    if (!entry.source.isEmpty())
        html += QStringLiteral("<p><b>Source:</b> %1</p>").arg(esc(entry.source));
    m_marketDetail->setHtml(html);
}

void ZedExtensionsPanel::updateMarketplaceInstallState()
{
    if (!m_marketInstall) return;
    const QString id = selectedMarketplaceId();
    if (id.isEmpty() || !m_host) {
        m_marketInstall->setEnabled(false);
        m_marketInstall->setText(QStringLiteral("Install"));
        return;
    }
    if (m_installingId == id) {
        m_marketInstall->setEnabled(false);
        m_marketInstall->setText(QStringLiteral("Installing…"));
        return;
    }
    if (m_host->isInstalled(id)) {
        m_marketInstall->setEnabled(false);
        m_marketInstall->setText(m_host->isEnabled(id) ? QStringLiteral("Installed ✓") : QStringLiteral("Disabled"));
        return;
    }
    m_marketInstall->setEnabled(!m_host->catalogEntry(id) || !m_host->catalogEntry(id)->downloadUrl.isEmpty());
    m_marketInstall->setText(QStringLiteral("Install"));
}

void ZedExtensionsPanel::setMarketplaceProgress(int percent, const QString &stage, bool error)
{
    if (!m_marketProgress || !m_marketStatus) return;
    const int clamped = qBound(0, percent, 100);
    m_marketProgress->setRange(0, 100);
    m_marketProgress->setValue(clamped);
    m_marketProgress->setVisible(!error && (clamped > 0 || !stage.isEmpty()));
    m_marketStatus->setProperty("error", error);
    m_marketStatus->style()->unpolish(m_marketStatus);
    m_marketStatus->style()->polish(m_marketStatus);
    const QString text = error ? stage
                               : (stage.isEmpty() ? QStringLiteral("%1%").arg(clamped)
                                                  : QStringLiteral("%1 %2%").arg(stage).arg(clamped));
    m_marketStatus->setText(text);
    m_marketStatus->show();
}

void ZedExtensionsPanel::installSelectedMarketplace()
{
    if (!m_host) return;
    const QString id = selectedMarketplaceId();
    if (id.isEmpty() || m_host->isInstalled(id) || !m_installingId.isEmpty()) return;
    m_installingId = id;
    setMarketplaceProgress(0, QStringLiteral("Starting download…"));
    updateMarketplaceInstallState();
    m_host->installFromCatalog(id);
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
