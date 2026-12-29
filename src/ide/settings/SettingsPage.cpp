#include "ide/settings/SettingsPage.h"
#include "ide/core/Settings.h"
#include "ide/languages/LanguageRegistry.h"
#include "ide/ui/Theme.h"
#include "ide/ui/ThemeRegistry.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPalette>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QVBoxLayout>

SettingsPage::SettingsPage(AppSettings *settings, QWidget *parent)
    : QDialog(parent), m_settings(settings) {
    setObjectName(QStringLiteral("ideSettingsPage"));
    setWindowTitle(QStringLiteral("IDE Settings"));
    setMinimumWidth(640);
    auto *l = new QHBoxLayout(this);

    m_nav = new QListWidget(this);
    m_nav->setFixedWidth(150);
    m_nav->addItems({QStringLiteral("General"), QStringLiteral("Appearance"),
                     QStringLiteral("Files"), QStringLiteral("Languages")});
    m_nav->setCurrentRow(0);
    l->addWidget(m_nav);

    auto *right = new QVBoxLayout();
    l->addLayout(right, 1);
    m_stack = new QStackedWidget(this);
    right->addWidget(m_stack, 1);
    connect(m_nav, &QListWidget::currentRowChanged, m_stack, &QStackedWidget::setCurrentIndex);

    auto *generalPage = new QWidget(this);
    auto *gl = new QVBoxLayout(generalPage);
    gl->setContentsMargins(0, 0, 0, 0);
    auto *general = new QGroupBox(QStringLiteral("Editor"), generalPage);
    auto *gf = new QFormLayout(general);
    m_font = new QSpinBox(this);
    m_font->setObjectName(QStringLiteral("ideSettingFontSize"));
    m_font->setRange(8, 32);
    m_font->setValue(m_settings->editorFontSize());
    m_font->setToolTip(QStringLiteral("Editor text size in points"));
    m_indent = new QSpinBox(this);
    m_indent->setObjectName(QStringLiteral("ideSettingIndentSize"));
    m_indent->setRange(1, 8);
    m_indent->setValue(m_settings->editorIndentSize());
    m_indent->setSuffix(QStringLiteral(" spaces"));
    gf->addRow(QStringLiteral("font size"), m_font);
    gf->addRow(QStringLiteral("indent size"), m_indent);
    gl->addWidget(general);
    gl->addStretch(1);
    m_stack->addWidget(generalPage);

    auto *appearancePage = new QWidget(this);
    auto *al = new QVBoxLayout(appearancePage);
    al->setContentsMargins(0, 0, 0, 0);
    auto *appearance = new QGroupBox(QStringLiteral("Appearance"), appearancePage);
    auto *af = new QFormLayout(appearance);
    m_theme = new QComboBox(this);
    m_theme->setObjectName(QStringLiteral("ideSettingTheme"));
    for (const ThemeDefinition &t : ThemeRegistry::instance().all())
        m_theme->addItem(t.name, t.id);
    const int idx = m_theme->findData(m_settings->theme());
    m_theme->setCurrentIndex(idx >= 0 ? idx : 0);
    af->addRow(QStringLiteral("color theme"), m_theme);
    al->addWidget(appearance);
    auto *themeHelp = new QLabel(QStringLiteral(
        "The editor uses the same LazyCoder charcoal surfaces, amber highlight, Inter typography "
        "and radii as the desktop app. Switching the desktop theme (Settings → Appearance) updates "
        "the editor live as well."), appearancePage);
    themeHelp->setWordWrap(true);
    themeHelp->setObjectName(QStringLiteral("ideMuted"));
    al->addWidget(themeHelp);
    al->addStretch(1);
    m_stack->addWidget(appearancePage);

    auto *filesPage = new QWidget(this);
    auto *fl = new QVBoxLayout(filesPage);
    fl->setContentsMargins(0, 0, 0, 0);
    auto *files = new QGroupBox(QStringLiteral("Auto Save"), filesPage);
    auto *ff = new QFormLayout(files);
    m_autosave = new QComboBox(this);
    m_autosave->setObjectName(QStringLiteral("ideSettingAutoSave"));
    m_autosave->addItems({QStringLiteral("off"), QStringLiteral("afterDelay"),
                          QStringLiteral("onFocusChange"), QStringLiteral("onWindowChange")});
    m_autosave->setCurrentText(m_settings->filesAutoSave());
    m_delay = new QSpinBox(this);
    m_delay->setRange(100, 10000);
    m_delay->setSingleStep(100);
    m_delay->setSuffix(QStringLiteral(" ms"));
    m_delay->setValue(m_settings->filesAutoSaveDelay());
    m_workspaceOnly = new QCheckBox(QStringLiteral("Only save files inside the open folder"), this);
    m_workspaceOnly->setChecked(m_settings->filesAutoSaveWorkspaceFilesOnly());
    m_whenNoErrors = new QCheckBox(QStringLiteral("Skip auto save when the file has errors"), this);
    m_whenNoErrors->setChecked(m_settings->filesAutoSaveWhenNoErrors());
    m_hint = new QLabel(this);
    m_hint->setObjectName(QStringLiteral("ideMuted"));
    m_hint->setWordWrap(true);
    ff->addRow(QStringLiteral("auto save"), m_autosave);
    ff->addRow(QStringLiteral("auto save delay"), m_delay);
    ff->addRow(QString(), m_workspaceOnly);
    ff->addRow(QString(), m_whenNoErrors);
    ff->addRow(QStringLiteral("effective"), m_hint);
    fl->addWidget(files);
    fl->addStretch(1);
    m_stack->addWidget(filesPage);

    auto *langPage = new QWidget(this);
    auto *ll = new QVBoxLayout(langPage);
    ll->setContentsMargins(0, 0, 0, 0);
    auto *langBox = new QGroupBox(QStringLiteral("Language servers"), langPage);
    auto *llay = new QVBoxLayout(langBox);
    auto *langNote = new QLabel(
        QStringLiteral("Syntax highlighting, indentation and snippets work built in. These separate "
                       "programs add completions, diagnostics, go-to-definition and debugging. "
                       "Install them on PATH, then reopen the folder."), langBox);
    langNote->setWordWrap(true);
    llay->addWidget(langNote);
    for (const LanguageDefinition &def : LanguageRegistry::instance().languages()) {
        if (def.languageServer.program.isEmpty()) continue;
        const QString program = def.languageServer.program;
        const bool present = !QStandardPaths::findExecutable(program).isEmpty();
        auto *row = new QLabel(QStringLiteral("%1: %2  ·  %3")
                                   .arg(def.name, program,
                                        present ? QStringLiteral("installed")
                                                : QStringLiteral("not installed")), langBox);
        if (!present) row->setObjectName(QStringLiteral("ideMuted"));
        row->setTextInteractionFlags(Qt::TextSelectableByMouse);
        llay->addWidget(row);
    }
    llay->addStretch(1);
    ll->addWidget(langBox);
    m_stack->addWidget(langPage);

    connect(m_autosave, &QComboBox::currentTextChanged, this, &SettingsPage::refreshAutoSaveHint);
    refreshAutoSaveHint();

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    right->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &SettingsPage::apply);
    connect(buttons, &QDialogButtonBox::rejected, this, &SettingsPage::reject);
}

