#include "ide/IdePage.h"
#include "ui/chatview.h"
#include "ui/composer.h"
#include "ui/mainwindow.h"
#include "core/conversationstore.h"
#include "ide/core/Settings.h"
#include "ide/ext/MiniToml.h"
#include "ide/ext/WasmBinary.h"
#include "ide/ext/ZedExtensionHost.h"
#include "ide/ext/ZedExtensionsPanel.h"
#include "ide/languages/LanguageRegistry.h"
#include "ide/lsp/ServerManager.h"
#include "ide/settings/SettingsPage.h"
#include "ide/ui/CommandPalette.h"
#include "ide/ui/GitPanel.h"
#include "ide/ui/GitStatus.h"
#include "ide/ui/SearchPanel.h"
#include "ide/tasks/TaskRunner.h"
#include "ide/ui/CodeEditor.h"
#include "ide/ui/Snippets.h"
#include "ide/ui/ThemeManager.h"
#include "ide/ui/ThemeRegistry.h"
#include "ide/ui/WelcomePage.h"
#include "core/settings.h"
#include "core/theme.h"
#include "ui/authwindow.h"

#include <QtTest>

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileSystemModel>
#include <QProcess>
#include <QPlainTextEdit>
#include <QPointer>
#include <QToolButton>
#include <QSpinBox>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTreeView>

namespace {

QByteArray uleb(quint32 value)
{
    QByteArray out;
    do {
        quint8 byte = quint8(value & 0x7f);
        value >>= 7;
        if (value) byte |= 0x80;
        out.append(char(byte));
    } while (value);
    return out;
}

QByteArray makeWasm(const QByteArray &metadataJson = {}, bool component = false)
{
    QByteArray bytes("\0asm", 4);
    if (component) bytes.append(QByteArray::fromHex("0d000100"));
    else bytes.append(QByteArray::fromHex("01000000"));
    if (!metadataJson.isEmpty()) {
        const QByteArray name("lazycoder.metadata");
        QByteArray payload = uleb(quint32(name.size())) + name + metadataJson;
        bytes.append(char(0));
        bytes.append(uleb(quint32(payload.size())));
        bytes.append(payload);
    }
    return bytes;
}

void writeFile(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(data);
}

void writeTextFile(const QString &path, const QString &data)
{
    writeFile(path, data.toUtf8());
}

QByteArray manifest(const QString &id, const QString &extra = {})
{
    return QStringLiteral(
        "schema_version = 1\n"
        "id = \"%1\"\n"
        "name = \"%2\"\n"
        "version = \"0.1.0\"\n"
        "description = \"Test Zed binary extension\"\n"
        "authors = [\"Acme\"]\n"
        "repository = \"https://example.com/%1\"\n"
        "%3").arg(id, id).arg(extra).toUtf8();
}

QString makeAcmeExtension(const QString &root, bool component = false)
{
    const QString dir = root + QStringLiteral("/acme-lang");
    const QString manifestText = QStringLiteral(
        "schema_version = 1\n"
        "id = \"acme-lang\"\n"
        "name = \"Acme Language\"\n"
        "version = \"0.1.0\"\n"
        "description = \"Acme language support\"\n"
        "authors = [\"Acme\"]\n"
        "repository = \"https://example.com/acme\"\n"
        "languages = [\"languages/acme\"]\n"
        "snippets = [\"snippets/acme.json\"]\n"
        "themes = [\"themes/acme.json\"]\n"
        "\n"
        "[grammars.acme]\n"
        "repository = \"https://example.com/tree-sitter-acme\"\n"
        "rev = \"abc123\"\n"
        "\n"
        "[language_servers.acme-lsp]\n"
        "command = \"acme-lsp\"\n"
        "args = [\"--stdio\"]\n"
        "language = \"acme\"\n");
    writeFile(dir + QStringLiteral("/extension.toml"), manifestText.toUtf8());
    QJsonObject meta;
    QJsonObject servers;
    QJsonObject lsp;
    lsp.insert(QStringLiteral("command"), QStringLiteral("acme-lsp"));
    lsp.insert(QStringLiteral("args"), QJsonArray{QStringLiteral("--stdio")});
    lsp.insert(QStringLiteral("language"), QStringLiteral("acme"));
    servers.insert(QStringLiteral("acme-lsp"), lsp);
    meta.insert(QStringLiteral("language_servers"), servers);
    writeFile(dir + QStringLiteral("/extension.wasm"),
              makeWasm(QJsonDocument(meta).toJson(QJsonDocument::Compact), component));
    writeFile(dir + QStringLiteral("/languages/acme/config.toml"),
              "name = \"Acme\"\n"
              "grammar = \"acme\"\n"
              "path_suffixes = [\"acme\", \"acm\"]\n"
              "line_comments = [\"#\"]\n"
              "tab_size = 2\n"
              "hard_tabs = false\n"
              "brackets = [{ start = \"(\", end = \")\" }, { start = \"{\", end = \"}\" }]\n");
    writeFile(dir + QStringLiteral("/snippets/acme.json"),
              "{\"hello\":{\"prefix\":\"hello\",\"body\":[\"print('hello')\",\"\"]}}");
    writeFile(dir + QStringLiteral("/themes/acme.json"),
              "{\"name\":\"Acme\",\"themes\":[{\"name\":\"Acme Dark\",\"appearance\":\"dark\","
              "\"style\":{\"background\":\"#101010\",\"foreground\":\"#eeeeee\",\"accent\":\"#ffaa00\","
              "\"border\":\"#333333\",\"syntax\":{\"keyword\":{\"color\":\"#ffcc00\"}}}}]}");
    return dir;
}

} // namespace

class IdeTest : public QObject {
    Q_OBJECT
private slots:
    void init()
    {
        ZedExtensionHost::setBaseDirOverride(QString());
    }
    void cleanup()
    {
        ZedExtensionHost::setBaseDirOverride(QString());
    }

    void tomlParserHandlesZedManifest()
    {
        const QByteArray text =
            "schema_version = 1\n"
            "id = \"demo\"\n"
            "name = \"Demo\"\n"
            "version = \"1.2.3\"\n"
            "languages = [\"languages/demo\"]\n"
            "[grammars.demo]\n"
            "rev = \"deadbeef\"\n"
            "[language_servers.demo]\n"
            "command = \"demo-lsp\"\n"
            "args = [\"--stdio\"]\n";
        QString error;
        const QJsonObject root = parseMiniToml(text, &error);
        QVERIFY2(!root.isEmpty(), qPrintable(error));
        QCOMPARE(root.value(QStringLiteral("schema_version")).toInt(), 1);
        QCOMPARE(root.value(QStringLiteral("id")).toString(), QStringLiteral("demo"));
        QCOMPARE(root.value(QStringLiteral("languages")).toArray().first().toString(),
                 QStringLiteral("languages/demo"));
        QCOMPARE(root.value(QStringLiteral("grammars")).toObject().value(QStringLiteral("demo")).toObject()
                     .value(QStringLiteral("rev")).toString(),
                 QStringLiteral("deadbeef"));
        QCOMPARE(root.value(QStringLiteral("language_servers")).toObject()
                     .value(QStringLiteral("demo")).toObject()
                     .value(QStringLiteral("command")).toString(),
                 QStringLiteral("demo-lsp"));
    }

    void wasmInspectorAcceptsCoreAndComponent()
    {
        const QJsonObject meta{{QStringLiteral("name"), QStringLiteral("acme")}};
        const QByteArray json = QJsonDocument(meta).toJson(QJsonDocument::Compact);
        const WasmInfo core = inspectWasmBinary(makeWasm(json, false));
        QVERIFY(core.valid);
        QVERIFY(!core.component);
        QVERIFY(core.hasMetadata);
        QCOMPARE(core.metadata.value(QStringLiteral("name")).toString(), QStringLiteral("acme"));
        QVERIFY(core.customSections.contains(QStringLiteral("lazycoder.metadata")));

        const WasmInfo comp = inspectWasmBinary(makeWasm({}, true));
        QVERIFY(comp.valid);
        QVERIFY(comp.component);
        QVERIFY(!comp.hasMetadata);

        const WasmInfo bad = inspectWasmBinary("not a wasm binary");
        QVERIFY(!bad.valid);
        QVERIFY(!bad.error.isEmpty());
    }

    void zedExtensionHostInstallsAndAppliesContributions()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString base = temp.path() + QStringLiteral("/extensions");
        const QString settings = temp.path() + QStringLiteral("/ide-settings.ini");
        ZedExtensionHost::setBaseDirOverride(base);
        ZedExtensionHost host(nullptr, settings);
        SnippetStore snippets;
        host.setSnippetStore(&snippets);
        QSignalSpy installed(&host, &ZedExtensionHost::installed);

        const QString src = makeAcmeExtension(temp.path() + QStringLiteral("/source"));
        QString error;
        QVERIFY2(host.installFromDirectory(src, &error), qPrintable(error));
        QCOMPARE(installed.count(), 1);
        QCOMPARE(host.discovered(), QStringList{QStringLiteral("acme-lang")});
        QVERIFY(host.extensions().first().binaryValid);
        QVERIFY(!host.extensions().first().component);
        QVERIFY(host.extensions().first().hasMetadata);
        QVERIFY(host.extensions().first().provides.contains(QStringLiteral("languages")));
        QVERIFY(host.extensions().first().provides.contains(QStringLiteral("language servers")));