void SettingsPage::refreshAutoSaveHint() {
    const QString mode = m_autosave ? m_autosave->currentText() : QStringLiteral("off");
    if (m_delay) m_delay->setEnabled(mode == QStringLiteral("afterDelay"));
    if (!m_hint) return;
    if (mode == QStringLiteral("off"))
        m_hint->setText(QStringLiteral("Manual save only (Ctrl+S). Dirty editors keep a * marker."));
    else if (mode == QStringLiteral("afterDelay"))
        m_hint->setText(QStringLiteral("Editors save automatically after the delay with no typing."));
    else if (mode == QStringLiteral("onFocusChange"))
        m_hint->setText(QStringLiteral("Editors save automatically when the editor loses focus."));
    else
        m_hint->setText(QStringLiteral("Editors save automatically when the window loses focus."));
}

void SettingsPage::apply() {
    m_settings->setEditorFontSize(m_font->value());
    m_settings->setEditorIndentSize(m_indent->value());
    m_settings->setFilesAutoSave(m_autosave->currentText());
    m_settings->setFilesAutoSaveDelay(m_delay->value());
    m_settings->setFilesAutoSaveWorkspaceFilesOnly(m_workspaceOnly->isChecked());
    m_settings->setFilesAutoSaveWhenNoErrors(m_whenNoErrors->isChecked());
    const QString themeId = m_theme->currentData().toString();
    m_settings->setTheme(themeId);
    applyTheme(themeId);
    accept();
}