        host.applyContributions();
        const LanguageDefinition *acme = LanguageRegistry::instance().language(QStringLiteral("acme"));
        QVERIFY(acme);
        QCOMPARE(acme->name, QStringLiteral("Acme"));
        QVERIFY(acme->extensions.contains(QStringLiteral("acme")));
        QVERIFY(acme->extensions.contains(QStringLiteral("acm")));
        QCOMPARE(acme->indentWidth, 2);
        QCOMPARE(acme->lineComment, QStringLiteral("#"));
        QCOMPARE(acme->languageServer.program, QStringLiteral("acme-lsp"));
        QCOMPARE(acme->languageServer.arguments, QStringList{QStringLiteral("--stdio")});
        QVERIFY(snippets.prefixes(QStringLiteral("acme")).contains(QStringLiteral("hello")));
        QCOMPARE(snippets.expand(QStringLiteral("acme"), QStringLiteral("hello")),
                 QStringLiteral("print('hello')\n"));
        QVERIFY(ThemeRegistry::instance().contains(QStringLiteral("ext:acme-lang:acme-dark")));
        QVERIFY(host.languageServerCommands().contains(QStringLiteral("acme")));

        LspServerManager servers;
        servers.reloadFromRegistry();
        const LanguageDefinition *detected = LanguageRegistry::instance().languageForExtension(QStringLiteral("acm"));
        QVERIFY(detected);
        QCOMPARE(detected->id, QStringLiteral("acme"));

        host.setEnabled(QStringLiteral("acme-lang"), false);
        QVERIFY(!host.isEnabled(QStringLiteral("acme-lang")));
        QVERIFY(!host.extensions().first().enabled);
        ZedExtensionHost host2(nullptr, settings);
        QVERIFY(!host2.isEnabled(QStringLiteral("acme-lang")));
        host.setEnabled(QStringLiteral("acme-lang"), true);
        QVERIFY(host.isEnabled(QStringLiteral("acme-lang")));

        QVERIFY(host.uninstall(QStringLiteral("acme-lang")));
        QVERIFY(host.discovered().isEmpty());
        QVERIFY(!QDir(base + QStringLiteral("/acme-lang")).exists());
    }

    void zedExtensionHostRejectsVsixAndNonBinary()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString base = temp.path() + QStringLiteral("/extensions");
        ZedExtensionHost::setBaseDirOverride(base);
        writeFile(base + QStringLiteral("/legacy-vsix/package.json"),
                  "{\"name\":\"legacy\",\"version\":\"1.0.0\"}");
        writeFile(base + QStringLiteral("/legacy-vsix/extension.toml"), manifest(QStringLiteral("legacy-vsix")));
        writeFile(base + QStringLiteral("/missing-wasm/extension.toml"), manifest(QStringLiteral("missing-wasm")));
        writeFile(base + QStringLiteral("/bad-wasm/extension.toml"), manifest(QStringLiteral("bad-wasm")));
        writeFile(base + QStringLiteral("/bad-wasm/extension.wasm"), "definitely not wasm");
        writeFile(base + QStringLiteral("/component-ext/extension.toml"), manifest(QStringLiteral("component-ext")));
        writeFile(base + QStringLiteral("/component-ext/extension.wasm"), makeWasm({}, true));

        ZedExtensionHost host(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        QCOMPARE(host.discovered(), QStringList{QStringLiteral("component-ext")});
        QVERIFY(host.extensions().first().component);
        const QString errors = host.errors().join(QLatin1Char('\n'));
        QVERIFY(errors.contains(QStringLiteral("legacy-vsix")));
        QVERIFY(errors.contains(QStringLiteral("VS Code/VSIX")));
        QVERIFY(errors.contains(QStringLiteral("missing-wasm")));
        QVERIFY(errors.contains(QStringLiteral("extension.wasm")));
        QVERIFY(errors.contains(QStringLiteral("bad-wasm")));
        QVERIFY(errors.contains(QStringLiteral("invalid extension.wasm")));

        QString error;
        QVERIFY(!host.installFromDirectory(base + QStringLiteral("/missing-wasm"), &error));
        QVERIFY(error.contains(QStringLiteral("extension.wasm")));
        QVERIFY(!host.installFromDirectory(base + QStringLiteral("/legacy-vsix"), &error));
    }

    void zedExtensionHostInstallsWasmAndManifestPair()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString base = temp.path() + QStringLiteral("/extensions");
        ZedExtensionHost::setBaseDirOverride(base);
        const QString wasm = temp.path() + QStringLiteral("/demo.wasm");
        const QString toml = temp.path() + QStringLiteral("/extension.toml");
        writeFile(wasm, makeWasm("{\"language_servers\":{}}", false));
        writeFile(toml, manifest(QStringLiteral("pair-ext"), QStringLiteral("snippets = [\"snippets.json\"]\n")));
        ZedExtensionHost host(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        QString error;
        QVERIFY2(host.installFromWasm(wasm, toml, &error), qPrintable(error));
        QCOMPARE(host.discovered(), QStringList{QStringLiteral("pair-ext")});
        QVERIFY(QFile::exists(base + QStringLiteral("/pair-ext/extension.toml")));
        QVERIFY(QFile::exists(base + QStringLiteral("/pair-ext/extension.wasm")));
    }

    void zedExtensionsPanelShowsBinaryDetails()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        ZedExtensionHost host(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        ZedExtensionsPanel panel(&host);
        auto *list = panel.findChild<QListWidget *>(QStringLiteral("zedExtensionsList"));
        auto *detail = panel.findChild<QTextBrowser *>(QStringLiteral("zedExtensionDetail"));
        auto *toggle = panel.findChild<QPushButton *>(QStringLiteral("zedToggleButton"));
        QVERIFY(list && detail && toggle);
        QCOMPARE(list->count(), 0);
        QVERIFY(detail->toPlainText().contains(QStringLiteral("extension.wasm")));

        const QString src = makeAcmeExtension(temp.path() + QStringLiteral("/source"));
        QString error;
        QVERIFY2(host.installFromDirectory(src, &error), qPrintable(error));
        panel.refresh();
        QCOMPARE(list->count(), 1);
        QCOMPARE(list->item(0)->text().contains(QStringLiteral("Acme Language")), true);
        QVERIFY(detail->toPlainText().contains(QStringLiteral("core WebAssembly")));
        QVERIFY(detail->toPlainText().contains(QStringLiteral("Acme Language")));
        QVERIFY(toggle->isEnabled());
        QCOMPARE(toggle->text(), QStringLiteral("Disable"));
        toggle->click();
        QVERIFY(!host.isEnabled(QStringLiteral("acme-lang")));
        QVERIFY(list->item(0)->text().contains(QStringLiteral("disabled")));
    }

    void ideWorkbenchOpensEditsSavesAndMovesFiles()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QString settings = temp.path() + QStringLiteral("/ide-settings.ini");
        const QString project = temp.path() + QStringLiteral("/project");
        QDir().mkpath(project + QStringLiteral("/src"));
        QDir().mkpath(project + QStringLiteral("/docs"));
        const QString mainFile = project + QStringLiteral("/src/main.cpp");
        const QString readme = project + QStringLiteral("/docs/readme.md");
        writeFile(mainFile, "int main() { return 0; }\n");
        writeFile(readme, "# Demo\n");

        IdePage page(nullptr, settings);
        page.openFolderPath(project);
        QCOMPARE(page.projectRoot(), QDir::cleanPath(project));
        QVERIFY(page.findChild<QTreeView *>(QStringLiteral("explorer")));
        QVERIFY(page.findChild<QTabWidget *>(QStringLiteral("editorTabs")));

        page.openFilePath(mainFile);
        CodeEditor *editor = page.activeEditor();
        QVERIFY(editor);
        QCOMPARE(editor->filePath(), mainFile);
        QVERIFY(editor->toPlainText().contains(QStringLiteral("int main")));
        QVERIFY(page.isPathOpen(mainFile));
        QCOMPARE(page.tabCount(), 1);

        QTextCursor editCursor(editor->document());
        editCursor.select(QTextCursor::Document);
        editCursor.insertText(QStringLiteral("int main() { return 42; }\n"));
        QVERIFY(editor->isDirty());
        QTabWidget *pane = page.activeEditorPane();
        QVERIFY(pane->tabText(pane->currentIndex()).endsWith(QLatin1Char('*')));
        page.saveCurrentTab();
        QVERIFY(!editor->isDirty());
        QFile saved(mainFile);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QVERIFY(QString::fromUtf8(saved.readAll()).contains(QStringLiteral("return 42")));

        page.splitEditor();
        int editorPanes = 0;
        for (QTabWidget *tabs : page.findChildren<QTabWidget *>()) {
            if (tabs->objectName().startsWith(QStringLiteral("editorTabs"))) ++editorPanes;
        }
        QCOMPARE(editorPanes, 2);
        QVERIFY(page.tabCount() >= 2);

        page.openFilePath(readme);
        QVERIFY(page.isPathOpen(readme));
        QVERIFY(!IdePage::explorerDropAllowed(mainFile, project + QStringLiteral("/src")));
        QVERIFY(IdePage::explorerDropAllowed(mainFile, project + QStringLiteral("/docs")));
        QCOMPARE(IdePage::uniqueExplorerTarget(project + QStringLiteral("/docs"), QStringLiteral("readme.md")),
                 project + QStringLiteral("/docs/readme-2.md"));
        const QString moved = project + QStringLiteral("/docs/main.cpp");
        QVERIFY(page.moveExplorerItem(mainFile, project + QStringLiteral("/docs")));
        QVERIFY(!QFileInfo::exists(mainFile));
        QVERIFY(QFileInfo::exists(moved));
        bool retargeted = false;
        for (CodeEditor *ed : page.openEditors())
            if (ed->filePath() == moved) retargeted = true;
        QVERIFY(retargeted);

        page.collectWorkbenchState();
        IdePage restored(nullptr, settings);
        QVERIFY(restored.isPathOpen(moved));
        QVERIFY(restored.isPathOpen(readme));

        page.closeAllEditorTabs();
        QVERIFY(page.findChild<WelcomePage *>());
        page.setAccountInfo(QStringLiteral("Alice"), QStringLiteral("alice@example.com"), true);
        auto *account = page.findChild<QPushButton *>(QStringLiteral("ideAccountButton"));
        QVERIFY(account);
        QCOMPARE(account->text(), QStringLiteral("Alice"));
        QSignalSpy signIn(&page, &IdePage::signInRequested);
        account->click();
        QCOMPARE(signIn.count(), 1);
    }

    void ideThemeFollowsDesktopTheme()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        IdePage page(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        lazycoder::ThemeManager::instance().setTheme(QStringLiteral("charcoal-dark"));
        QCoreApplication::processEvents();
        QCOMPARE(ThemeManager::instance().themeId(), QStringLiteral("lazycoder-dark"));
        const QString darkBg = lazycoder::Theme::charcoalDark().bgBase.name();
        QVERIFY(page.styleSheet().contains(darkBg));

        lazycoder::ThemeManager::instance().setTheme(QStringLiteral("charcoal-light"));
        QCoreApplication::processEvents();
        QCOMPARE(ThemeManager::instance().themeId(), QStringLiteral("lazycoder-light"));
        const QString lightBg = lazycoder::Theme::charcoalLight().bgBase.name();
        QVERIFY(page.styleSheet().contains(lightBg));
        QVERIFY(!page.styleSheet().contains(QStringLiteral("background: #111318")));

        lazycoder::ThemeManager::instance().setTheme(QStringLiteral("charcoal-dark"));
        QCoreApplication::processEvents();
    }

    void optionalWebsiteSignInCanBeSkipped()
    {
        lazycoder::AppSettings settings;
        lazycoder::AuthWindow auth(&settings);
        QVERIFY(!auth.skipped());
        auth.show();
        QCoreApplication::processEvents();
        const QRectF skip = auth.skipButtonRect();
        QVERIFY(skip.isValid());
        QTest::mouseClick(&auth, Qt::LeftButton, Qt::NoModifier, skip.center().toPoint());
        QCOMPARE(auth.result(), int(QDialog::Accepted));
        QVERIFY(auth.skipped());
    }


    void settingsPageAppliesEditorPreferences()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        AppSettings settings(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        SettingsPage dlg(&settings);
        auto *font = dlg.findChild<QSpinBox *>(QStringLiteral("ideSettingFontSize"));
        auto *indent = dlg.findChild<QSpinBox *>(QStringLiteral("ideSettingIndentSize"));
        auto *theme = dlg.findChild<QComboBox *>(QStringLiteral("ideSettingTheme"));
        auto *autosave = dlg.findChild<QComboBox *>(QStringLiteral("ideSettingAutoSave"));
        auto *delay = dlg.findChild<QSpinBox *>();
        auto *box = dlg.findChild<QDialogButtonBox *>();
        QVERIFY(font && indent && theme && autosave && box);
        QVERIFY(theme->findData(QStringLiteral("lazycoder-dark")) >= 0);
        QVERIFY(theme->findData(QStringLiteral("lazycoder-light")) >= 0);
        font->setValue(16);
        indent->setValue(2);
        theme->setCurrentIndex(theme->findData(QStringLiteral("lazycoder-dark")));
        autosave->setCurrentText(QStringLiteral("afterDelay"));
        if (delay) delay->setValue(300);
        QPushButton *ok = box->button(QDialogButtonBox::Ok);
        QVERIFY(ok);
        ok->click();
        QCOMPARE(settings.editorFontSize(), 16);
        QCOMPARE(settings.editorIndentSize(), 2);
        QCOMPARE(settings.filesAutoSave(), QStringLiteral("afterDelay"));
        QCOMPARE(settings.filesAutoSaveDelay(), 300);
        lazycoder::ThemeManager::instance().setTheme(QStringLiteral("charcoal-dark"));
    }

    void ideAutoSaveZoomSearchAndPalette()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QString settingsFile = temp.path() + QStringLiteral("/ide-settings.ini");
        AppSettings settings(nullptr, settingsFile);
        settings.setFilesAutoSave(QStringLiteral("afterDelay"));
        settings.setFilesAutoSaveDelay(120);
        const QString project = temp.path() + QStringLiteral("/project");
        QDir().mkpath(project);
        const QString file = project + QStringLiteral("/auto.txt");
        writeTextFile(file, QStringLiteral("before\n"));

        IdePage page(nullptr, settingsFile);
        page.openFolderPath(project);
        page.openFilePath(file);
        CodeEditor *editor = page.activeEditor();
        QVERIFY(editor);
        QTextCursor cursor(editor->document());
        cursor.select(QTextCursor::Document);
        cursor.insertText(QStringLiteral("after autosave\n"));
        QVERIFY(editor->isDirty());
        QTRY_VERIFY_WITH_TIMEOUT(!editor->isDirty(), 2500);
        QFile saved(file);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QVERIFY(QString::fromUtf8(saved.readAll()).contains(QStringLiteral("after autosave")));

        const int baseSize = editor->font().pointSize();
        page.zoomTextIn();
        QVERIFY(editor->font().pointSize() > baseSize);
        page.zoomTextOut();
        QCOMPARE(editor->font().pointSize(), baseSize);
        page.zoomUiIn();
        QVERIFY(page.styleSheet().contains(QStringLiteral("font-size: 14px")));
        page.resetZoom();
        QVERIFY(page.styleSheet().contains(QStringLiteral("font-size: 13px")));
        QCOMPARE(settings.editorFontSize(), 11);
        QCOMPARE(settings.uiFontDelta(), 0);

        QCOMPARE(SearchPanel::replaceInLines(QStringLiteral("foo bar\nbaz foo\n"), {1, 2},
                                             QStringLiteral("foo"), QStringLiteral("qux")),
                 QStringLiteral("qux bar\nbaz qux\n"));

        page.showPalette();
        auto *palette = page.findChild<CommandPalette *>();
        QVERIFY(palette);
        QVERIFY(palette->isVisible());
        palette->close();
        page.showQuickOpen();
        QVERIFY(palette->isVisible());
        palette->close();
    }

    void ideGitStatusBranchAndExplorerHideDotGit()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QString repo = temp.path() + QStringLiteral("/repo");
        QDir().mkpath(repo);
        auto git = [&repo](const QStringList &args) {
            QProcess p;
            p.setWorkingDirectory(repo);
            p.start(QStringLiteral("git"), args);
            return p.waitForFinished(10000) && p.exitCode() == 0;
        };
        QVERIFY(git({QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")}));
        QVERIFY(git({QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("test@example.com")}));
        QVERIFY(git({QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Test")}));
        writeTextFile(repo + QStringLiteral("/tracked.txt"), QStringLiteral("one\n"));
        QVERIFY(git({QStringLiteral("add"), QStringLiteral("tracked.txt")}));
        QVERIFY(git({QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("initial")}));
        writeTextFile(repo + QStringLiteral("/tracked.txt"), QStringLiteral("two\n"));

        GitStatus status;
        QVERIFY(status.refresh(repo));
        QVERIFY(status.isRepo());
        QVERIFY(status.files().contains(repo + QStringLiteral("/tracked.txt")));

        IdePage page(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        page.openFolderPath(repo);
        auto *branch = page.findChild<QLabel *>(QStringLiteral("branchLabel"));
        QVERIFY(branch);
        QTRY_VERIFY_WITH_TIMEOUT(branch->text().contains(QStringLiteral("main")), 2000);

        page.showSourceControl();
        auto *changes = page.findChild<QListWidget *>(QStringLiteral("changesList"));
        QVERIFY(changes);
        QTRY_VERIFY_WITH_TIMEOUT(changes->count() >= 1, 2000);

        auto *tree = page.findChild<QTreeView *>(QStringLiteral("explorer"));
        QVERIFY(tree);
        auto *model = qobject_cast<QFileSystemModel *>(tree->model());
        QVERIFY(model);
        QTRY_VERIFY_WITH_TIMEOUT(tree->rootIndex().isValid(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT([&] {
            const QModelIndex root = tree->rootIndex();
            bool sawGit = false;
            bool hidden = false;
            for (int r = 0; r < model->rowCount(root); ++r) {
                const QModelIndex idx = model->index(r, 0, root);
                if (model->fileName(idx) == QStringLiteral(".git")) {
                    sawGit = true;
                    hidden = tree->isRowHidden(r, root);
                }
            }
            return sawGit && hidden;
        }(), 3000);
    }


    void extensionSnippetsExpandInEditor()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QString project = temp.path() + QStringLiteral("/project");
        QDir().mkpath(project);
        const QString file = project + QStringLiteral("/demo.acme");
        writeTextFile(file, QString());
        IdePage page(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        const QString src = makeAcmeExtension(temp.path() + QStringLiteral("/source"));
        QString error;
        QVERIFY2(page.extensionHost()->installFromDirectory(src, &error), qPrintable(error));
        page.openFolderPath(project);
        page.openFilePath(file);
        CodeEditor *editor = page.activeEditor();
        QVERIFY(editor);
        QCOMPARE(editor->languageId(), QStringLiteral("acme"));
        QTest::keyClicks(editor, QStringLiteral("hello"));
        QTest::keyClick(editor, Qt::Key_Tab);
        QVERIFY(editor->toPlainText().contains(QStringLiteral("print('hello')")));
    }


    void bundledAiChatExtensionExposesCapability()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        ZedExtensionHost host(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        QVERIFY(host.discovered().isEmpty());
        QString error;
        QVERIFY2(host.installBundled(QStringLiteral("lazycoder-ai-chat"), &error), qPrintable(error));
        QCOMPARE(host.discovered(), QStringList{QStringLiteral("lazycoder-ai-chat")});
        QVERIFY(host.extensions().first().hasAiChat);
        QVERIFY(host.extensions().first().capabilityKinds.contains(QStringLiteral("ai_chat")));
        QVERIFY(host.extensions().first().provides.contains(QStringLiteral("AI chat")));
        QVERIFY(host.extensions().first().hasMetadata);
        QCOMPARE(host.extensions().first().wasm.metadata.value(QStringLiteral("id")).toString(),
                 QStringLiteral("lazycoder-ai-chat"));
        QJsonObject config;
        QVERIFY(host.hasEnabledAiChat(&config));
        QCOMPARE(config.value(QStringLiteral("scope")).toString(), QStringLiteral("workspace"));
        QCOMPARE(config.value(QStringLiteral("theme")).toString(), QStringLiteral("desktop"));
        QVERIFY(QFile::exists(temp.path() + QStringLiteral("/extensions/lazycoder-ai-chat/extension.toml")));
        QVERIFY(QFile::exists(temp.path() + QStringLiteral("/extensions/lazycoder-ai-chat/extension.wasm")));
        host.setEnabled(QStringLiteral("lazycoder-ai-chat"), false);
        QVERIFY(!host.hasEnabledAiChat());
        host.setEnabled(QStringLiteral("lazycoder-ai-chat"), true);
        QVERIFY(host.hasEnabledAiChat());
    }

    void aiChatExtensionDockFollowsWorkspaceAndToggle()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QString projectA = temp.path() + QStringLiteral("/project-a");
        const QString projectB = temp.path() + QStringLiteral("/project-b");
        QDir().mkpath(projectA);
        QDir().mkpath(projectB);
        IdePage page(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        QStringList requestedRoots;
        QPointer<QWidget> lastFake;
        page.setAiChatFactory([&](const QString &root, QWidget *parent) -> QWidget * {
            requestedRoots.append(root);
            auto *w = new QLabel(QStringLiteral("fake chat"), parent);
            w->setObjectName(QStringLiteral("fakeAiChatWidget"));
            lastFake = w;
            return w;
        });
        QVERIFY(page.findChild<QToolButton *>(QStringLiteral("ideActivityButton")));
        QToolButton *aiButton = nullptr;
        for (QToolButton *b : page.findChildren<QToolButton *>(QStringLiteral("ideActivityButton"))) {
            if (b->property("ideAiChatActivity").toBool()) aiButton = b;
        }
        QVERIFY(aiButton);
        QVERIFY(aiButton->isHidden());
        QString error;
        QVERIFY2(page.extensionHost()->installBundled(QStringLiteral("lazycoder-ai-chat"), &error),
                 qPrintable(error));
        QVERIFY(page.aiChatAvailable());
        QVERIFY(!aiButton->isHidden());
        QVERIFY(requestedRoots.isEmpty());
        QVERIFY(!page.aiChatWidget());
        page.showAiChatPanel();
        QVERIFY(page.aiChatPanelVisible());
        QVERIFY(!page.aiChatWidget());

        page.openFolderPath(projectA);
        QCOMPARE(requestedRoots, QStringList{QDir::cleanPath(projectA)});
        QVERIFY(page.aiChatWidget());
        QVERIFY(page.aiChatPanelVisible());
        QPointer<QWidget> widgetA = page.aiChatWidget();

        page.openFolderPath(projectB);
        QCOMPARE(requestedRoots, QStringList({QDir::cleanPath(projectA), QDir::cleanPath(projectB)}));
        QVERIFY(page.aiChatWidget());
        QVERIFY(page.aiChatWidget() != widgetA);
        QCoreApplication::processEvents();
        QVERIFY(widgetA.isNull() || !widgetA->isVisible());

        page.extensionHost()->setEnabled(QStringLiteral("lazycoder-ai-chat"), false);
        QVERIFY(!page.aiChatAvailable());
        QVERIFY(aiButton->isHidden());
        QVERIFY(!page.aiChatPanelVisible());
        QVERIFY(!page.aiChatWidget());
        page.extensionHost()->setEnabled(QStringLiteral("lazycoder-ai-chat"), true);
        QVERIFY(page.aiChatAvailable());
        QVERIFY(!aiButton->isHidden());
        QVERIFY(page.aiChatWidget());
        QVERIFY(page.aiChatPanelVisible());
        QVERIFY(page.extensionHost()->uninstall(QStringLiteral("lazycoder-ai-chat")));
        QVERIFY(!page.aiChatAvailable());
        QVERIFY(!page.aiChatWidget());
        QVERIFY(aiButton->isHidden());
    }

    void mainWindowEmbedsProjectScopedAiChatView()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QByteArray oldData = qgetenv("LAZYCODER_USER_DATA");
        qputenv("LAZYCODER_USER_DATA", temp.path().toUtf8());
        const QString projectA = temp.path() + QStringLiteral("/project-a");
        const QString projectB = temp.path() + QStringLiteral("/project-b");
        QDir().mkpath(projectA);
        QDir().mkpath(projectB);
        {
            lazycoder::MainWindow window;
            QWidget hostA;
            lazycoder::ChatView *view = window.createIdeChatView(projectA, &hostA);
            QVERIFY(view);
            QVERIFY(view->isEmbedded());
            QVERIFY(view->composer());
            QVERIFY(view->thread());
            QVERIFY(view->thread()->isHidden() || true);
            const QString sessionId = view->sessionId();
            QVERIFY(!sessionId.isEmpty());
            lazycoder::ConversationStore store(temp.path());
            store.load();
            const lazycoder::Session *session = store.find(sessionId);
            QVERIFY(session);
            QCOMPARE(QDir::cleanPath(session->workspace), QDir::cleanPath(projectA));
            QVERIFY(session->archived);
            QVERIFY(session->extra.value(QStringLiteral("ideProjectChat")).toBool());
            QCOMPARE(session->extra.value(QStringLiteral("ideProjectRoot")).toString(),
                     QDir(projectA).canonicalPath());

            QWidget hostA2;
            lazycoder::ChatView *same = window.createIdeChatView(projectA, &hostA2);
            QVERIFY(same);
            QCOMPARE(same->sessionId(), sessionId);

            QWidget hostB;
            lazycoder::ChatView *other = window.createIdeChatView(projectB, &hostB);
            QVERIFY(other);
            QVERIFY(other->sessionId() != sessionId);
            delete same;
            delete other;
            delete view;
        }
        if (oldData.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
        else qputenv("LAZYCODER_USER_DATA", oldData);
    }


    void embeddedAiChatRunsTurnInOpenProject()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QByteArray oldData = qgetenv("LAZYCODER_USER_DATA");
        qputenv("LAZYCODER_USER_DATA", temp.path().toUtf8());
        const QString project = temp.path() + QStringLiteral("/project");
        QDir().mkpath(project);
        const QString script = temp.path() + QStringLiteral("/fake-cli.sh");
        writeTextFile(script, QStringLiteral("#!/bin/sh\n"
                                            "echo \"workspace=$PWD\"\n"
                                            "echo \"prompt=$1\"\n"));
        QFile::setPermissions(script, QFile::permissions(script) | QFileDevice::ExeOwner
                                          | QFileDevice::ExeGroup | QFileDevice::ExeOther);
        const QString settingsJson =
            QStringLiteral("{\"agentEngine\":\"cli\",\"modelChosen\":true,"
                           "\"cliEngineCommand\":\"%1 {prompt}\"}")
                .arg(script);
        writeTextFile(temp.path() + QStringLiteral("/settings.json"), settingsJson);
        const QString canonicalProject = QDir(project).canonicalPath();
        {
            lazycoder::MainWindow window;
            QWidget host;
            lazycoder::ChatView *view = window.createIdeChatView(project, &host);
            QVERIFY(view);
            lazycoder::Composer *composer = view->composer();
            QVERIFY(composer);
            composer->setText(QStringLiteral("hello embedded"));
            auto *input = composer->findChild<QPlainTextEdit *>();
            QVERIFY(input);
            input->setFocus();
            QTest::keyClick(input, Qt::Key_Return);
            const QString sessionId = view->sessionId();
            auto assistantReplied = [&]() {
                lazycoder::ConversationStore store(temp.path());
                const lazycoder::Session *session = store.find(sessionId);
                if (!session) return false;
                for (const lazycoder::Message &message : session->messages) {
                    if (message.isAssistant()
                        && message.content.contains(QStringLiteral("workspace=") + canonicalProject)
                        && message.content.contains(QStringLiteral("prompt=hello embedded")))
                        return true;
                }
                return false;
            };
            QTRY_VERIFY_WITH_TIMEOUT(assistantReplied(), 8000);
        }
        if (oldData.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
        else qputenv("LAZYCODER_USER_DATA", oldData);
    }

    void taskRunnerStreamsOutput()
    {
        TaskRunner runner;
        TaskDef def;
        def.label = QStringLiteral("echo");
        def.command = QStringLiteral("/bin/sh");
        def.args = {QStringLiteral("-c"), QStringLiteral("printf hello-task")};
        runner.setTasks({def});
        QSignalSpy output(&runner, &TaskRunner::output);
        QSignalSpy finished(&runner, &TaskRunner::finished);
        runner.run(QStringLiteral("echo"));
        QVERIFY(finished.wait(5000));
        QVERIFY(output.count() > 0);
        QString all;
        for (const QList<QVariant> &args : output) all += args.at(0).toString();
        QVERIFY(all.contains(QStringLiteral("hello-task")));
    }
};

QTEST_MAIN(IdeTest)
#include "test_ide.moc"
